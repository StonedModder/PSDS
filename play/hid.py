"""The 3DS HID shared page and the hinge state that rides beside it.

Layout source: 3dbrew's ``HID_Shared_Memory`` page (the system-version
v4.4 - 9.0.0-20 format, 0x2B0 bytes used) and the structures Citra/Azahar
write in ``src/core/hle/service/hid/hid.h``::

    0x000  PAD section (0xA8):
             +0x00 u64  tick count when entry 0 was last updated
             +0x08 u64  previous such tick count
             +0x10 u32  index of the last updated pad entry (0..7)
             +0x18 f32  3D slider state (0.0 off .. 1.0 max)
             +0x1C u32  current PAD state
             +0x20 u32  raw circle-pad info (codec data)
             +0x28 8 x 0x10 pad entries:
                     +0x0 u32 buttons held
                     +0x4 u32 buttons pressed since the last HID update
                     +0x8 u32 buttons released since the last HID update
                     +0xC s16 circle-pad X (low half), s16 Y (high half)
    0x0A8  Touch section (0x60):
             +0x00/+0x08 u64 tick fields, +0x10 u32 index
             +0x18 0x8 raw touch entry (left zero here)
             +0x20 8 x 0x8 touch entries: u16 x, u16 y, u32 valid
    0x108  Accelerometer (0x50) - not routed by play/
    0x158  Gyroscope (0xE0) - not routed by play/
    0x238  DebugPad (0x78) - absent on retail units

The whole page is one 0x1000-byte block mapped read-only into the guest.

PAD button bits (3dbrew): A=0 B=1 Select=2 Start=3 Right=4 Left=5 Up=6
Down=7 R=8 L=9 X=10 Y=11.  ZL=14 and ZR=15 (New 3DS / Circle Pad Pro) and
touch=20 are the bits Citra's PadState and libctru's KEY_* use.  Bits
28..31 are the circle-pad direction flags the HID module derives from the
stick (X >= 41 right, X <= -41 left, Y >= 41 up, Y <= -41 down); per
3dbrew those ride only in the array entries, not in the current-state word.

Hinge/lid: the retail HID page has no hinge bit.  Software reads the shell
state via ``PTM:GetShellState``, so the router carries it next to the page
(:class:`play.input.GuestInputState`).
"""

from __future__ import annotations

import struct

PAGE_SIZE = 0x1000
USED_SIZE = 0x2B0
DUMP_MAGIC = b"HIDSVC1"

# Section offsets.
PAD_SECTION = 0x000
TOUCH_SECTION = 0x0A8

# PAD section fields.
PAD_TICKS = PAD_SECTION + 0x00
PAD_TICKS_PREVIOUS = PAD_SECTION + 0x08
PAD_INDEX = PAD_SECTION + 0x10
PAD_SLIDER = PAD_SECTION + 0x18
PAD_CURRENT = PAD_SECTION + 0x1C
PAD_RAW_CIRCLE = PAD_SECTION + 0x20
PAD_ENTRIES = PAD_SECTION + 0x28
PAD_ENTRY_SIZE = 0x10

# Touch section fields.
TOUCH_TICKS = TOUCH_SECTION + 0x00
TOUCH_TICKS_PREVIOUS = TOUCH_SECTION + 0x08
TOUCH_INDEX = TOUCH_SECTION + 0x10
TOUCH_RAW = TOUCH_SECTION + 0x18
TOUCH_ENTRIES = TOUCH_SECTION + 0x20
TOUCH_ENTRY_SIZE = 0x08

RING = 8  # entries per section

# Buttons.
KEY_A = 1 << 0
KEY_B = 1 << 1
KEY_SELECT = 1 << 2
KEY_START = 1 << 3
KEY_RIGHT = 1 << 4
KEY_LEFT = 1 << 5
KEY_UP = 1 << 6
KEY_DOWN = 1 << 7
KEY_R = 1 << 8
KEY_L = 1 << 9
KEY_X = 1 << 10
KEY_Y = 1 << 11
KEY_ZL = 1 << 14  # New 3DS / Circle Pad Pro
KEY_ZR = 1 << 15  # New 3DS / Circle Pad Pro
KEY_TOUCH = 1 << 20

KEY_NAMES = {
    KEY_A: "A", KEY_B: "B", KEY_SELECT: "SELECT", KEY_START: "START",
    KEY_RIGHT: "RIGHT", KEY_LEFT: "LEFT", KEY_UP: "UP", KEY_DOWN: "DOWN",
    KEY_R: "R", KEY_L: "L", KEY_X: "X", KEY_Y: "Y",
    KEY_ZL: "ZL", KEY_ZR: "ZR", KEY_TOUCH: "TOUCH",
}

# Circle-pad direction flags derived by HID module (entry words only).
CPAD_RIGHT = 1 << 28
CPAD_LEFT = 1 << 29
CPAD_UP = 1 << 30
CPAD_DOWN = 1 << 31

CPAD_RANGE = 0x9C   # circle-pad coordinate range, +-156
CPAD_THRESHOLD = 41  # direction flags at |X|/|Y| >= 41 (3dbrew)

TOP_SCREEN = (400, 240)
BOTTOM_SCREEN = (320, 240)


def key_names(buttons: int) -> list[str]:
    """Which 3DS keys a PAD word holds."""
    return [name for bit, name in KEY_NAMES.items() if buttons & bit]


