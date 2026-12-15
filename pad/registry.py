"""Per-app remembered pad tokens. No shared global secret."""
from __future__ import annotations

import json
import os
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from .errors import Status

APP_ID_MAX = 64
PAD_ID_MAX = 64
TOKEN_MAX = 65
TOKEN_HEX_LEN = 64  # 32 bytes


@dataclass
class Registry:
    app_id: str
    path: str | None = None
    tokens: dict[str, str] = field(default_factory=dict)  # pad_id -> hex token
    closed: bool = False
    # Injectable discovery/session backend for tests and the web UI.
    transport: Any = None


def _valid_id(value: str | None, limit: int) -> bool:
    return isinstance(value, str) and 0 < len(value) <= limit and "\0" not in value


def _valid_token(token: str | None) -> bool:
    if not isinstance(token, str) or len(token) != TOKEN_HEX_LEN:
        return False
    try:
        int(token, 16)
    except ValueError:
        return False
    return True


def registry_open(app_id: str, path: str | None, transport: Any = None) -> tuple[Status, Registry | None]:
    if not _valid_id(app_id, APP_ID_MAX):
        return Status.INVALID, None
    tokens: dict[str, str] = {}
    if path is not None:
        p = Path(path)
        if p.is_file():
            try:
                data = json.loads(p.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError):
                return Status.IO, None
            if not isinstance(data, dict) or data.get("app_id") != app_id:
                return Status.DENIED, None
            raw = data.get("tokens", {})
            if not isinstance(raw, dict):
                return Status.IO, None
            for pad_id, token in raw.items():
                if not _valid_id(pad_id, PAD_ID_MAX) or not _valid_token(token):
                    return Status.IO, None
                tokens[pad_id] = token
        else:
            # Create empty store so callers see the file after close/remember.
            try:
                p.parent.mkdir(parents=True, exist_ok=True)
                _atomic_write(p, {"app_id": app_id, "tokens": {}})
            except OSError:
                return Status.IO, None
    return Status.OK, Registry(app_id=app_id, path=path, tokens=tokens, transport=transport)


def registry_close(reg: Registry | None) -> None:
    if reg is None or reg.closed:
        return
    _persist(reg)
    reg.closed = True
    reg.tokens.clear()


def _persist(reg: Registry) -> Status:
    if reg.path is None or reg.closed:
        return Status.OK
    try:
        _atomic_write(Path(reg.path), {"app_id": reg.app_id, "tokens": dict(reg.tokens)})
    except OSError:
        return Status.IO
    return Status.OK


def _atomic_write(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=".psds-pad-", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, separators=(",", ":"), sort_keys=True)
            fh.write("\n")
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def remember(reg: Registry, pad_id: str, token: str) -> Status:
    if reg.closed or not _valid_id(pad_id, PAD_ID_MAX) or not _valid_token(token):
        return Status.INVALID
    if pad_id in reg.tokens and reg.tokens[pad_id] == token:
        return Status.ALREADY
    reg.tokens[pad_id] = token
    return _persist(reg)


def forget(reg: Registry, pad_id: str) -> Status:
    if reg.closed or not _valid_id(pad_id, PAD_ID_MAX):
        return Status.INVALID
    if pad_id not in reg.tokens:
        return Status.NOT_FOUND
    del reg.tokens[pad_id]
    return _persist(reg)


def remembered_token(reg: Registry, pad_id: str) -> str | None:
    if reg.closed:
        return None
    return reg.tokens.get(pad_id)
