"""Injectable Stream stand-in used by tests and the web UI.

Real UDP discovery stays behind this seam. The reference implementation never
auto-trusts a pad that merely announces itself.
"""
from __future__ import annotations

import hashlib
import hmac
import os
import secrets
import time
from dataclasses import dataclass, field

from .errors import Status

EXPECTED_VERSION = 3


@dataclass
class FakePad:
    pad_id: str
    name: str = "GamePad"
    version: int = EXPECTED_VERSION
    waiting: bool = True
    busy: bool = False
    # Secret material local to this pad instance — never a global shared secret.
    device_secret: bytes = field(default_factory=lambda: secrets.token_bytes(32))
    # Tokens successfully issued per app_id (explicit pairing only).
    issued: dict[str, set[str]] = field(default_factory=dict)
    input_state: dict = field(default_factory=dict)
    frames: list = field(default_factory=list)
    audio_chunks: list = field(default_factory=list)
    closed: bool = False


@dataclass
class FakeTransport:
    pads: list[FakePad] = field(default_factory=list)
    now_ms: int | None = None

    def monotonic_ms(self) -> int:
        if self.now_ms is not None:
            return self.now_ms
        return int(time.monotonic() * 1000)

    def list_waiting(self, timeout_ms: int) -> list[FakePad]:
        _ = timeout_ms
        return [p for p in self.pads if p.waiting and not p.closed]

    def find(self, pad_id: str) -> FakePad | None:
        for pad in self.pads:
            if pad.pad_id == pad_id and not pad.closed:
                return pad
        return None

    def issue_token(self, app_id: str, pad: FakePad, code: str) -> str:
        """Derive a per-app token from pad-local secret + app_id + code.

        There is no shared global secret: each pad carries its own device_secret,
        and each app_id produces a distinct token.
        """
        msg = f"{app_id}\0{pad.pad_id}\0{code}".encode("utf-8")
        digest = hmac.new(pad.device_secret, msg, hashlib.sha256).hexdigest()
        pad.issued.setdefault(app_id, set()).add(digest)
        return digest

    def verify_token(self, app_id: str, pad: FakePad, token: str) -> bool:
        if not isinstance(token, str) or len(token) != 64:
            return False
        try:
            int(token, 16)
        except ValueError:
            return False
        return token in pad.issued.get(app_id, ())

    def open_session(self, pad: FakePad) -> Status:
        if pad.busy:
            return Status.BUSY
        if not pad.waiting:
            return Status.NOT_FOUND
        pad.busy = True
        pad.waiting = False
        return Status.OK

    def close_session(self, pad: FakePad) -> None:
        pad.busy = False
        pad.waiting = True
        # Neutral controls on close.
        pad.input_state = {
            "buttons": 0,
            "lx": 0,
            "ly": 0,
            "rx": 0,
            "ry": 0,
            "touched": 0,
            "tx": 0,
            "ty": 0,
            "accel": [0, 0, -8200],
            "gyro": [0, 0, 0],
            "volume": 128,
            "backlight": 4,
            "battery": 100,
            "charging": 0,
            "plugged": 0,
        }


def random_code(length: int = 6) -> str:
    # Cryptographic digits for the console display / user typing step.
    return "".join(str(secrets.randbelow(10)) for _ in range(length))


def new_entropy_token() -> str:
    return os.urandom(32).hex()
