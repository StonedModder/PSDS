"""Input routing: PS5 pad and Wii U GamePad onto the 3DS HID shared page.

Two real source shapes feed one guest-visible state:

* the **Wii U GamePad** as ``pad/transport_wup.py`` decodes it - buttons
  ``BTN_A``..``BTN_TV``, four centered stick axes, calibrated touch in pad
  screen pixels (854x480);
* the **PS5 pad** as ``ps5-baseline/src/main.cpp`` reads it - the 120-byte
  ``scePadRead`` sample (``buttons``, ``sticks_and_triggers[6]``,
  ``connected``, ``timestamp_us``).

Both become a :class:`SourceState`, which the router maps onto
:class:`play.hid.HidPage` (circle pad, touch, buttons) plus the hinge state
that rides beside the page (the real 3DS reads the shell via
``PTM:GetShellState`` - see :mod:`play.hid`).

Button mapping is position-preserving by default (each face button goes to
the same physical position on the 3DS), with an explicit ``remap`` table for
players who want name-preserving instead.  ZL/ZR and the right stick (C
Stick) only exist behind the Circle Pad Pro / New 3DS switch (P05); with
``extended=False`` they are reported as host actions, never sent to the
guest.  Unmapped source buttons (GamePad TV, PS button, touchpad click) are
host actions too - the router reports them so nothing is double-fed.

Touch routing (P03): the 3D touch screen is the **lower** screen only.  Each
host surface (TV, GamePad, DualSense touchpad) carries a :class:`ScreenLayout`
saying where the lower image sits on it; touches over the top image or the
black bars are dropped, a drag that leaves the lower image clamps to its
edge, and pen-up clears the entry.
"""

from __future__ import annotations

import json
import struct
from dataclasses import dataclass, field

from play import hid
from pad import transport_wup as wup

BOTTOM_W, BOTTOM_H = hid.BOTTOM_SCREEN

# -- host surfaces and where the lower screen sits on them ------------------


@dataclass(frozen=True)
class Rect:
    x: int
    y: int
    w: int
    h: int

    def contains(self, px: int, py: int) -> bool:
        return self.x <= px < self.x + self.w and self.y <= py < self.y + self.h


@dataclass(frozen=True)
class ScreenLayout:
    """Where the two 3DS screens sit on one host surface.

    ``lower`` is the touch target: it is where the lower screen's image is
    drawn (full surface for "GamePad shows the lower screen", a letterboxed
    rect for side-by-side, ``None`` when the lower image is not shown - a
    top-only layout drops all touches).
    """

    name: str
    lower: Rect | None
    top: Rect | None = None


