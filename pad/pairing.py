"""Pad detection and pairing challenge/confirm."""
from __future__ import annotations

from dataclasses import dataclass

from .errors import Status
from .registry import PAD_ID_MAX, Registry, _valid_id
from .transport import EXPECTED_VERSION, FakeTransport, random_code

CODE_LEN = 6


@dataclass
class PadInfo:
    pad_id: str
    name: str
    version: int
    waiting: bool
    paired: bool


@dataclass
class Pairing:
    reg: Registry
    pad_id: str
    code: str
    deadline_ms: int
    consumed: bool = False
    cancelled: bool = False


def _transport(reg: Registry) -> FakeTransport:
    if reg.transport is None:
        reg.transport = FakeTransport()
    return reg.transport


def detect(reg: Registry, timeout_ms: int = 3000) -> tuple[Status, list[PadInfo]]:
    if reg.closed:
        return Status.INVALID, []
    if timeout_ms < 0:
        return Status.INVALID, []
    tr = _transport(reg)
    found = []
    for pad in tr.list_waiting(timeout_ms):
        found.append(
            PadInfo(
                pad_id=pad.pad_id,
                name=pad.name[:24],
                version=pad.version,
                waiting=pad.waiting,
                paired=pad.pad_id in reg.tokens,
            )
        )
        if len(found) >= 8:
            break
    return Status.OK, found


def pairing_begin(
    reg: Registry, pad_id: str, timeout_ms: int = 120000
) -> tuple[Status, Pairing | None, str]:
    if reg.closed or not _valid_id(pad_id, PAD_ID_MAX):
        return Status.INVALID, None, ""
    if timeout_ms <= 0:
        return Status.INVALID, None, ""
    tr = _transport(reg)
    pad = tr.find(pad_id)
    if pad is None:
        return Status.NOT_FOUND, None, ""
    if pad.version != EXPECTED_VERSION:
        return Status.INCOMPATIBLE, None, ""
    if pad.busy:
        return Status.BUSY, None, ""
    code = random_code(CODE_LEN)
    pairing = Pairing(
        reg=reg,
        pad_id=pad_id,
        code=code,
        deadline_ms=tr.monotonic_ms() + timeout_ms,
    )
    return Status.OK, pairing, code


def pairing_confirm(pairing: Pairing | None, code: str) -> tuple[Status, str | None]:
    if pairing is None or pairing.cancelled or pairing.consumed:
        return Status.INVALID, None
    if not isinstance(code, str) or len(code) != CODE_LEN or not code.isdigit():
        return Status.INVALID, None
    tr = _transport(pairing.reg)
    if tr.monotonic_ms() > pairing.deadline_ms:
        pairing.consumed = True
        return Status.EXPIRED, None
    if not hmac_compare(pairing.code, code):
        return Status.DENIED, None
    pad = tr.find(pairing.pad_id)
    if pad is None:
        pairing.consumed = True
        return Status.NOT_FOUND, None
    # Token binds app + pad + successful typed code; not reusable across apps.
    token = tr.issue_token(pairing.reg.app_id, pad, code)
    pairing.consumed = True
    return Status.OK, token


def pairing_cancel(pairing: Pairing | None) -> None:
    if pairing is None:
        return
    pairing.cancelled = True
    pairing.consumed = True


def hmac_compare(left: str, right: str) -> bool:
    if len(left) != len(right):
        return False
    result = 0
    for a, b in zip(left.encode("ascii"), right.encode("ascii")):
        result |= a ^ b
    return result == 0
