"""Failure codes mirrored from PsdsPadStatus in psds_pad.h."""
from __future__ import annotations

from enum import IntEnum


class Status(IntEnum):
    OK = 0
    INVALID = 1
    NOT_FOUND = 2
    BUSY = 3
    DENIED = 4
    EXPIRED = 5
    INCOMPATIBLE = 6
    IO = 7
    CLOSED = 8
    NO_MEMORY = 9
    ALREADY = 10
    CANCELLED = 11


_STRINGS = {
    Status.OK: "ok",
    Status.INVALID: "invalid",
    Status.NOT_FOUND: "not_found",
    Status.BUSY: "busy",
    Status.DENIED: "denied",
    Status.EXPIRED: "expired",
    Status.INCOMPATIBLE: "incompatible",
    Status.IO: "io",
    Status.CLOSED: "closed",
    Status.NO_MEMORY: "no_memory",
    Status.ALREADY: "already",
    Status.CANCELLED: "cancelled",
}


def status_str(status: Status | int) -> str:
    try:
        return _STRINGS[Status(status)]
    except (ValueError, KeyError):
        return "invalid"
