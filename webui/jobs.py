"""Recomp job queue with live log lines and post-verified cleanup."""
from __future__ import annotations

import secrets
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable

from .limits import MAX_JOBS

Runner = Callable[['Job'], None]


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
            self.state = 'verified'
            self.verified = True
            self._cv.notify_all()

    def mark_failed(self, error: str):
        with self._cv:
            self.state = 'failed'
            self.verified = False
            self.error = error
            self._cv.notify_all()

    def snapshot(self) -> dict:
        with self._lock:
            return {
                'ok': True,
                'id': self.id,
                'alias': self.alias,
                'state': self.state,
                'verified': self.verified,
                'error': self.error,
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


def _default_runner(job: Job):
    """Host-only stub: no console, no recompiler — marks verified after a short log."""
    job.mark_running()
    job.append_log('stub: prepare')
    if job.cancelled:
        job.mark_failed('cancelled')
        return
    job.append_log('stub: recomp')
    if job.cancelled:
        job.mark_failed('cancelled')
        return
    job.mark_verified()
    job.append_log('stub: verified')


class JobManager:
    def __init__(self, data_dir: Path):
        self.data_dir = Path(data_dir)
        self.games = self.data_dir / 'games'
        self._lock = threading.Lock()
        self._jobs: dict[str, Job] = {}
        self._runner: Runner = _default_runner

    def set_runner(self, runner: Runner):
        self._runner = runner

    def start(self, alias: str) -> tuple[int, dict]:
        if not isinstance(alias, str) or not alias:
            return 400, {'ok': False, 'error': 'invalid alias'}
        matches = list(self.games.glob(f'{alias}.*')) if self.games.is_dir() else []
        # Prefer exact known suffixes; reject ambiguous.
        matches = [p for p in matches if p.is_file() and p.suffix in
                   {'.3ds', '.cci', '.cxi', '.cia', '.3dsx'}]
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
