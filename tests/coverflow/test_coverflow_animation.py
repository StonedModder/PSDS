"""Navigation and snapping: deterministic in (t, dt), no wall clock, no state leak."""

import pytest

from coverflow.animation import (
    DRAG_SLOTS_PER_PX,
    KEYS,
    SNAP_EPSILON,
    TAU,
    NavState,
    advance,
    drag,
    is_settled,
    press,
    select,
    settle,
    step,
    unwrap_target,
)


def test_constants_are_the_documented_ones():
    assert TAU == 0.08
    assert SNAP_EPSILON == 1e-3


def test_initial_state_selects_the_first_item():
    state = NavState(count=9)
    assert (state.count, state.selected, state.pos) == (9, 0, 0.0)
    assert state.target == 0.0
    assert is_settled(state)


def test_empty_and_single_item_state_is_inert():
    empty = NavState(count=0)
    assert (empty.selected, empty.pos, empty.target) == (0, 0.0, 0.0)
    for result in (press(empty, "right"), press(empty, "left"), select(empty, 3),
                   advance(empty, 0.5), settle(empty)):
        assert result == empty
    single = NavState(count=1)
    for result in (press(single, "right"), press(single, "left"), select(single, 9),
                   advance(single, 0.5)):
        assert result.selected == 0 and result.pos == 0.0


def test_invalid_state_is_rejected():
    with pytest.raises(ValueError):
        NavState(count=-1)
    with pytest.raises(ValueError):
        NavState(count=3, selected=3)
    with pytest.raises(ValueError):
        NavState(count=3, selected=-1)


def test_step_and_select_move_the_selection():
    state = step(NavState(count=9), 1)
    assert state.selected == 1
    assert state.target == 1.0
    assert select(NavState(count=9), 5).selected == 5
    assert press(NavState(count=9), "right").selected == 1
    # Wrapping is the default, so "left" at the first item lands on the last.
    assert press(NavState(count=9), "left").selected == 8
    assert press(NavState(count=9, wrap=False), "left").selected == 0


def test_clamping_without_wrap():
    state = NavState(count=5, wrap=False)
    assert press(state, "left").selected == 0
    assert press(NavState(count=5, selected=4, pos=4.0, wrap=False), "right").selected == 4


def test_wrap_around_at_both_ends():
    last = NavState(count=5, selected=4, pos=4.0)
    nxt = press(last, "right")
    assert nxt.selected == 0
    # The animation continues forward past 4 rather than jumping backwards.
    assert nxt.target == pytest.approx(5.0)
    first = NavState(count=5)
    prev = press(first, "left")
    assert prev.selected == 4
    assert prev.target == pytest.approx(-1.0)


def test_unwrap_target_chooses_the_nearest_equivalent():
    assert unwrap_target(count=5, pos=4.0, index=0) == pytest.approx(5.0)
    assert unwrap_target(count=5, pos=0.0, index=4) == pytest.approx(-1.0)
    assert unwrap_target(count=5, pos=1.0, index=2) == pytest.approx(2.0)
    assert unwrap_target(count=9, pos=3.0, index=7, wrap=False) == pytest.approx(7.0)
    assert unwrap_target(count=1, pos=0.0, index=0) == pytest.approx(0.0)


def test_snapping_converges_and_then_stops_exactly():
    state = press(NavState(count=9), "right")
    for _ in range(240):
        state = advance(state, 1 / 60)
    assert state.pos == 1.0
    assert state.pos == pytest.approx(state.target)
    assert is_settled(state)
    # Already settled: further frames change nothing at all.
    assert advance(state, 1 / 60) == state
    assert advance(state, 10.0) == state


def test_snapping_never_overshoots_and_is_monotonic():
    state = select(NavState(count=9), 4)
    previous = state.pos
    for _ in range(60):
        state = advance(state, 1 / 60)
        assert state.pos >= previous - 1e-12
        assert state.pos <= 4.0
        previous = state.pos
    assert state.pos == 4.0


def test_snapping_is_dt_invariant_when_subdivided():
    one = advance(select(NavState(count=9), 3), 0.12)
    many = select(NavState(count=9), 3)
    for _ in range(6):
        many = advance(many, 0.02)
    assert many.pos == pytest.approx(one.pos, abs=1e-9)


def test_advance_zero_and_large_steps():
    state = select(NavState(count=9), 2)
    assert advance(state, 0.0) == state
    snapped = advance(state, 5.0)
    assert snapped.pos == 2.0
    with pytest.raises(ValueError):
        advance(state, -0.01)


