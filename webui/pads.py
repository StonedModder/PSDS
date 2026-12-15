"""In-memory paired-pad registry for local development (no console)."""
from __future__ import annotations

import secrets
import threading
import time

from .limits import MAX_PADS


class PadRegistry:
    def __init__(self):
        self._lock = threading.Lock()
        self._pads: dict[str, dict] = {}
        self._pending_code: str | None = None
        self._pending_until = 0.0

    def start(self) -> tuple[int, dict]:
        with self._lock:
            if len(self._pads) >= MAX_PADS:
                return 503, {'ok': False, 'error': 'busy'}
            code = f'{secrets.randbelow(1_000_000):06d}'
            self._pending_code = code
            self._pending_until = time.monotonic() + 120
        return 200, {'ok': True, 'code': code, 'expires_in': 120}

    def confirm(self, code: str, name: str) -> tuple[int, dict]:
        if not isinstance(code, str) or not code.isdigit() or len(code) != 6:
            return 400, {'ok': False, 'error': 'invalid code'}
        if not isinstance(name, str) or not (1 <= len(name) <= 64):
            return 400, {'ok': False, 'error': 'invalid name'}
        # Strip control chars from display name.
        name = ''.join(ch for ch in name if ch.isprintable())
        with self._lock:
            if (self._pending_code is None or time.monotonic() > self._pending_until):
                self._pending_code = None
                return 410, {'ok': False, 'error': 'expired'}
            if code != self._pending_code:
                return 403, {'ok': False, 'error': 'wrong code'}
            if len(self._pads) >= MAX_PADS:
                return 503, {'ok': False, 'error': 'busy'}
            pad_id = secrets.token_hex(8)
            entry = {'id': pad_id, 'name': name, 'paired_at': int(time.time())}
            self._pads[pad_id] = entry
            self._pending_code = None
        return 200, {'ok': True, **entry}

    def list(self) -> tuple[int, dict]:
        with self._lock:
            pads = sorted(self._pads.values(), key=lambda p: p['paired_at'])
        return 200, {'ok': True, 'pads': pads}

    def remove(self, pad_id: str) -> tuple[int, dict]:
        with self._lock:
            if pad_id not in self._pads:
                return 404, {'ok': False, 'error': 'unknown pad'}
            del self._pads[pad_id]
        return 200, {'ok': True, 'removed': pad_id}

    def count(self) -> int:
        with self._lock:
            return len(self._pads)
