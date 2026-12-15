"""Upload tickets: staged game images committed through preflight."""
from __future__ import annotations

import json
import os
import re
import secrets
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

from builder.preflight import inspect_game

from .limits import MAX_OPEN_TICKETS, MAX_TRANSFERS, MAX_UPLOAD_BYTES, TICKET_TTL_SECONDS

_ALIAS = re.compile(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}')
_SUFFIXES = {'.3ds', '.cci', '.cxi', '.cia', '.3dsx'}


@dataclass
class Ticket:
    id: str
    alias: str
    suffix: str
    size: int
    path: Path
    created: float = field(default_factory=time.monotonic)
    received: int = 0
    complete: bool = False


class UploadStore:
    def __init__(self, data_dir: Path):
        self.data_dir = Path(data_dir)
        self.staging = self.data_dir / 'staging'
        self.games = self.data_dir / 'games'
        self.staging.mkdir(parents=True, exist_ok=True)
        self.games.mkdir(parents=True, exist_ok=True)
        self._lock = threading.Lock()
        self._tickets: dict[str, Ticket] = {}
        self._transfers = 0

    def _purge_locked(self, now: float):
        dead = [tid for tid, t in self._tickets.items()
                if now - t.created > TICKET_TTL_SECONDS or t.complete]
        for tid in dead:
            ticket = self._tickets.pop(tid)
            try:
                if ticket.path.exists() and not ticket.complete:
                    ticket.path.unlink()
            except OSError:
                pass

    def create(self, alias: str, suffix: str, size: int) -> tuple[int, dict]:
        if not isinstance(alias, str) or not _ALIAS.fullmatch(alias):
            return 400, {'ok': False, 'error': 'invalid alias'}
        if suffix not in _SUFFIXES:
            return 400, {'ok': False, 'error': 'invalid suffix'}
        if not isinstance(size, int) or size < 1:
            return 400, {'ok': False, 'error': 'invalid size'}
        if size > MAX_UPLOAD_BYTES:
            return 413, {'ok': False, 'error': 'too large'}
        with self._lock:
            self._purge_locked(time.monotonic())
            open_count = sum(1 for t in self._tickets.values() if not t.complete)
            if open_count >= MAX_OPEN_TICKETS:
                return 503, {'ok': False, 'error': 'busy'}
            tid = secrets.token_hex(16)
            path = self.staging / f'{tid}{suffix}'
            ticket = Ticket(id=tid, alias=alias, suffix=suffix, size=size, path=path)
            self._tickets[tid] = ticket
        return 200, {'ok': True, 'ticket': tid, 'expires_in': TICKET_TTL_SECONDS}

    def write(self, ticket_id: str, body: bytes) -> tuple[int, dict]:
        with self._lock:
            ticket = self._tickets.get(ticket_id)
            if ticket is None:
                return 404, {'ok': False, 'error': 'unknown ticket'}
            if time.monotonic() - ticket.created > TICKET_TTL_SECONDS:
                return 410, {'ok': False, 'error': 'expired'}
            if ticket.complete:
                return 409, {'ok': False, 'error': 'already committed'}
            if len(body) != ticket.size:
                return 400, {'ok': False, 'error': 'size mismatch'}
            if len(body) > MAX_UPLOAD_BYTES:
                return 413, {'ok': False, 'error': 'too large'}
            if self._transfers >= MAX_TRANSFERS:
                return 503, {'ok': False, 'error': 'busy'}
            self._transfers += 1
        try:
            fd = os.open(ticket.path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
            try:
                os.write(fd, body)
                os.fsync(fd)
            finally:
                os.close(fd)
            with self._lock:
                ticket.received = len(body)
        finally:
            with self._lock:
                self._transfers = max(0, self._transfers - 1)
        return 200, {'ok': True, 'received': len(body)}

    def commit(self, ticket_id: str, *, verify: bool = False) -> tuple[int, dict]:
        with self._lock:
            ticket = self._tickets.get(ticket_id)
            if ticket is None:
                return 404, {'ok': False, 'error': 'unknown ticket'}
            if ticket.received != ticket.size or not ticket.path.is_file():
                return 409, {'ok': False, 'error': 'incomplete'}
            staging_name = ticket.path.name
            alias = ticket.alias
            suffix = ticket.suffix
            staging_dir = self.staging
            # Rename staging file to alias+suffix for preflight's alias contract.
            target_stage = staging_dir / f'{alias}{suffix}'
            if target_stage.exists() and target_stage != ticket.path:
                target_stage.unlink()
            os.replace(ticket.path, target_stage)
            ticket.path = target_stage

        result = inspect_game(staging_dir, alias, verify=verify)
        if not result.get('ok'):
            try:
                target_stage.unlink(missing_ok=True)
            except OSError:
                pass
            with self._lock:
                self._tickets.pop(ticket_id, None)
            return 422, {'ok': False, 'error': result.get('error', 'invalid image'),
                         'verified': False}

        dest = self.games / f'{alias}{suffix}'
        os.replace(target_stage, dest)
        with self._lock:
            ticket = self._tickets.get(ticket_id)
            if ticket:
                ticket.complete = True
                ticket.path = dest
        return 200, {
            'ok': True,
            'alias': alias,
            'format': result.get('format'),
            'verified': bool(result.get('verified')),
        }

    def open_count(self) -> int:
        with self._lock:
            self._purge_locked(time.monotonic())
            return sum(1 for t in self._tickets.values() if not t.complete)


def parse_json_body(body: bytes, limit: int = 4096) -> dict | None:
    if len(body) > limit:
        return None
    try:
        data = json.loads(body.decode('utf-8'))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None
    return data if isinstance(data, dict) else None
