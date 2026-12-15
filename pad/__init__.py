"""PSDS pad library — Python reference matching pad/include/psds_pad.h."""
from __future__ import annotations

from .errors import Status, status_str
from .pairing import PadInfo, detect, pairing_begin, pairing_cancel, pairing_confirm
from .registry import forget, registry_close, registry_open, remember
from .session import session_audio, session_close, session_frame, session_input, session_open

__all__ = [
    "Status",
    "status_str",
    "PadInfo",
    "registry_open",
    "registry_close",
    "detect",
    "pairing_begin",
    "pairing_confirm",
    "pairing_cancel",
    "remember",
    "forget",
    "session_open",
    "session_frame",
    "session_input",
    "session_audio",
    "session_close",
]
