"""Recomp job queue: runs the real builder on a supplied game folder.

Each job invokes the builder CLI (``builder/cli.py`` over ``builder/preflight.py``)
as a subprocess in its own process group, streams its output lines to the job log
API as they arrive, and is marked verified only when the builder reports
``ok`` with a ``verified`` image. Cancel kills the whole process group and keeps
the partial log. Post-verified cleanup stays gated on a verified build.
"""
from __future__ import annotations

import json
import os
import secrets
import signal
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable

from .limits import MAX_JOBS

Runner = Callable[['Job'], None]

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILDER_CMD = [sys.executable, '-m', 'builder.cli']
_SUFFIXES = {'.3ds', '.cci', '.cxi', '.cia', '.3dsx'}
# Same character set the builder accepts as an alias; keeps glob input tame.
_ALIAS_OK = set("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ._()+&,'!#%@~[]-")


@dataclass
class Job:
    id: str
    alias: str
    source: Path
    state: str = 'queued'  # queued|running|verified|failed
    verified: bool = False
    error: str | None = None
    cancelled: bool = False
    cleaned: bool = False
    created: float = field(default_factory=time.time)
    _lines: list[str] = field(default_factory=list)
    _lock: threading.Lock = field(default_factory=threading.Lock)
    _cv: threading.Condition = field(init=False)
    _proc: subprocess.Popen | None = field(default=None, init=False, repr=False)

    def __post_init__(self):
        self._cv = threading.Condition(self._lock)

    def append_log(self, line: str):
        with self._cv:
            self._lines.append(str(line).replace('\0', '').rstrip('\n'))
            self._cv.notify_all()

    def mark_running(self):
        with self._cv:
            self.state = 'running'
            self._cv.notify_all()

    def mark_verified(self):
        with self._cv:
            if self.cancelled:
                self.state = 'failed'
                self.verified = False
                self.error = 'cancelled'
            else:
                self.state = 'verified'
                self.verified = True
            self._cv.notify_all()

    def mark_failed(self, error: str):
        with self._cv:
            self.state = 'failed'
            self.verified = False
            self.error = error
            self._cv.notify_all()

    def attach_process(self, proc: subprocess.Popen):
        """Track the builder process so cancel can kill its whole group."""
        with self._lock:
            self._proc = proc

    def kill_process_group(self):
        """Kill the builder and everything it spawned (its process group)."""
        with self._lock:
            proc = self._proc
        if proc is None or proc.poll() is not None:
            return
        try:
            os.killpg(proc.pid, signal.SIGKILL)  # start_new_session: pgid == pid
        except OSError:
            try:
                proc.kill()
            except OSError:
                pass

    def snapshot(self) -> dict:
        with self._lock:
            return {
                'ok': True,
                'id': self.id,
                'alias': self.alias,
                'state': self.state,
                'verified': self.verified,
                'error': self.error,
                'cancelled': self.cancelled,
                'cleaned': self.cleaned,
                'log_lines': len(self._lines),
            }

    def log_since(self, offset: int) -> dict:
        with self._lock:
            if offset < 0 or offset > len(self._lines):
                return {'ok': False, 'error': 'invalid offset'}
            lines = self._lines[offset:]
            eof = self.state in ('verified', 'failed')
            return {
                'ok': True,
                'lines': lines,
                'next_offset': offset + len(lines),
                'eof': eof,
                'state': self.state,
            }


def _parse_result(line: str) -> dict | None:
    """A builder result line is one JSON object carrying an ``ok`` field."""
    text = line.strip()
    if not text.startswith('{'):
        return None
    try:
        parsed = json.loads(text)
    except ValueError:
        return None
    return parsed if isinstance(parsed, dict) and 'ok' in parsed else None


