"""Input-routing tests: PS5 pad and Wii U GamePad onto the 3DS HID page."""

from __future__ import annotations

import struct
import unittest

from pad import transport_wup as wup
from play import hid
from play.input import (PS5_CIRCLE, PS5_CROSS, PS5_LEFT, PS5_L1, PS5_L2, PS5_OPTIONS,
                        PS5_R1, PS5_R2, PS5_SQUARE, PS5_TO_3DS, PS5_TOUCHPAD,
                        PS5_TRIANGLE, PS5_UP, Ps5Sample, RouteConfig, ScreenLayout,
                        TOUCHPAD_SURFACE, TouchRouter, Rect, InputRouter, SourceState,
                        from_ps5, from_wup, pad_lower_full, pad_top_only,
                        tv_side_by_side, PS5_SAMPLE_SIZE)

# HID page readers.
def current(page: bytes) -> int:
    return struct.unpack_from("<I", page, hid.PAD_CURRENT)[0]


def entry(page: bytes, index: int | None = None) -> tuple[int, int, int, int, int]:
    if index is None:
        index = struct.unpack_from("<I", page, hid.PAD_INDEX)[0]
    base = hid.PAD_ENTRIES + index * hid.PAD_ENTRY_SIZE
    held, pressed, released, cx, cy = struct.unpack_from("<IIIhh", page, base)
    return held, pressed, released, cx, cy


def touch(page: bytes) -> tuple[int, int, int]:
    index = struct.unpack_from("<I", page, hid.TOUCH_INDEX)[0]
    base = hid.TOUCH_ENTRIES + index * hid.TOUCH_ENTRY_SIZE
    x, y, valid = struct.unpack_from("<HHI", page, base)
    return x, y, valid


def wup_packet(*, buttons: int = 0, side: int = 0, sticks=(0x800,) * 4,
               touches=(), flags: int = 0) -> bytes:
    """One 136-byte 'I' packet as the pad sends it (see tests/pad)."""
    report = bytearray(wup.REPORT_BYTES)
    report[2] = (buttons >> 8) & 0xFF
    report[3] = buttons & 0xFF
    report[5] = 150
    for i, value in enumerate(sticks):
        struct.pack_into("<H", report, 6 + 2 * i, value)
    report[0x50] = side
    for i, (x, y) in enumerate(touches[:10]):
        # Bit 15 marks a valid pair on the wire (wup.TOUCH_VALID).
        struct.pack_into("<HH", report, 36 + 4 * i,
                         x | wup.TOUCH_VALID, y | wup.TOUCH_VALID)
    return bytes([ord("I"), flags, 0, 0, 0, 0, 0, 0]) + bytes(report)


def ps5_packet(buttons: int = 0, sticks=(128,) * 4) -> bytes:
    raw = bytearray(PS5_SAMPLE_SIZE)
    struct.pack_into("<I", raw, 0, buttons)
    for i, value in enumerate(sticks):
        raw[4 + i] = value
    struct.pack_into("<i", raw, 76, 1)
    return bytes(raw)