def test_eased_motion_is_smooth_not_linear():
    state = select(NavState(count=9), 1)
    first = advance(state, 1 / 60)
    half = settle(NavState(count=9, selected=1, pos=0.0), seconds=TAU)
    # After one frame we are a modest way in; after one time constant clearly
    # more than half but never all the way.
    assert 0.05 < first.pos < 0.35
    assert 0.55 < half.pos < 0.75
    assert half.pos < 1.0


def test_navigation_preserves_continuous_position():
    state = NavState(count=9, selected=2, pos=2.3)
    moved = press(state, "right")
    assert moved.pos == 2.3
    assert moved.target == 3.0


def test_settle_reaches_the_target_for_every_selection():
    for index in range(9):
        state = settle(select(NavState(count=9), index), seconds=1.0)
        # Wrapping takes the short way round, so the continuous position may be
        # the negative or over-count equivalent of the canonical selection.
        assert state.selected == index
        assert state.pos % 9 == pytest.approx(index % 9)
        assert is_settled(state)


def test_snapping_stops_within_the_epsilon_band():
    state = NavState(count=9, selected=2, pos=2.0 - SNAP_EPSILON / 2)
    assert advance(state, 1e-9).pos == 2.0


def test_key_map_covers_keyboard_and_pad():
    assert KEYS["cross"] == "confirm" and KEYS["circle"] == "back"
    assert KEYS["Left"] == KEYS["a"] == KEYS["dpad_left"] == "prev"
    assert KEYS["Right"] == KEYS["d"] == KEYS["dpad_right"] == "next"
    assert KEYS["l1"] == KEYS["PageUp"] == "prev"
    assert KEYS["r1"] == KEYS["PageDown"] == "next"
    assert KEYS["Home"] == KEYS["dpad_up"] == "first"
    assert KEYS["End"] == KEYS["dpad_down"] == "last"


def test_confirm_and_back_are_reported_but_owned_by_the_caller():
    state = NavState(count=9, selected=3, pos=3.0)
    for key in ("cross", "Cross", "enter", "Space", "circle", "escape"):
        assert press(state, key) == state


def test_drag_gain_matches_the_spec_slot_count():
    # SPEC 5: ~4 slots across the 512 px element width.
    assert DRAG_SLOTS_PER_PX == pytest.approx(4 / 512)
    assert DRAG_SLOTS_PER_PX * 512 == pytest.approx(4.0)


def test_drag_moves_the_arc_then_snaps_on_release():
    state = NavState(count=9)
    moved = drag(state, 128.0)          # one slot to the right
    assert moved.pos == pytest.approx(1.0)
    assert moved.selected == 1
    assert advance(moved, 1 / 60) == moved  # already on a slot: nothing to do
    partial = drag(state, 64.0)         # half a slot: selection rounds back
    assert partial.pos == pytest.approx(0.5)
    assert partial.selected == 0
    assert not is_settled(partial)
    assert settle(partial, seconds=1.0).pos == 0.0


def test_drag_wraps_and_clamps_at_the_ends():
    first = NavState(count=5)
    back = drag(first, -128.0)
    assert back.pos == pytest.approx(-1.0)
    assert back.selected == 4
    assert is_settled(back)
    clamped = drag(NavState(count=5, wrap=False), -512.0)
    assert clamped.pos == 0.0 and clamped.selected == 0
    far = drag(NavState(count=5, wrap=False), 4096.0)
    assert far.pos == 4.0 and far.selected == 4


def test_drag_is_inert_for_empty_and_single_item_carousels():
    assert drag(NavState(count=0), 50.0) == NavState(count=0)
    assert drag(NavState(count=1), 50.0) == NavState(count=1)


def test_press_handles_first_last_and_unknown_keys():
    state = NavState(count=9, selected=5, pos=5.0)
    assert press(state, "Home").selected == 0
    assert press(state, "End").selected == 8
    with pytest.raises(KeyError):
        press(state, "nope")


def test_press_accepts_raw_key_names_and_actions():
    state = NavState(count=9, selected=1, pos=1.0)
    assert press(state, "Right").selected == 2
    assert press(state, "next").selected == 2
    assert press(state, "  D  ").selected == 2


def test_repeated_navigation_accumulates_deterministically():
    state = NavState(count=9)
    for _ in range(3):
        state = press(state, "right")
    assert state.selected == 3
    assert state.target == 3.0
    assert state == press(press(press(NavState(count=9), "right"), "right"), "right")