def tv_side_by_side(surface_w: int = 1920, surface_h: int = 1080) -> ScreenLayout:
    """Both screens side by side at one scale: top left, lower right (touch right)."""
    scale = min(surface_w / (400 + 320), surface_h / 240)
    top_w, top_h = int(400 * scale), int(240 * scale)
    lower_w, lower_h = int(320 * scale), int(240 * scale)
    top = Rect(0, (surface_h - top_h) // 2, top_w, top_h)
    lower = Rect(surface_w - lower_w, (surface_h - lower_h) // 2, lower_w, lower_h)
    return ScreenLayout("tv-side-by-side", lower=lower, top=top)


def pad_lower_full(surface_w: int = 854, surface_h: int = 480) -> ScreenLayout:
    """The GamePad shows the lower screen across its whole panel."""
    return ScreenLayout("pad-lower-full", lower=Rect(0, 0, surface_w, surface_h))


def pad_top_only(surface_w: int = 854, surface_h: int = 480) -> ScreenLayout:
    """Top-only on the GamePad: no touch target at all (P03)."""
    return ScreenLayout("pad-top-only", lower=None, top=Rect(0, 0, surface_w, surface_h))


# -- normalized source state -------------------------------------------------

@dataclass(frozen=True)
class SourceState:
    """One poll from any source, in source-neutral units."""

    name: str = ""
    buttons: frozenset[str] = frozenset()
    left: tuple[float, float] = (0.0, 0.0)    # -1.0 .. 1.0, +y is up
    right: tuple[float, float] = (0.0, 0.0)   # C Stick (New 3DS), not HID
    touch: tuple[int, int] | None = None      # pixels on the source surface
    surface: tuple[int, int] = (0, 0)         # the surface the touch lives on
    hinge_closed: bool = False                # lid / hinge state


def _norm(value: int, span: int) -> float:
    scaled = value / span
    return -1.0 if scaled < -1.0 else 1.0 if scaled > 1.0 else scaled


def from_wup(report: wup.Input, *, width: int = 854, height: int = 480) -> SourceState:
    """The real GamePad input shape (pad/transport_wup.py) to a SourceState.

    Stick values are the decoded offsets from centre (``raw - 0x800 -
    learned centre``); within ``wup.STICK_CALM`` of centre reads as rest.
    """
    buttons = frozenset(name for bit, name in wup.BUTTON_NAMES if report.buttons & bit)
    dead = wup.STICK_CALM

    def stick(x: int, y: int) -> tuple[float, float]:
        return (_norm(0 if abs(x) < dead else x, 0x800),
                _norm(0 if abs(y) < dead else y, 0x800))

    touch = (report.tx, report.ty) if report.touched else None
    return SourceState(name="gamepad", buttons=buttons,
                       left=stick(report.lx, report.ly), right=stick(report.rx, report.ry),
                       touch=touch, surface=(width, height))


# scePad button bits: the subset OPTIONS/UP/RIGHT/DOWN/LEFT/CIRCLE/CROSS is
# validated in ps5-baseline/src/main.cpp; the rest use the same word.
PS5_L3 = 0x00000002
PS5_R3 = 0x00000004
PS5_OPTIONS = 0x00000008
PS5_UP = 0x00000010
PS5_RIGHT = 0x00000020
PS5_DOWN = 0x00000040
PS5_LEFT = 0x00000080
PS5_L2 = 0x00000100
PS5_R2 = 0x00000200
PS5_L1 = 0x00000400
PS5_R1 = 0x00000800
PS5_TRIANGLE = 0x00001000
PS5_CIRCLE = 0x00002000
PS5_CROSS = 0x00004000
PS5_SQUARE = 0x00008000
PS5_TOUCHPAD = 0x00100000

PS5_BUTTONS = (
    (PS5_L3, "l3"), (PS5_R3, "r3"), (PS5_OPTIONS, "options"),
    (PS5_UP, "up"), (PS5_RIGHT, "right"), (PS5_DOWN, "down"), (PS5_LEFT, "left"),
    (PS5_L2, "l2"), (PS5_R2, "r2"), (PS5_L1, "l1"), (PS5_R1, "r1"),
    (PS5_TRIANGLE, "triangle"), (PS5_CIRCLE, "circle"),
    (PS5_CROSS, "cross"), (PS5_SQUARE, "square"), (PS5_TOUCHPAD, "touchpad"),
)

PS5_SAMPLE_SIZE = 120
TOUCHPAD_SURFACE = (1920, 960)  # DualSense touchpad native resolution


@dataclass(frozen=True)
class Ps5Sample:
    """One 120-byte scePadRead sample, fields as the baseline parses them."""

    buttons: int = 0
    sticks_and_triggers: bytes = b"\x80\x80\x80\x80\x00\x00"
    connected: bool = True
    timestamp_us: int = 0
    touch: tuple[int, int] | None = None  # first active touchpad point

    @classmethod
    def from_bytes(cls, raw: bytes, touch: tuple[int, int] | None = None) -> "Ps5Sample":
        if len(raw) != PS5_SAMPLE_SIZE:
            raise ValueError("not a pad sample")
        buttons = struct.unpack_from("<I", raw, 0)[0]
        sticks = bytes(raw[4:10])
        connected = struct.unpack_from("<i", raw, 76)[0]
        timestamp_us = struct.unpack_from("<Q", raw, 80)[0]
        return cls(buttons=buttons, sticks_and_triggers=sticks,
                   connected=connected != 0, timestamp_us=timestamp_us, touch=touch)


def from_ps5(sample: Ps5Sample) -> SourceState:
    """A PS5 sample to a SourceState (sticks centred at 128)."""
    buttons = frozenset(name for bit, name in PS5_BUTTONS if sample.buttons & bit)
    sticks = sample.sticks_and_triggers

    def stick(i: int) -> tuple[float, float]:
        return (_norm(sticks[i] - 128, 128), _norm(sticks[i + 1] - 128, 128))

    return SourceState(name="ps5", buttons=buttons, left=stick(0), right=stick(2),
                       touch=sample.touch, surface=TOUCHPAD_SURFACE)


# -- button mapping ----------------------------------------------------------

# Position-preserving defaults: each face button goes to the same physical
# position on the 3DS (GamePad A is right = 3DS A; PS5 circle is right = 3DS A).
WUP_TO_3DS = {
    "A": "A", "B": "B", "X": "X", "Y": "Y",
    "Up": "UP", "Down": "DOWN", "Left": "LEFT", "Right": "RIGHT",
    "L": "L", "R": "R", "ZL": "ZL", "ZR": "ZR",
    "+": "START", "-": "SELECT",
}
PS5_TO_3DS = {
    "cross": "B", "circle": "A", "triangle": "X", "square": "Y",
    "up": "UP", "down": "DOWN", "left": "LEFT", "right": "RIGHT",
    "l1": "L", "r1": "R", "l2": "ZL", "r2": "ZR",
    "options": "START", "share": "SELECT",
}
HOST_ACTIONS = {"TV", "L3", "R3", "ps", "touchpad", "home"}  # never guest buttons

TARGET_KEYS = {
    "A": hid.KEY_A, "B": hid.KEY_B, "X": hid.KEY_X, "Y": hid.KEY_Y,
    "UP": hid.KEY_UP, "DOWN": hid.KEY_DOWN, "LEFT": hid.KEY_LEFT, "RIGHT": hid.KEY_RIGHT,
    "L": hid.KEY_L, "R": hid.KEY_R, "ZL": hid.KEY_ZL, "ZR": hid.KEY_ZR,
    "START": hid.KEY_START, "SELECT": hid.KEY_SELECT,
}
EXTENDED_KEYS = {"ZL", "ZR"}  # Circle Pad Pro / New 3DS only (P05)


# -- touch routing (P03) -----------------------------------------------------


class TouchRouter:
    """Map a host-surface point to the 3DS lower screen - and only that."""

    def __init__(self, layout: ScreenLayout) -> None:
        self.layout = layout
        self._engaged = False

    def pen_down(self, px: int, py: int) -> tuple[int, int] | None:
        """A new touch must land on the lower image; bars and the top image drop."""
        if self.layout.lower is None or not self.layout.lower.contains(px, py):
            self._engaged = False
            return None
        self._engaged = True
        return self._map(px, py)

    def drag(self, px: int, py: int) -> tuple[int, int] | None:
        """While the pen is down the point clamps at the lower image's edge."""
        if not self._engaged:
            return None
        return self._map(px, py)

    def pen_up(self) -> None:
        self._engaged = False

    @property
    def engaged(self) -> bool:
        return self._engaged

    def set_engaged(self, flag: bool) -> None:
        """Restore engagement across a resume (part of the router's state)."""
        self._engaged = bool(flag)

    def _map(self, px: int, py: int) -> tuple[int, int]:
        rect = self.layout.lower
        assert rect is not None  # engaged implies a lower rect
        x = min(rect.w - 1, max(0, px - rect.x))
        y = min(rect.h - 1, max(0, py - rect.y))
        return (min(BOTTOM_W - 1, x * BOTTOM_W // rect.w),
                min(BOTTOM_H - 1, y * BOTTOM_H // rect.h))


# -- the router --------------------------------------------------------------


@dataclass
class RouteConfig:
    """How source input becomes guest input."""

    extended: bool = False          # Circle Pad Pro / New 3DS: ZL, ZR, C Stick
    combine: bool = False           # upstream rule: OR buttons, strongest stick
    remap: dict[str, str] = field(default_factory=dict)  # source name -> 3DS key


@dataclass(frozen=True)
class GuestInputState:
    """One frame's guest-visible input."""

    hid: bytes              # the 0x2B0-used HID shared page
    shell_closed: bool      # hinge/lid (PTM:GetShellState on real hardware)
    c_stick: tuple[float, float] = (0.0, 0.0)  # New 3DS; ir:rst, not the HID page
    unmapped: tuple[str, ...] = ()              # host actions seen this frame


class InputRouter:
    """Route one or more sources onto the HID page, once per frame.

    ``mode="single"``: one explicit owner drives the guest (default); the
    router never merges two pads' presses.  Switching owners first clears
    every stale held button, stick position and touch (P07).
    ``mode="combine"``: the upstream rule - buttons OR'd across sources,
    the strongest stick deflection wins, touches from one owner only.
    Either way pressed/released deltas are computed once against the merged
    word, so a button can never be pressed twice.
    """

    def __init__(self, *, mode: str = "single", config: RouteConfig | None = None) -> None:
        if mode not in ("single", "combine"):
            raise ValueError("mode must be 'single' or 'combine'")
        self.mode = mode
        self.config = config or RouteConfig()
        self.hid = hid.HidPage()
        self._states: dict[str, SourceState] = {}
        self._touch: dict[str, TouchRouter] = {}
        self._last_touch: tuple[str, tuple[int, int]] | None = None
        self.owner: str | None = None

    # -- sources -------------------------------------------------------------
    def connect(self, name: str, layout: ScreenLayout) -> None:
        self._touch[name] = TouchRouter(layout)

    def disconnect(self, name: str) -> None:
        self._states.pop(name, None)
        self._touch.pop(name, None)
        if self._last_touch and self._last_touch[0] == name:
            self._last_touch = None
        if self.owner == name:
            self.owner = None
            self.hid.reset()

    def switch_to(self, name: str) -> None:
        """Change the driving source; stale state is cleared first (P07)."""
        self.hid.reset()
        for router in self._touch.values():
            router.pen_up()
        self._last_touch = None
        self.owner = name

    # -- persistence (input routing state is service state) ------------------
    def dump_service_state(self) -> bytes:
        """Everything the router must carry across a resume, HID page included."""
        payload = {
            "hid": self.hid.dump().hex(),
            "owner": self.owner,
            "last_touch": list(self._last_touch) if self._last_touch else None,
            "engaged": {name: router.engaged for name, router in self._touch.items()},
        }
        return json.dumps(payload, sort_keys=True).encode()

    def restore_service_state(self, blob: bytes) -> None:
        payload = json.loads(blob.decode())
        self.hid.load(bytes.fromhex(payload["hid"]))
        self.owner = payload["owner"]
        last = payload["last_touch"]
        self._last_touch = (last[0], (last[1][0], last[1][1])) if last else None
        for name, flag in payload["engaged"].items():
            if name in self._touch:
                self._touch[name].set_engaged(flag)

    # -- per-frame routing ---------------------------------------------------
    def submit(self, state: SourceState, tick: int = 0) -> GuestInputState:
        """Feed one source's poll and return the frame's guest input."""
        previous = self._states.get(state.name)
        touch_point = self._route_touch(previous, state, self._touch.get(state.name))
        if touch_point is not None:
            self._last_touch = (state.name, touch_point)
        self._states[state.name] = state
        return self._build(tick)

    def _route_touch(self, previous: SourceState | None, state: SourceState,
                     router: TouchRouter | None) -> tuple[int, int] | None:
        if router is None:
            return None
        was = previous.touch if previous else None
        if state.touch is None:
            if was is not None:
                router.pen_up()
                if self._last_touch and self._last_touch[0] == state.name:
                    self._last_touch = None
            return None
        if was is None:
            return router.pen_down(*state.touch)
        return router.drag(*state.touch)

    def _build(self, tick: int) -> GuestInputState:
        active = self._active_states()
        buttons = 0
        unmapped: list[str] = []
        for state in active:
            buttons |= self._map_buttons(state, unmapped)
        circle_x, circle_y, c_stick = self._map_sticks(active)
        self.hid.update_pad(buttons, circle_x, circle_y, tick)

        touch_point = self._last_touch[1] if self._last_touch else None
        if touch_point is not None:
            self.hid.update_touch(touch_point[0], touch_point[1], tick)
        else:
            self.hid.update_touch(None, tick=tick)

        shell_closed = any(state.hinge_closed for state in active)
        return GuestInputState(hid=self.hid.snapshot(), shell_closed=shell_closed,
                               c_stick=c_stick, unmapped=tuple(sorted(set(unmapped))))

    def _active_states(self) -> list[SourceState]:
        if self.mode == "combine":
            return list(self._states.values())
        if self.owner is not None:
            state = self._states.get(self.owner)
            return [state] if state is not None else []
        if len(self._states) == 1:
            return list(self._states.values())
        return []  # two sources and no owner: nothing drives the guest

    def _map_buttons(self, state: SourceState, unmapped: list[str]) -> int:
        table = WUP_TO_3DS if state.name == "gamepad" else PS5_TO_3DS
        buttons = 0
        for source_name in state.buttons:
            target = self.config.remap.get(source_name, table.get(source_name))
            if target is None or source_name in HOST_ACTIONS:
                unmapped.append(source_name)
                continue
            if target in EXTENDED_KEYS and not self.config.extended:
                unmapped.append(source_name)
                continue
            key = TARGET_KEYS.get(target)
            if key is None:
                unmapped.append(source_name)
                continue
            buttons |= key
        return buttons

    def _map_sticks(self, active: list[SourceState]) -> tuple[int, int, tuple[float, float]]:
        def strength(state: SourceState) -> float:
            return abs(state.left[0]) + abs(state.left[1])

        if not active:
            return 0, 0, (0.0, 0.0)
        # Strongest-stick rule: the most deflected source owns the circle pad.
        best = max(active, key=strength)
        circle_x = round(best.left[0] * hid.CPAD_RANGE)
        circle_y = round(best.left[1] * hid.CPAD_RANGE)
        c_stick = best.right if self.config.extended else (0.0, 0.0)
        return circle_x, circle_y, c_stick