class WupRouting(unittest.TestCase):
    """The GamePad's real input shape (pad/transport_wup.py) to the HID page."""

    def setUp(self):
        self.router = InputRouter()
        self.router.connect("gamepad", pad_lower_full())

    def route(self, **kwargs):
        report = wup.decode_input(wup_packet(**kwargs), 854, 480)
        return self.router.submit(from_wup(report, width=854, height=480))

    def test_every_face_button_dpad_and_shoulder_maps(self):
        pairs = [(wup.BTN_A, hid.KEY_A), (wup.BTN_B, hid.KEY_B),
                 (wup.BTN_X, hid.KEY_X), (wup.BTN_Y, hid.KEY_Y),
                 (wup.BTN_UP, hid.KEY_UP), (wup.BTN_DOWN, hid.KEY_DOWN),
                 (wup.BTN_LEFT, hid.KEY_LEFT), (wup.BTN_RIGHT, hid.KEY_RIGHT),
                 (wup.BTN_L, hid.KEY_L), (wup.BTN_R, hid.KEY_R),
                 (wup.BTN_ZL, hid.KEY_ZL), (wup.BTN_ZR, hid.KEY_ZR),
                 (wup.BTN_PLUS, hid.KEY_START), (wup.BTN_MINUS, hid.KEY_SELECT)]
        for bit, key in pairs:
            with self.subTest(bit=bit, key=key):
                self.router = InputRouter(config=RouteConfig(extended=True))
                self.router.connect("gamepad", pad_lower_full())
                state = self.route(buttons=bit)
                self.assertEqual(current(state.hid), key)
                held, pressed, _, _, _ = entry(state.hid)
                self.assertEqual(held & key, key)
                self.assertEqual(pressed, key)  # exactly one press edge

    def test_extended_off_hides_zl_zr_and_reports_them(self):
        state = self.route(buttons=wup.BTN_ZL | wup.BTN_ZR)
        self.assertEqual(current(state.hid), 0)
        self.assertEqual(state.unmapped, ("ZL", "ZR"))

    def test_tv_l3_r3_are_host_actions_not_guest_buttons(self):
        # L3, R3 and TV ride the report's side byte, not the button word.
        state = self.route(side=0x80 | 0x40 | 0x20)
        self.assertEqual(current(state.hid), 0)
        self.assertEqual(state.unmapped, ("L3", "R3", "TV"))

    def test_circle_pad_deflection_and_direction_flags(self):
        full = 0x800 + 0x7FF
        state = self.route(sticks=(full, 0x800, 0x800, 0x800))
        held, pressed, _, cx, cy = entry(state.hid)
        self.assertEqual((cx, cy), (hid.CPAD_RANGE, 0))
        self.assertEqual(held & hid.CPAD_RIGHT, hid.CPAD_RIGHT)   # in the entry
        self.assertEqual(current(state.hid) & hid.CPAD_RIGHT, 0)  # not in 0x1C
        self.assertEqual(current(state.hid) & hid.KEY_A, 0)

    def test_dead_zone_keeps_a_resting_stick_centered(self):
        state = self.route(sticks=(0x800 + wup.STICK_CALM - 1, 0x800, 0x800, 0x800))
        _, _, _, cx, cy = entry(state.hid)
        self.assertEqual((cx, cy), (0, 0))

    def test_touch_corners_land_on_the_lower_screen_corners(self):
        # The pad's raw y grows downward from the far edge, so the raw pair
        # for pixel (0, 0) is (TOUCH_X_MIN, TOUCH_Y_MAX) - see wup.decode_input.
        corners = [((wup.TOUCH_X_MIN, wup.TOUCH_Y_MAX), (0, 0)),
                   ((wup.TOUCH_X_MIN, wup.TOUCH_Y_MIN), (0, hid.BOTTOM_SCREEN[1] - 1)),
                   ((wup.TOUCH_X_MAX, wup.TOUCH_Y_MAX), (hid.BOTTOM_SCREEN[0] - 1, 0)),
                   ((wup.TOUCH_X_MAX, wup.TOUCH_Y_MIN), (hid.BOTTOM_SCREEN[0] - 1, hid.BOTTOM_SCREEN[1] - 1))]
        for raw, expected in corners:
            with self.subTest(raw=raw):
                self.router = InputRouter()
                self.router.connect("gamepad", pad_lower_full())
                state = self.route(touches=[raw])
                self.assertEqual(touch(state.hid)[:2], expected)

    def test_pen_up_clears_the_touch_entry(self):
        self.route(touches=[(2000, 2000)])
        state = self.route()
        self.assertEqual(touch(state.hid), (0, 0, 0))  # all-zero entry, per 3dbrew

    def test_page_ring_carries_press_and_release_edges(self):
        first = self.route(buttons=wup.BTN_A)
        _, pressed, released, _, _ = entry(first.hid)
        self.assertEqual((pressed, released), (hid.KEY_A, 0))
        second = self.route()
        _, pressed, released, _, _ = entry(second.hid)
        self.assertEqual((pressed, released), (0, hid.KEY_A))

    def test_hinge_state_rides_beside_the_page(self):
        state = self.route()
        self.assertFalse(state.shell_closed)
        state = self.router.submit(SourceState(name="gamepad", hinge_closed=True))
        self.assertTrue(state.shell_closed)


