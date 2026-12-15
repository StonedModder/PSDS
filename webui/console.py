"""Console proxy: drive the ps5devloop payload client with strict, argv-only calls.

Every console command becomes one subprocess of tools/ps5loop.py carrying the
payload text protocol words (ping / launch TITLE / kill / fixmode TITLE /
grab REQUEST FOLDER). Arguments are validated before any process starts and are
passed as an argv list, never a shell string, so a crafted title id or request
path can only ever be rejected, never interpreted.

The payload answers one line; a file answer ("ok file size=N ...") is followed
by exactly N bytes on stdout, which the proxy hands back as PNG bytes.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
from pathlib import Path

DEFAULT_SCRIPT = Path('/var/home/ps5/workspace/ps5_devloop/tools/ps5loop.py')
ENV_SCRIPT = 'PSDS_PAYLOAD_SCRIPT'

# Title ids as the payload itself checks them (its rule also allows '_', ours
# stays stricter per the management API contract).
TITLE_ID = re.compile(r'[A-Za-z0-9-]{1,32}')
# One path segment of a request or picture folder: no spaces, no separators.
SEGMENT = re.compile(r'[A-Za-z0-9._-]{1,64}')
HOMEBREW_PREFIX = ('', 'data', 'homebrew')
MAX_CONSOLE_PATH = 240

DEFAULT_TIMEOUT = 30.0
GRAB_TIMEOUT = 60.0
HEADER_ANSWER_MAX = 200


class ConsoleError(Exception):
    """The payload client failed, timed out, or the console refused."""

    def __init__(self, message: str, *, answer: str = '', argv: list | None = None):
        super().__init__(message)
        self.answer = answer
        self.argv = list(argv or [])


def check_title_id(value) -> str:
    """A title id: 1-32 of A-Z a-z 0-9 hyphen. Anything else raises ValueError."""
    if not isinstance(value, str) or not TITLE_ID.fullmatch(value):
        raise ValueError('invalid title id')
    return value


def check_console_path(value, field: str = 'request') -> str:
    """A console path strictly under /data/homebrew/<title id>/.

    Rejects relative paths, traversal, empty or exotic segments, control
    characters and anything else that could change the payload command line.
    """
    if not isinstance(value, str) or not 8 <= len(value) <= MAX_CONSOLE_PATH:
        raise ValueError(f'invalid {field}')
    if any(not 32 < ord(char) < 127 for char in value):
        raise ValueError(f'invalid {field}')
    parts = value.split('/')
    if len(parts) < 5 or parts[:3] != list(HOMEBREW_PREFIX) or not parts[-1]:
        raise ValueError(f'invalid {field}')
    if any(part in ('.', '..') for part in parts):
        raise ValueError(f'invalid {field}')
    if not TITLE_ID.fullmatch(parts[3]) or not all(SEGMENT.fullmatch(p) for p in parts[4:]):
        raise ValueError(f'invalid {field}')
    return value


def check_grab(request, folder) -> tuple[str, str]:
    """Both grab paths must sit under the same /data/homebrew/<title id>/."""
    request = check_console_path(request, 'request')
    folder = check_console_path(folder, 'folder')
    if request.split('/')[3] != folder.split('/')[3]:
        raise ValueError('request and folder must be under the same title id')
    return request, folder


class ConsoleProxy:
    """One subprocess per command; argv lists only, shell never."""

    def __init__(self, script=None, python=None, env=None,
                 timeout: float = DEFAULT_TIMEOUT, grab_timeout: float = GRAB_TIMEOUT):
        self.script = Path(script or os.environ.get(ENV_SCRIPT) or DEFAULT_SCRIPT)
        self.python = python or sys.executable
        self.env = dict(env or {})
        self.timeout = timeout
        self.grab_timeout = grab_timeout

    def _argv(self, *tail: str) -> list[str]:
        return [self.python, str(self.script), *tail]

    def _spawn(self, tail: list[str], timeout: float) -> tuple[list[str], str, bytes]:
        argv = self._argv(*tail)
        env = {**os.environ, **self.env} if self.env else None
        try:
            run = subprocess.run(argv, capture_output=True, timeout=timeout,
                                 env=env, shell=False, check=False)
        except FileNotFoundError:
            raise ConsoleError('payload client missing', argv=argv) from None
        except subprocess.TimeoutExpired:
            raise ConsoleError('the console did not answer in time', argv=argv) from None
        answer, _, rest = run.stdout.partition(b'\n')
        text = answer.decode('utf-8', 'replace')
        if run.returncode != 0 or not text.startswith('ok'):
            reason = text or run.stderr.decode('utf-8', 'replace').strip().splitlines()[-1:]
            reason = reason if isinstance(reason, str) else (reason[0] if reason else '')
            raise ConsoleError('the console refused the command',
                               answer=reason or f'exit {run.returncode}', argv=argv)
        return argv, text, rest

    def status(self) -> dict:
        argv, answer, _ = self._spawn(['ping'], self.timeout)
        return {'ok': True, 'command': 'status', 'answer': answer, 'argv': argv}

    def launch(self, title_id: str) -> dict:
        title_id = check_title_id(title_id)
        argv, answer, _ = self._spawn(['raw', 'launch', title_id], self.timeout)
        return {'ok': True, 'command': 'launch', 'answer': answer, 'argv': argv}

    def kill(self) -> dict:
        argv, answer, _ = self._spawn(['raw', 'kill'], self.timeout)
        return {'ok': True, 'command': 'kill', 'answer': answer, 'argv': argv}

    def fixmode(self, title_id: str) -> dict:
        title_id = check_title_id(title_id)
        argv, answer, _ = self._spawn(['raw', 'fixmode', title_id], self.timeout)
        return {'ok': True, 'command': 'fixmode', 'answer': answer, 'argv': argv}

    def grab(self, request: str, folder: str) -> dict:
        request, folder = check_grab(request, folder)
        argv, answer, rest = self._spawn(['raw', 'grab', request, folder], self.grab_timeout)
        if not answer.startswith('ok file '):
            raise ConsoleError('the console sent no file', answer=answer, argv=argv)
        fields = dict(word.split('=', 1) for word in answer.split() if '=' in word)
        try:
            size = int(fields['size'])
        except (KeyError, ValueError):
            raise ConsoleError('unusable file answer', answer=answer, argv=argv) from None
        png = rest[:size]
        if len(png) != size:
            raise ConsoleError('the console file ended early', answer=answer, argv=argv)
        return {'ok': True, 'command': 'grab', 'answer': answer, 'argv': argv,
                'size': size, 'png': png}


def answer_header(answer: str) -> str:
    """The payload answer made safe for one response header."""
    return ''.join(char for char in answer if 32 <= ord(char) < 127)[:HEADER_ANSWER_MAX]
