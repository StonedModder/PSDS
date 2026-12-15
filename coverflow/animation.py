"""Selection state and eased snapping.

The animation is a first-order lag: ``pos`` approaches the target with time
constant ``TAU``. That choice is deliberate —

* it is closed under time subdivision (``exp(-dt1) * exp(-dt2) == exp(-(dt1+dt2))``),
  so the same motion results whether the host runs at 30, 60 or 120 Hz, and a
  test can assert frame-rate independence exactly;
* it never overshoots, so the carousel cannot wobble;
* it snaps to the exact target once inside ``SNAP_EPSILON``, so a settled
  carousel has bit-identical state and stops consuming work.

No module here reads the clock: ``advance`` is a pure function of
``(state, dt)``.
"""

from dataclasses import dataclass, replace
import math

# Seconds to cover 1 - 1/e of the remaining distance.
TAU = 0.08
# Below this the carousel is snapped exactly onto the selection.
SNAP_EPSILON = 1e-3

# Keyboard and gamepad names, both mapped onto four actions. The native port
# and the debugger fire the same action names, so navigation stays testable
# without a pad attached.
KEYS = {
    "Left": "prev",
    "Right": "next",
    "a": "prev",
    "d": "next",
    "dpad_left": "prev",
    "dpad_right": "next",
    "l1": "prev",
    "r1": "next",
    "PageUp": "prev",
    "PageDown": "next",
    "Home": "first",
    "End": "last",
    "dpad_up": "first",
    "dpad_down": "last",
    "l2": "first",
    "r2": "last",
    # SPEC 10: the host owns selection; the arc only has to report the press.
    "cross": "confirm",
    "enter": "confirm",
    "space": "confirm",
    "circle": "back",
    "escape": "back",
}

# Drag gain, from SPEC 5: ~4 slots across the 512 px element width, i.e.
# 0.0078 slots per pixel. The reference's 6.5 rad across the element would be
# 20.7 of our 18-degree slots, far too fast for a row.
DRAG_SLOTS_PER_PX = 4.0 / 512.0

_ACTIONS = ("prev", "next", "first", "last", "confirm", "back")
_LOOKUP = {name.strip().lower(): action for name, action in KEYS.items()}
_LOOKUP.update({action: action for action in _ACTIONS})


@dataclass(frozen=True, slots=True)
class NavState:
    """Where the carousel is: a canonical selection plus a continuous position."""

    count: int
    selected: int = 0
    pos: float = 0.0
    wrap: bool = True

    def __post_init__(self):
        if self.count < 0:
            raise ValueError("count must be non-negative")
        if not 0 <= self.selected < max(self.count, 1):
            raise ValueError("selected out of range")

    @property
    def target(self) -> float:
        """The continuous position the animation is heading for."""
        return unwrap_target(self.count, self.pos, self.selected, self.wrap)


def clamp_index(count: int, index: int, wrap: bool = True) -> int:
    """Fold an index into ``0 .. count-1``, wrapping or clamping."""
    if count <= 0:
        return 0
    if wrap:
        return index % count
    return min(max(index, 0), count - 1)


def unwrap_target(count: int, pos: float, index: int, wrap: bool = True) -> float:
    """Nearest continuous target to ``pos`` for the canonical selection ``index``.

    With wrapping, moving forward from the last item animates to ``count``
    (i.e. index 0 one lap ahead) instead of sliding all the way back, so the
    carousel always takes the short way round.
    """
    if count <= 1:
        return 0.0
    base = float(index)
    if not wrap:
        return base
    return base + round((pos - base) / count) * count


def is_settled(state: NavState) -> bool:
    """True when the animation has nothing left to do."""
    return state.pos == state.target


def step(state: NavState, delta: int) -> NavState:
    """Move the selection by ``delta`` slots, honouring wrap and clamping."""
    if state.count <= 1:
        return state
    return replace(state, selected=clamp_index(state.count, state.selected + delta, state.wrap))


def select(state: NavState, index: int) -> NavState:
    """Jump the selection to ``index`` (still animated, never snapped)."""
    if state.count <= 1:
        return state
    return replace(state, selected=clamp_index(state.count, index, state.wrap))


def press(state: NavState, key: str) -> NavState:
    """Apply one keyboard/gamepad input. Unknown names raise ``KeyError``."""
    try:
        action = _LOOKUP[key.strip().lower()]
    except KeyError:
        raise KeyError(f"unknown navigation key: {key!r}") from None
    if action == "prev":
        return step(state, -1)
    if action == "next":
        return step(state, 1)
    if action == "first":
        return select(state, 0)
    if action == "last":
        return select(state, state.count - 1)
    return state  # "confirm"/"back": the caller decides what a selection means.


def drag(state: NavState, dx: float, *, slots_per_px: float = DRAG_SLOTS_PER_PX) -> NavState:
    """Move the carousel with a pointer drag, then snap on release.

    The position follows the pointer continuously (so the arc moves under the
    finger), the selection becomes whatever slot is nearest, and ``advance``
    does the snapping once the pointer is released. Horizontal only: the
    reference keeps vertical drags for the page (SPEC 5).
    """
    if state.count <= 1 or dx == 0.0:
        return state
    pos = state.pos + dx * slots_per_px
    if not state.wrap:
        pos = min(max(pos, 0.0), float(state.count - 1))
    return replace(state, pos=pos,
                   selected=clamp_index(state.count, round(pos), state.wrap))


def advance(state: NavState, dt: float, *, tau: float = TAU) -> NavState:
    """One deterministic frame of eased snapping, ``dt`` seconds long."""
    if dt < 0.0:
        raise ValueError("dt must be non-negative")
    if state.count <= 1 or dt == 0.0:
        return state
    target = state.target
    gap = state.pos - target
    if gap == 0.0:
        return state
    pos = target + gap * math.exp(-dt / tau)
    if abs(pos - target) <= SNAP_EPSILON:
        pos = target
    return replace(state, pos=pos)


def settle(state: NavState, *, seconds: float = 1.0, dt: float = 1 / 60) -> NavState:
    """Run ``seconds`` of frames at a fixed step; used by previews and tests."""
    if seconds < 0.0:
        raise ValueError("seconds must be non-negative")
    steps = max(1, math.ceil(seconds / dt)) if seconds else 0
    for _ in range(steps):
        state = advance(state, dt)
    return state