class TouchRouting(unittest.TestCase):
    """P03: the lower image is the only touch target."""

    def test_corners_and_edges_of_the_lower_image(self):
        router = TouchRouter(ScreenLayout("test", lower=Rect(100, 50, 640, 480)))
        self.assertEqual(router.pen_down(100, 50), (0, 0))
        self.assertEqual(router.pen_down(739, 529), (319, 239))
        self.assertEqual(router.pen_down(420, 290), (160, 120))

    def test_pen_down_outside_the_lower_image_is_dropped(self):
        router = TouchRouter(ScreenLayout("test", lower=Rect(100, 50, 640, 480)))
        self.assertIsNone(router.pen_down(99, 50))       # black bar left
        self.assertIsNone(router.pen_down(740, 529))     # bar right/bottom
        self.assertIsNone(router.pen_down(420, 49))      # bar top
        self.assertFalse(router.engaged)

    def test_drag_outside_clamps_to_the_edge(self):
        router = TouchRouter(ScreenLayout("test", lower=Rect(100, 50, 640, 480)))
        router.pen_down(420, 290)
        self.assertEqual(router.drag(900, 900), (319, 239))
        self.assertEqual(router.drag(0, 0), (0, 0))
        self.assertEqual(router.drag(420, 290), (160, 120))  # back inside: unmoved

    def test_pen_up_ends_the_touch(self):
        router = TouchRouter(ScreenLayout("test", lower=Rect(100, 50, 640, 480)))
        router.pen_down(420, 290)
        router.pen_up()
        self.assertIsNone(router.drag(420, 290))
        self.assertIsNone(router.pen_down(0, 0))  # a bar tap is not a down

    def test_top_only_layout_has_no_touch_target(self):
        router = TouchRouter(pad_top_only())
        self.assertIsNone(router.pen_down(424, 240))
        self.assertIsNone(router.drag(424, 240))

    def test_touch_routes_only_over_the_lower_image_on_the_tv(self):
        layout = tv_side_by_side()
        router = TouchRouter(layout)
        self.assertIsNone(router.pen_down(layout.top.x + 1, layout.top.y + 1))
        point = router.pen_down(layout.lower.x + layout.lower.w // 2,
                                layout.lower.y + layout.lower.h // 2)
        self.assertIsNotNone(point)
        self.assertTrue(0 <= point[0] < hid.BOTTOM_SCREEN[0])
        self.assertTrue(0 <= point[1] < hid.BOTTOM_SCREEN[1])


class Ps5Routing(unittest.TestCase):
    """The PS5 pad sample (ps5-baseline/src/main.cpp PadSample) to the HID page."""

    def setUp(self):
        self.router = InputRouter()
        self.router.connect("ps5", pad_lower_full(*TOUCHPAD_SURFACE))

    def route(self, buttons: int = 0, sticks=(128,) * 4, **kwargs):
        sample = Ps5Sample.from_bytes(ps5_packet(buttons, sticks), **kwargs)
        return self.router.submit(from_ps5(sample))

    def test_face_buttons_map_by_position(self):
        cases = [(PS5_CIRCLE, hid.KEY_A), (PS5_CROSS, hid.KEY_B),
                 (PS5_TRIANGLE, hid.KEY_X), (PS5_SQUARE, hid.KEY_Y),
                 (PS5_UP, hid.KEY_UP), (PS5_LEFT, hid.KEY_LEFT),
                 (PS5_OPTIONS, hid.KEY_START), (PS5_L1, hid.KEY_L), (PS5_R1, hid.KEY_R)]
        for bit, key in cases:
            with self.subTest(bit=bit, key=key):
                self.router = InputRouter()
                self.router.connect("ps5", pad_lower_full())
                self.assertEqual(current(self.route(buttons=bit).hid), key)

    def test_remap_makes_it_name_preserving(self):
        router = InputRouter(config=RouteConfig(remap={"cross": "A", "circle": "B"}))
        router.connect("ps5", pad_lower_full())
        sample = Ps5Sample.from_bytes(ps5_packet(PS5_CROSS))
        self.assertEqual(current(router.submit(from_ps5(sample)).hid), hid.KEY_A)

    def test_triggers_need_the_extended_switch(self):
        state = self.route(buttons=PS5_L2 | PS5_R2)
        self.assertEqual(current(state.hid), 0)
        self.assertEqual(state.unmapped, ("l2", "r2"))
        router = InputRouter(config=RouteConfig(extended=True))
        router.connect("ps5", pad_lower_full())
        state = router.submit(from_ps5(Ps5Sample.from_bytes(ps5_packet(PS5_L2 | PS5_R2))))
        self.assertEqual(current(state.hid), hid.KEY_ZL | hid.KEY_ZR)

    def test_c_stick_only_with_extended_controls(self):
        sample = Ps5Sample.from_bytes(ps5_packet(sticks=(128, 128, 255, 128)))
        state = self.router.submit(from_ps5(sample))
        self.assertEqual(state.c_stick, (0.0, 0.0))
        self.router.config.extended = True
        state = self.router.submit(from_ps5(sample))
        self.assertAlmostEqual(state.c_stick[0], 127 / 128)
        self.assertEqual(state.c_stick[1], 0.0)

    def test_touchpad_point_touches_the_lower_screen(self):
        sample = Ps5Sample.from_bytes(ps5_packet(), touch=(960, 480))
        state = self.router.submit(from_ps5(sample))
        self.assertEqual(touch(state.hid)[:2], (160, 120))

    def test_touchpad_click_and_ps_are_host_actions(self):
        state = self.route(buttons=PS5_TOUCHPAD)
        self.assertEqual(current(state.hid), 0)
        self.assertEqual(state.unmapped, ("touchpad",))

    def test_sample_layout_is_the_120_byte_wire_shape(self):
        raw = ps5_packet(PS5_CROSS | PS5_OPTIONS)
        sample = Ps5Sample.from_bytes(raw)
        self.assertEqual(sample.buttons, PS5_CROSS | PS5_OPTIONS)
        self.assertTrue(sample.connected)
        self.assertEqual(sample.sticks_and_triggers, b"\x80\x80\x80\x80\x00\x00")
        with self.assertRaises(ValueError):
            Ps5Sample.from_bytes(raw[:-1])


class Ownership(unittest.TestCase):
    """P04/P06/P07: simultaneous input, no duplicate presses, clean switches."""

    def test_single_owner_ignores_the_other_pad(self):
        router = InputRouter()
        router.connect("ps5", pad_lower_full())
        router.connect("gamepad", pad_lower_full())
        router.switch_to("ps5")
        state = router.submit(SourceState(name="gamepad", buttons=frozenset({"A"})))
        self.assertEqual(current(state.hid), 0)
        state = router.submit(SourceState(name="ps5", buttons=frozenset({"cross"})))
        self.assertEqual(current(state.hid), hid.KEY_B)

    def test_two_sources_with_no_owner_drive_nothing(self):
        router = InputRouter()
        router.connect("ps5", pad_lower_full())
        router.connect("gamepad", pad_lower_full())
        router.submit(SourceState(name="ps5", buttons=frozenset({"cross"})))
        state = router.submit(SourceState(name="gamepad", buttons=frozenset({"A"})))
        self.assertEqual(current(state.hid), 0)

    def test_switching_sources_clears_stale_state(self):
        router = InputRouter()
        router.connect("ps5", pad_lower_full())
        router.connect("gamepad", pad_lower_full())
        router.switch_to("ps5")
        router.submit(SourceState(name="ps5", buttons=frozenset({"cross", "circle"}),
                                  left=(1.0, 0.0), touch=(400, 200)))
        router.switch_to("gamepad")
        state = router.submit(SourceState(name="gamepad"))
        self.assertEqual(current(state.hid), 0)          # no held buttons
        self.assertEqual(entry(state.hid)[3:], (0, 0))    # stick centred
        self.assertEqual(touch(state.hid), (0, 0, 0))    # no stale touch

    def test_combine_ors_buttons_and_takes_the_strongest_stick(self):
        router = InputRouter(mode="combine")
        router.connect("ps5", pad_lower_full())
        router.connect("gamepad", pad_lower_full())
        router.submit(SourceState(name="ps5", buttons=frozenset({"cross"}), left=(0.2, 0.0)))
        state = router.submit(SourceState(name="gamepad", buttons=frozenset({"A"}), left=(1.0, 0.0)))
        self.assertEqual(current(state.hid), hid.KEY_A | hid.KEY_B)
        _, _, _, cx, _ = entry(state.hid)
        self.assertEqual(cx, hid.CPAD_RANGE)  # the gamepad's stronger stick won

    def test_a_button_held_on_two_pads_produces_one_press_edge(self):
        router = InputRouter(mode="combine")
        router.connect("ps5", pad_lower_full())
        router.connect("gamepad", pad_lower_full())
        router.submit(SourceState(name="ps5", buttons=frozenset({"circle"})))  # 3DS A
        state = router.submit(SourceState(name="gamepad", buttons=frozenset({"A"})))
        held, pressed, released, _, _ = entry(state.hid)
        self.assertEqual(held, hid.KEY_A)
        self.assertEqual((pressed, released), (0, 0))  # still one hold, not two presses

    def test_disconnect_clears_a_dead_pad(self):
        router = InputRouter()
        router.connect("gamepad", pad_lower_full())
        router.submit(SourceState(name="gamepad", buttons=frozenset({"A"}), touch=(400, 200)))
        router.disconnect("gamepad")
        state = router.submit(SourceState(name="gamepad"))
        self.assertEqual(current(state.hid), 0)
        self.assertEqual(touch(state.hid), (0, 0, 0))

    def test_remapping_table_targets_3ds_keys(self):
        self.assertIn("START", set(PS5_TO_3DS.values()))
        self.assertIn("SELECT", set(PS5_TO_3DS.values()))


if __name__ == "__main__":
    unittest.main()