class JobManager:
    def __init__(self, data_dir: Path, builder_cmd: list[str] | None = None):
        self.data_dir = Path(data_dir)
        self.games = self.data_dir / 'games'
        self.builder_cmd = list(builder_cmd) if builder_cmd else list(DEFAULT_BUILDER_CMD)
        self._lock = threading.Lock()
        self._jobs: dict[str, Job] = {}
        self._runner: Runner = self._run_builder

    def set_runner(self, runner: Runner):
        self._runner = runner

    @staticmethod
    def _valid_alias(alias: str) -> bool:
        return (1 <= len(alias) <= 200
                and set(alias) <= _ALIAS_OK and alias not in ('.', '..'))

    def start(self, alias: str | None, root: str | os.PathLike | None = None) -> tuple[int, dict]:
        if not isinstance(alias, str) or not self._valid_alias(alias):
            return 400, {'ok': False, 'error': 'invalid alias'}
        if root is not None and not isinstance(root, (str, os.PathLike)):
            return 400, {'ok': False, 'error': 'invalid game folder'}
        base = self.games if root is None else Path(root)
        try:
            is_dir = base.is_dir()
        except OSError:
            is_dir = False
        if not is_dir:
            return 404, {'ok': False, 'error': 'missing game folder' if root is not None else 'missing game'}
        matches = list(base.glob(f'{alias}.*'))
        # Prefer exact known suffixes; reject ambiguous.
        matches = [p for p in matches if p.is_file() and p.suffix in _SUFFIXES]
        if not matches:
            return 404, {'ok': False, 'error': 'missing game'}
        if len(matches) > 1:
            return 409, {'ok': False, 'error': 'ambiguous game'}
        source = matches[0]
        with self._lock:
            if len(self._jobs) >= MAX_JOBS:
                # Drop oldest finished jobs.
                finished = [j for j in self._jobs.values()
                            if j.state in ('verified', 'failed')]
                finished.sort(key=lambda j: j.created)
                while finished and len(self._jobs) >= MAX_JOBS:
                    old = finished.pop(0)
                    self._jobs.pop(old.id, None)
            if len(self._jobs) >= MAX_JOBS:
                return 503, {'ok': False, 'error': 'busy'}
            job_id = secrets.token_hex(8)
            job = Job(id=job_id, alias=alias, source=source)
            self._jobs[job_id] = job
        thread = threading.Thread(target=self._run, args=(job,), name=f'job-{job_id}', daemon=True)
        thread.start()
        return 200, {'ok': True, 'id': job_id, 'alias': alias, 'state': 'queued'}

    def _run(self, job: Job):
        try:
            job.mark_running()
            self._runner(job)
            if job.state == 'running':
                # Runner forgot to finish.
                job.mark_failed('incomplete')
        except Exception as exc:  # noqa: BLE001 — surface as job failure
            job.mark_failed('error')
            job.append_log(f'error: {type(exc).__name__}')

    def _run_builder(self, job: Job):
        """Run the builder CLI on the job's game folder and stream its log."""
        folder = job.source.parent
        cmd = [*self.builder_cmd, '--root', str(folder), '--alias', job.alias, '--verify']
        env = dict(os.environ)
        env['PYTHONPATH'] = (str(REPO_ROOT) + os.pathsep + env['PYTHONPATH']
                             if env.get('PYTHONPATH') else str(REPO_ROOT))
        job.append_log('builder: start')
        if job.cancelled:
            job.mark_failed('cancelled')
            return
        try:
            proc = subprocess.Popen(cmd, cwd=str(REPO_ROOT), env=env,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, errors='replace', bufsize=1,
                                    start_new_session=True)
        except OSError:
            job.append_log('builder: unavailable')
            job.mark_failed('builder unavailable')
            return
        job.attach_process(proc)
        stream = proc.stdout
        if stream is None:  # stdout=PIPE: defensive, keeps the type checker honest
            job.mark_failed('builder unavailable')
            return
        result = None
        try:
            for raw in stream:
                line = raw.rstrip('\r\n')
                job.append_log(line)
                parsed = _parse_result(line)
                if parsed is not None:
                    result = parsed
        finally:
            try:
                stream.close()
            except OSError:
                pass
        code = proc.wait()
        job.append_log(f'builder: exit {code}')
        if job.cancelled:
            # Partial log is kept; the killed build never verifies.
            job.mark_failed('cancelled')
            return
        if result is None:
            job.mark_failed('no builder result')
            return
        error = result.get('error')
        if code == 0 and result.get('ok') is True and result.get('verified') is True:
            job.mark_verified()
        elif isinstance(error, str) and error and set(error) <= set('abcdefghijklmnopqrstuvwxyz '):
            job.mark_failed(error)
        else:
            job.mark_failed('build failed')

    def get(self, job_id: str) -> tuple[int, dict]:
        job = self._jobs.get(job_id)
        if not job:
            return 404, {'ok': False, 'error': 'unknown job'}
        return 200, job.snapshot()

    def log(self, job_id: str, offset: int) -> tuple[int, dict]:
        job = self._jobs.get(job_id)
        if not job:
            return 404, {'ok': False, 'error': 'unknown job'}
        payload = job.log_since(offset)
        return (200 if payload.get('ok') else 400), payload

    def cancel(self, job_id: str) -> tuple[int, dict]:
        job = self._jobs.get(job_id)
        if not job:
            return 404, {'ok': False, 'error': 'unknown job'}
        with job._lock:
            if job.state in ('verified', 'failed'):
                return 409, {'ok': False, 'error': 'already finished'}
            job.cancelled = True
        job.kill_process_group()
        return 200, {'ok': True, 'id': job_id, 'cancelled': True}

    def cleanup(self, job_id: str) -> tuple[int, dict]:
        job = self._jobs.get(job_id)
        if not job:
            return 404, {'ok': False, 'error': 'unknown job'}
        with job._lock:
            if not job.verified or job.state != 'verified':
                return 409, {'ok': False, 'error': 'not verified'}
            if job.cleaned:
                return 200, {'ok': True, 'cleaned': True, 'already': True}
            source = job.source
        try:
            if source.exists():
                source.unlink()
        except OSError:
            return 500, {'ok': False, 'error': 'cleanup failed'}
        with job._lock:
            job.cleaned = True
        job.append_log('cleanup: source removed')
        return 200, {'ok': True, 'cleaned': True}

    def count(self) -> int:
        return len(self._jobs)
