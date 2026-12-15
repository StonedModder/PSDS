"""Tests for the Wii U GamePad wire transport, against a scripted fake pad.

The fake pad speaks the real protocol on loopback: it announces itself on port
50001, answers 32-byte hellos, and sends hand-built input reports. Nothing here
needs a real WUP-010, but everything is exercised as UDP traffic.
"""

from __future__ import annotations

import socket
import struct
import threading
import time
import unittest

from pad import transport_wup as wup

HEIGHT = 480
WIDTH = 854


def input_report(*, buttons: int = 0, side: int = 0, sticks=(0x800,) * 4,
                 touches=(), battery: int = 150, power_flags: int = 0,
                 backlight: int = 0, flags: int = 0) -> bytes:
    """Build one 136-byte 'I' packet the way the pad sends it."""
    report = bytearray(wup.REPORT_BYTES)
    report[2] = (buttons >> 8) & 0xFF
    report[3] = buttons & 0xFF
    report[4] = power_flags
    report[5] = battery
    for i, value in enumerate(sticks):
        struct.pack_into("<H", report, 6 + 2 * i, value)
    report[0x50] = side
    for i, (x, y) in enumerate(touches[:10]):
        struct.pack_into("<HH", report, 36 + 4 * i, x, y)
    return bytes([ord("I"), flags, 0, 0, backlight, 0, 0, 0]) + bytes(report)


