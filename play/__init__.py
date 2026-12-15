"""PSDS play layer: the play loop, input routing, saves and snapshots.

Four pieces, each answering a slice of `wiki/23-Play.md`:

* :mod:`play.loop`     - the frame loop: 59.83 Hz pacing, per-frame CPU /
                         graphics / audio scheduling, fast-forward.
* :mod:`play.hid`      - the 3DS HID shared page (3dbrew HID_Shared_Memory).
* :mod:`play.input`    - PS5 pad and Wii U GamePad (pad/transport_wup.py) to
                         HID page routing, including touch to the second
                         screen (P03-P07).
* :mod:`play.saves`    - 3DS save import/export under ``/data/PSDS/saves``
                         keyed by a game fingerprint, with corruption
                         detection and migrate/repair (S02-S08).
* :mod:`play.snapshot` - guest-state snapshots (memory + service state) for
                         exact resume (E01-E03).
"""

from play.hid import HidPage
from play.input import GuestInputState, InputRouter, ScreenLayout
from play.loop import PlayLoop, RunReport
from play.saves import GameIdentity, SaveStore
from play.snapshot import GuestState, SnapshotStore

__all__ = [
    "GameIdentity",
    "GuestInputState",
    "GuestState",
    "HidPage",
    "InputRouter",
    "PlayLoop",
    "RunReport",
    "SaveStore",
    "ScreenLayout",
    "SnapshotStore",
]
