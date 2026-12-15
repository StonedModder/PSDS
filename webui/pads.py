"""Paired-pad management wired to the pad/ pairing library.

The HTTP flow (start -> 6-digit code -> confirm) is a thin layer over
pad.pairing and pad.registry: codes come from the pairing challenge, and a
confirmed pad gets a per-app HMAC token derived from its own device secret and
remembered in the pad registry. There is no global shared secret anywhere.
"""
from __future__ import annotations

import json
import re
import secrets
import threading
import time
from pathlib import Path

from pad.errors import Status
from pad.pairing import detect, pairing_begin, pairing_confirm
from pad.registry import forget, registry_open, remember, remembered_token
from pad.transport import FakePad, FakeTransport

from .limits import MAX_PADS

APP_ID = 'psds-webui'
PAIR_TIMEOUT_MS = 120_000
PAIR_EXPIRES_IN = PAIR_TIMEOUT_MS // 1000
PAD_ID = re.compile(r'[A-Za-z0-9._-]{1,64}')


class PadRegistry:
    def __init__(self, state_dir=None, transport=None, app_id: str = APP_ID):
        self._lock = threading.Lock()
        self._transport = transport or FakeTransport()
        path = str(Path(state_dir) / 'pads.json') if state_dir is not None else None
        status, registry = registry_open(app_id, path, transport=self._transport)
        if status != Status.OK or registry is None:
            raise RuntimeError(f'pad registry unavailable: {status.name}')
        self.registry = registry
        self.app_id = app_id
        self._meta_path = Path(state_dir) / 'pads.meta.json' if state_dir is not None else None
        self._entries: dict[str, dict] = self._load_meta()
        self._pairing = None

    # -- pairing flow ----------------------------------------------------
    def start(self, pad_id: str | None = None) -> tuple[int, dict]:
        with self._lock:
            if len(self._entries) >= MAX_PADS:
                return 503, {'ok': False, 'error': 'busy'}
            try:
                picked = self._pick_pad(pad_id)
            except ValueError as exc:
                return 400, {'ok': False, 'error': str(exc)}
            if picked is None:
                return 404, {'ok': False, 'error': 'unknown pad'}
            status, pairing, code = pairing_begin(self.registry, picked, timeout_ms=PAIR_TIMEOUT_MS)
            if status == Status.NOT_FOUND:
                return 404, {'ok': False, 'error': 'unknown pad'}
            if status != Status.OK or pairing is None:
                return 503, {'ok': False, 'error': 'busy'}
            self._pairing = pairing
            return 200, {'ok': True, 'code': code, 'expires_in': PAIR_EXPIRES_IN}

    def confirm(self, code: str, name: str) -> tuple[int, dict]:
        if not isinstance(code, str) or not code.isdigit() or len(code) != 6:
            return 400, {'ok': False, 'error': 'invalid code'}
        if not isinstance(name, str) or not (1 <= len(name) <= 64):
            return 400, {'ok': False, 'error': 'invalid name'}
        # Strip control chars from display name.
        name = ''.join(ch for ch in name if ch.isprintable())
        with self._lock:
            pairing = self._pairing
            if pairing is None or pairing.consumed or pairing.cancelled:
                return 410, {'ok': False, 'error': 'expired'}
            if len(self._entries) >= MAX_PADS:
                return 503, {'ok': False, 'error': 'busy'}
            status, token = pairing_confirm(pairing, code)
            if status == Status.EXPIRED:
                return 410, {'ok': False, 'error': 'expired'}
            if status == Status.DENIED:
                return 403, {'ok': False, 'error': 'wrong code'}
            if status == Status.NOT_FOUND:
                return 404, {'ok': False, 'error': 'unknown pad'}
            if status != Status.OK or token is None:
                return 503, {'ok': False, 'error': 'busy'}
            if remember(self.registry, pairing.pad_id, token) == Status.IO:
                return 500, {'ok': False, 'error': 'io'}
            entry = {'id': pairing.pad_id, 'name': name, 'paired_at': int(time.time())}
            self._entries[entry['id']] = entry
            self._save_meta()
            pad = self._transport.find(pairing.pad_id)
            if pad is not None:
                pad.name = name
            self._pairing = None
            return 200, {'ok': True, **entry}

    def _pick_pad(self, pad_id: str | None) -> str | None:
        """The pad to challenge: one named, else the first waiting unpaired pad,
        else a fresh virtual pad that just announced itself."""
        if pad_id is not None:
            if not isinstance(pad_id, str) or not PAD_ID.fullmatch(pad_id):
                raise ValueError('invalid pad id')
            return pad_id if self._transport.find(pad_id) is not None else None
        _, found = detect(self.registry, timeout_ms=0)
        for info in found:
            if not info.paired and (self._pairing is None or info.pad_id != self._pairing.pad_id):
                return info.pad_id
        fresh = FakePad(pad_id=secrets.token_hex(8))
        self._transport.pads.append(fresh)
        return fresh.pad_id

    # -- remembered pads -------------------------------------------------
    def list(self) -> tuple[int, dict]:
        with self._lock:
            pads = sorted(self._entries.values(), key=lambda p: p['paired_at'])
        return 200, {'ok': True, 'pads': pads}

    def remove(self, pad_id: str) -> tuple[int, dict]:
        with self._lock:
            if pad_id not in self._entries:
                return 404, {'ok': False, 'error': 'unknown pad'}
            forget(self.registry, pad_id)
            del self._entries[pad_id]
            self._save_meta()
        return 200, {'ok': True, 'removed': pad_id}

    def count(self) -> int:
        with self._lock:
            return len(self._entries)

    def token(self, pad_id: str) -> str | None:
        """The remembered per-app token for one pad (test/inspection seam)."""
        return remembered_token(self.registry, pad_id)

    # -- name sidecar ----------------------------------------------------
    def _load_meta(self) -> dict[str, dict]:
        if self._meta_path is None or not self._meta_path.is_file():
            return {}
        try:
            data = json.loads(self._meta_path.read_text(encoding='utf-8'))
        except (OSError, json.JSONDecodeError):
            return {}
        if not isinstance(data, dict):
            return {}
        entries = {}
        for pad_id, entry in data.items():
            if (isinstance(entry, dict) and PAD_ID.fullmatch(str(pad_id))
                    and isinstance(entry.get('name'), str)
                    and isinstance(entry.get('paired_at'), int)):
                entries[pad_id] = {'id': pad_id, 'name': entry['name'],
                                   'paired_at': entry['paired_at']}
        return entries

    def _save_meta(self):
        if self._meta_path is None:
            return
        try:
            self._meta_path.parent.mkdir(parents=True, exist_ok=True)
            self._meta_path.write_text(json.dumps(self._entries, separators=(',', ':'),
                                                  sort_keys=True) + '\n', encoding='utf-8')
        except OSError:
            pass