class FakePad:
    """A GamePad standing in: beacon, hello answers, scripted reports."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.hellos: list[bytes] = []
        self.video: list[bytes] = []
        self.queue: list[bytes] = []
        self.peer: tuple[str, int] | None = None
        self.running = True
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def announce(self, port: int = wup.BEACON_PORT) -> None:
        beacon = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        beacon.sendto(b"B\x03", ("127.0.0.1", port))
        beacon.close()

    def send(self, packet: bytes) -> None:
        if self.peer is not None:
            self.sock.sendto(packet, self.peer)
        else:
            self.queue.append(packet)

    def _serve(self) -> None:
        self.sock.settimeout(0.05)
        while self.running:
            try:
                packet, from_address = self.sock.recvfrom(1500)
            except (socket.timeout, TimeoutError):
                packet = None
                from_address = None
            if packet is not None and from_address is not None:
                self.peer = from_address
                if packet[0:1] in (b"H", b"V"):
                    self.hellos.append(packet) if packet[0:1] == b"H" else self.video.append(packet)
                    if packet[0:1] == b"H" and self.queue:
                        while self.queue:
                            self.sock.sendto(self.queue.pop(0), from_address)
            elif self.queue:
                pass

    def stop(self) -> None:
        self.running = False
        self.thread.join(timeout=1)
        self.sock.close()


class DecodeTests(unittest.TestCase):
    def test_button_names_match_upstreams_padtest(self):
        got = wup.decode_input(input_report(buttons=wup.BTN_A | wup.BTN_UP | wup.BTN_ZR), WIDTH, HEIGHT)
        self.assertEqual(wup.button_names(got.buttons), ["A", "Up", "ZR"])
        side = wup.decode_input(input_report(side=0x80), WIDTH, HEIGHT)
        self.assertEqual(wup.button_names(side.buttons), ["L3"])

    def test_buttons_survive_and_sync_bit_is_dropped(self):
        report = input_report(buttons=0b1010_0101_0101_1111)
        got = wup.decode_input(report, WIDTH, HEIGHT)
        self.assertEqual(got.buttons, 0b1010_0101_0101_1111 & ~1)

    def test_side_bits_stay_out_of_the_button_word(self):
        got = wup.decode_input(input_report(side=0xE0), WIDTH, HEIGHT)
        self.assertEqual(got.buttons & 0xFF, 0)          # not in the low word
        self.assertTrue(got.buttons & (1 << 24))          # L3
        self.assertTrue(got.buttons & (1 << 25))          # R3
        self.assertTrue(got.buttons & (1 << 26))          # TV

    def test_sticks_are_centred_on_0x800(self):
        got = wup.decode_input(input_report(sticks=(0x800, 0x900, 0x700, 0x800)), WIDTH, HEIGHT)
        self.assertEqual((got.lx, got.ly, got.rx, got.ry), (0, 0x100, -0x100, 0))

    def test_stick_rest_offset_is_learned(self):
        pad = wup.GamePad()
        report = input_report(sticks=(0x840,) * 4)
        pad._learn_sticks(wup.decode_input(report, WIDTH, HEIGHT))
        self.assertEqual(pad.center, (0x40,) * 4)
        got = wup.decode_input(report, WIDTH, HEIGHT, pad.center)
        self.assertEqual((got.lx, got.ly, got.rx, got.ry), (0, 0, 0, 0))

    def test_touch_needs_both_axes_valid(self):
        silent = wup.decode_input(input_report(touches=[(0x8001, 0x1234)]), WIDTH, HEIGHT)
        self.assertFalse(silent.touched)
        self.assertEqual(wup.decode_input(input_report(touches=[]), WIDTH, HEIGHT).touched, False)

    def test_touch_maps_measured_corners(self):
        top_left = wup.decode_input(
            input_report(touches=[(wup.TOUCH_X_MIN | 0x8000, wup.TOUCH_Y_MAX | 0x8000)]),
            WIDTH, HEIGHT)
        self.assertEqual((top_left.tx, top_left.ty), (0, 0))
        bottom_right = wup.decode_input(
            input_report(touches=[(wup.TOUCH_X_MAX | 0x8000, wup.TOUCH_Y_MIN | 0x8000)]),
            WIDTH, HEIGHT)
        self.assertEqual((bottom_right.tx, bottom_right.ty), (WIDTH - 1, HEIGHT - 1))

    def test_touch_is_the_mean_of_valid_samples(self):
        samples = [(wup.TOUCH_X_MIN | 0x8000, wup.TOUCH_Y_MAX | 0x8000),
                   (wup.TOUCH_X_MAX | 0x8000, wup.TOUCH_Y_MIN | 0x8000)]
        got = wup.decode_input(input_report(touches=samples), WIDTH, HEIGHT)
        middle_x = (wup.TOUCH_X_MIN + wup.TOUCH_X_MAX) // 2
        self.assertEqual(got.tx, (middle_x - wup.TOUCH_X_MIN) * WIDTH // (wup.TOUCH_X_MAX - wup.TOUCH_X_MIN))

    def test_battery_uses_the_measured_scale(self):
        cases = [(0, -1), (136, 0), (158, 100), (147, 50)]
        for raw, expected in cases:
            got = wup.decode_input(input_report(battery=raw), WIDTH, HEIGHT)
            self.assertEqual(got.battery, expected, f"battery {raw}")

    def test_charging_readings_come_down_by_twelve(self):
        charging = wup.decode_input(input_report(battery=150, power_flags=0x40), WIDTH, HEIGHT)
        plain = wup.decode_input(input_report(battery=138), WIDTH, HEIGHT)
        self.assertTrue(charging.charging)
        self.assertEqual(charging.battery, plain.battery)   # 150 while charging reads as 138

    def test_keyframe_and_frames_waiting_ride_in_the_flags(self):
        got = wup.decode_input(input_report(flags=0b1011), WIDTH, HEIGHT)
        self.assertTrue(got.keyframe)
        self.assertEqual(got.frames_waiting, 5)


class FakeSocket:
    """Just enough of socket.socket to see what would have gone out."""

    def __init__(self):
        self.sent: list[bytes] = []

    def bind(self, where):
        return None

    def sendto(self, packet, where):
        self.sent.append(packet)

    def close(self):
        return None


class PacketTests(unittest.TestCase):
    def test_rendezvous_reports_what_is_missing(self):
        packet = b"N" + bytes([2]) + b"\0\0" + struct.pack("<IHxx", 7, 3) + struct.pack("<IHxx", 8, 0xFFFF)
        self.assertEqual(wup.decode_resend(packet), [(7, 3), (8, 0xFFFF)])

    def test_rendezvous_rejects_short_packets(self):
        with self.assertRaises(ValueError):
            wup.decode_resend(b"N\x02" + b"\0" * 4)

    def test_hello_is_32_bytes_with_the_name_at_eight(self):
        pad = wup.GamePad(name="PSDS")
        pad.peer = ("127.0.0.1", 9)
        pad.sock = FakeSocket()
        sent = pad.sock.sent
        pad.want_mic = True
        pad.light = 3
        pad.send_hello()
        hello = sent[0]
        self.assertEqual(len(hello), 32)
        self.assertEqual(hello[0:2], b"H\x03")
        self.assertEqual(hello[2], 1)               # microphone asked for
        self.assertEqual(hello[3], 3)               # backlight
        self.assertEqual(hello[8:32], b"PSDS".ljust(24, b"\0"))

    def test_video_packet_carries_its_offsets(self):
        pad = wup.GamePad()
        pad.sock = FakeSocket()
        sent = pad.sock.sent
        pad.peer = ("127.0.0.1", 9)
        pad.send_video_packet(frame=5, offset=1400, total=2800, data=b"\xAA" * 100, keyframe=True)
        packet = sent[0]
        self.assertEqual(packet[0:2], b"V\x01")
        self.assertEqual(struct.unpack_from("<I", packet, 4)[0], 5)
        self.assertEqual(struct.unpack_from("<I", packet, 8)[0], 1400)
        self.assertEqual(struct.unpack_from("<I", packet, 12)[0], 2800)
        self.assertEqual(packet[16:], b"\xAA" * 100)


class SessionTests(unittest.TestCase):
    def setUp(self):
        self.pad = FakePad()

    def tearDown(self):
        self.pad.stop()

    def test_discovery_finds_the_first_announcement(self):
        def announce():
            time.sleep(0.1)
            self.pad.announce()
        threading.Thread(target=announce, daemon=True).start()
        client = wup.GamePad()
        found = client.discover(timeout=2)
        self.assertEqual(found, "127.0.0.1")

    def test_open_shakes_hands_and_reads_input(self):
        self.pad.send(input_report(buttons=0x0100, battery=158))
        client = wup.GamePad()
        client.peer = ("127.0.0.1", self.pad.port)
        client.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        client.sock.bind(("127.0.0.1", 0))
        client.send_hello()
        deadline = time.monotonic() + 2
        got = None
        while time.monotonic() < deadline and got is None:
            got = client.read_input(0.1)
        self.assertIsNotNone(got)
        self.assertEqual(got.buttons, 0x0100)
        self.assertEqual(got.battery, 100)
        client.close()

    def test_the_pads_menu_ask_sets_quit(self):
        client = wup.GamePad()
        client.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        client.sock.bind(("127.0.0.1", 0))
        client.peer = ("127.0.0.1", self.pad.port)
        client.send_hello()                 # the fake pad learns who to answer
        self.pad.send(b"E\x01\x00\x00")
        self.pad.send(input_report())
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline and not client.quit_asked:
            client.read_input(0.1)
        self.assertTrue(client.quit_asked)
        client.close()

    def test_poll_returns_what_the_pad_missed(self):
        client = wup.GamePad()
        client.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        client.sock.bind(("127.0.0.1", 0))
        client.peer = ("127.0.0.1", self.pad.port)
        client.send_hello()
        self.pad.send(b"N\x01\x00\x00" + struct.pack("<IHxx", 2, 7))
        self.pad.send(input_report(buttons=0x0020))
        _, wanted = client.poll()
        self.assertEqual(wanted, [(2, 7)])
        client.close()


if __name__ == "__main__":
    unittest.main()