class HidPage:
    """One 0x1000-byte HID shared page, updated the way HID module does.

    The class owns the ring bookkeeping (8 entries per section, tick fields
    rotating with entry 0, per-update pressed/released deltas), so callers
    feed it one sample per frame.
    """

    def __init__(self) -> None:
        self.page = bytearray(PAGE_SIZE)
        self._buttons = 0
        self._pad_index = -1
        self._touch_index = -1

    # -- whole-page state ----------------------------------------------------
    def reset(self) -> None:
        """Clear every sample: the switch-source rule of P07 (no stale state)."""
        self.page[:] = bytes(PAGE_SIZE)
        self._buttons = 0
        self._pad_index = -1
        self._touch_index = -1

    def snapshot(self) -> bytes:
        return bytes(self.page[:USED_SIZE])

    # -- persistence (the page + ring are service state) ---------------------
    def dump(self) -> bytes:
        """The whole HID service state: page, ring bookkeeping and deltas."""
        return (DUMP_MAGIC + bytes(self.page[:USED_SIZE])
                + struct.pack("<Iii", self._buttons, self._pad_index, self._touch_index))

    def load(self, blob: bytes) -> None:
        """Restore a dumped state - used to resume a session exactly."""
        expected = len(DUMP_MAGIC) + USED_SIZE + 12
        if len(blob) != expected or not blob.startswith(DUMP_MAGIC):
            raise ValueError("not a HID service dump")
        self.page = bytearray(PAGE_SIZE)
        self.page[:USED_SIZE] = blob[len(DUMP_MAGIC):len(DUMP_MAGIC) + USED_SIZE]
        self._buttons, self._pad_index, self._touch_index = struct.unpack_from(
            "<Iii", blob, len(DUMP_MAGIC) + USED_SIZE)

    # -- sliders -------------------------------------------------------------
    def set_slider(self, value: float) -> None:
        """3D slider: 0.0 (off) to 1.0 (max)."""
        struct.pack_into("<f", self.page, PAD_SLIDER, min(1.0, max(0.0, value)))

    # -- pad -----------------------------------------------------------------
    def update_pad(self, buttons: int, circle_x: int = 0, circle_y: int = 0, tick: int = 0) -> None:
        """Write one pad sample: current state plus one ring entry."""
        circle_x = min(CPAD_RANGE, max(-CPAD_RANGE, int(circle_x)))
        circle_y = min(CPAD_RANGE, max(-CPAD_RANGE, int(circle_y)))
        directions = 0
        if circle_x >= CPAD_THRESHOLD:
            directions |= CPAD_RIGHT
        if circle_x <= -CPAD_THRESHOLD:
            directions |= CPAD_LEFT
        if circle_y >= CPAD_THRESHOLD:
            directions |= CPAD_UP
        if circle_y <= -CPAD_THRESHOLD:
            directions |= CPAD_DOWN

        # The direction flags ride only in the ring entries (3dbrew), and the
        # entry word is what deltas are computed against.
        entry_word = buttons | directions
        pressed = entry_word & ~self._buttons
        released = self._buttons & ~entry_word
        self._buttons = entry_word

        struct.pack_into("<I", self.page, PAD_CURRENT, buttons)
        struct.pack_into("<I", self.page, PAD_RAW_CIRCLE, 0)

        index = (self._pad_index + 1) % RING
        self._pad_index = index
        self._rotate_tick(PAD_TICKS, PAD_TICKS_PREVIOUS, PAD_INDEX, index, tick)
        entry = PAD_ENTRIES + index * PAD_ENTRY_SIZE
        struct.pack_into("<III", self.page, entry, entry_word, pressed, released)
        struct.pack_into("<hh", self.page, entry + 0x0C, circle_x, circle_y)

    # -- touch ---------------------------------------------------------------
    def update_touch(self, x: int | None, y: int = 0, tick: int = 0) -> None:
        """Write one touch sample; ``None`` means the screen is not touched.

        Touch entries are the lower screen's 320x240 pixel coordinates; an
        untouched entry is all zero, exactly as HID module writes it.
        """
        index = (self._touch_index + 1) % RING
        self._touch_index = index
        self._rotate_tick(TOUCH_TICKS, TOUCH_TICKS_PREVIOUS, TOUCH_INDEX, index, tick)
        entry = TOUCH_ENTRIES + index * TOUCH_ENTRY_SIZE
        if x is None:
            self.page[entry:entry + TOUCH_ENTRY_SIZE] = bytes(TOUCH_ENTRY_SIZE)
            return
        x = min(BOTTOM_SCREEN[0] - 1, max(0, int(x)))
        y = min(BOTTOM_SCREEN[1] - 1, max(0, int(y)))
        struct.pack_into("<HHI", self.page, entry, x, y, 1)

    # -- internals -----------------------------------------------------------
    def _rotate_tick(self, ticks_off: int, previous_off: int, index_off: int,
                     index: int, tick: int) -> None:
        if index == 0:
            current = struct.unpack_from("<Q", self.page, ticks_off)[0]
            struct.pack_into("<Q", self.page, previous_off, current)
            struct.pack_into("<Q", self.page, ticks_off, tick)
        struct.pack_into("<I", self.page, index_off, index)
