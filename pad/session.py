"""Stream session: open / frame / input / audio / close."""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

from .errors import Status
from .registry import PAD_ID_MAX, Registry, _valid_id, _valid_token, remembered_token
from .transport import FakePad, FakeTransport

WIDTH = 854
HEIGHT = 480
RGBA_BYTES = WIDTH * HEIGHT * 4


@dataclass
class Session:
    reg: Registry
    pad: FakePad
    closed: bool = False
    frames_sent: int = 0
    audio_frames_sent: int = 0
    last_input: dict[str, Any] = field(default_factory=dict)


def _transport(reg: Registry) -> FakeTransport:
    if reg.transport is None:
        reg.transport = FakeTransport()
    return reg.transport


def session_open(
    reg: Registry,
    pad_id: str,
    token: str | None,
    timeout_ms: int = 30000,
) -> tuple[Status, Session | None]:
    _ = timeout_ms
    if reg.closed or not _valid_id(pad_id, PAD_ID_MAX):
        return Status.INVALID, None
    use = token if token is not None else remembered_token(reg, pad_id)
    if use is None or not _valid_token(use):
        return Status.DENIED, None
    tr = _transport(reg)
    pad = tr.find(pad_id)
    if pad is None:
        return Status.NOT_FOUND, None
    if not tr.verify_token(reg.app_id, pad, use):
        return Status.DENIED, None
    # Explicit token that isn't remembered still must have been issued for this app.
    st = tr.open_session(pad)
    if st != Status.OK:
        return st, None
    session = Session(reg=reg, pad=pad)
    session.last_input = dict(pad.input_state) if pad.input_state else _neutral()
    return Status.OK, session


def session_frame(session: Session | None, pixels: bytes | bytearray, stride: int, format: str) -> Status:
    if session is None or session.closed:
        return Status.CLOSED
    if format not in ("RGBA", "BGRA"):
        return Status.INVALID
    if stride < WIDTH * 4:
        return Status.INVALID
    need = stride * (HEIGHT - 1) + WIDTH * 4
    if not isinstance(pixels, (bytes, bytearray)) or len(pixels) < need:
        return Status.INVALID
    session.pad.frames.append({"format": format, "stride": stride, "bytes": len(pixels)})
    session.frames_sent += 1
    return Status.OK


def session_audio(session: Session | None, lr: bytes | bytearray, frames: int) -> Status:
    if session is None or session.closed:
        return Status.CLOSED
    if frames < 0 or not isinstance(lr, (bytes, bytearray)):
        return Status.INVALID
    if len(lr) < frames * 4:
        return Status.INVALID
    session.pad.audio_chunks.append(frames)
    session.audio_frames_sent += frames
    return Status.OK


def session_input(session: Session | None) -> tuple[Status, dict[str, Any] | None]:
    if session is None or session.closed:
        return Status.CLOSED, None
    state = session.pad.input_state or _neutral()
    session.last_input = dict(state)
    return Status.OK, dict(state)


def session_close(session: Session | None) -> None:
    if session is None or session.closed:
        return
    tr = _transport(session.reg)
    tr.close_session(session.pad)
    session.closed = True


def _neutral() -> dict[str, Any]:
    return {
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
