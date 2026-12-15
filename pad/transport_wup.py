"""Wii U GamePad stream transport, speaking to wup-homebrew's Stream screen.

This is the wire protocol of `libwupstream` (wup-homebrew, pinned
5252e7d0ba365ae93d19746c66f27902ba5fbd1c), written from that source rather than
copied from it, so PSDS can drive a real WUP-010 as its second screen.

What travels on the wire
------------------------
Pad to host, UDP from the pad's port 50000:

* ``B``\\ 3        the pad announcing itself, to port 50001. One 2-byte packet.
* ``I``           one input report, 136 bytes, many times a second.
* ``N``           which video packets it is missing (frame, packet index pairs).
* ``E``\\ 1        the pad's menu asking the game to quit.
* ``M``, ``C``, ``T``, ``Y``  microphone, camera, NFC and infrared.

Host to pad, UDP to the pad's port 50000:

* ``H``           32-byte hello, every quarter second: what the host wants
  (microphone, camera, NFC, sensor bar, a quit offer) plus its name.
* ``V``           one video packet: 16-byte header then up to 1400 bytes.

The video stream is x264 with the GamePad's "drh mode" (no slice headers, no
planar prediction), 854x480 at 60 fps. That lives in the encoder, not here.
"""

from __future__ import annotations

import socket
import struct
import time
from dataclasses import dataclass, field

PAD_PORT = 50000        # the pad listens here
BEACON_PORT = 50001     # the pad announces itself here
HELLO = b"H"            # host -> pad, 32 bytes
BEACON = b"B"           # pad -> host, 2 bytes
INPUT = b"I"            # pad -> host, 136 bytes
RESEND = b"N"           # pad -> host, what it missed
QUIT = b"E"             # pad -> host, the menu asked

VIDEO_PAYLOAD = 1400    # bytes of slice data in one 'V' packet

# Touch calibration, measured on the pad (libwupstream wupstream.c:286). The
# raw samples are 12-bit with bit 15 marking a valid pair; x grows to the right,
# raw y grows downward from the far edge, so the mapping inverts it.
TOUCH_X_MIN = 107
TOUCH_X_MAX = 3980
TOUCH_Y_MIN = 155
TOUCH_Y_MAX = 3895

TOUCH_VALID = 0x8000
TOUCH_MASK = 0x0FFF

STICK_CENTER = 0x800
STICK_CALM = 300       # within this of centre counts as "at rest"

REPORT_BYTES = 128

# Button bits, named as upstream's padtest.c names them (WUPSTREAM_A ...), so a
# game can say `buttons & BTN_A` rather than counting shifts. The pad's SYNC
# bit is excluded from the word entirely.
BTN_SYNC = 1 << 0        # the pad's own, never ours
BTN_A = 1 << 1
BTN_B = 1 << 2
BTN_X = 1 << 3
BTN_Y = 1 << 4
BTN_UP = 1 << 5
BTN_DOWN = 1 << 6
BTN_LEFT = 1 << 7
BTN_RIGHT = 1 << 8
BTN_L = 1 << 9
BTN_R = 1 << 10
BTN_ZL = 1 << 11
BTN_ZR = 1 << 12
BTN_PLUS = 1 << 13
BTN_MINUS = 1 << 14
BTN_L3 = 1 << 24          # these three ride in the report's side byte
BTN_R3 = 1 << 25
BTN_TV = 1 << 26

BUTTON_NAMES = ((BTN_A, "A"), (BTN_B, "B"), (BTN_X, "X"), (BTN_Y, "Y"),
                (BTN_UP, "Up"), (BTN_DOWN, "Down"), (BTN_LEFT, "Left"), (BTN_RIGHT, "Right"),
                (BTN_L, "L"), (BTN_R, "R"), (BTN_ZL, "ZL"), (BTN_ZR, "ZR"),
                (BTN_PLUS, "+"), (BTN_MINUS, "-"), (BTN_L3, "L3"), (BTN_R3, "R3"), (BTN_TV, "TV"))


def button_names(buttons: int) -> list:
    """Which buttons a word holds, in upstream's own names."""
    return [name for bit, name in BUTTON_NAMES if buttons & bit]


@dataclass
class Input:
    """One decoded input report."""

    buttons: int = 0
    lx: int = 0
    ly: int = 0
    rx: int = 0
    ry: int = 0
    touched: bool = False
    tx: int = 0
    ty: int = 0
    volume: int = 0
    battery: int = -1
    charging: bool = False
    plugged: bool = False
    backlight: int = 0
    keyframe: bool = False
    frames_waiting: int = 0
    report: bytes = field(default_factory=lambda: bytes(REPORT_BYTES))

    @property
    def quit_asked(self) -> bool:
        """Set by the pad's own menu; kept on the session, not here."""
        return False


def decode_input(packet: bytes, width: int, height: int,
                 center: tuple[int, int, int, int] = (0, 0, 0, 0)) -> Input:
    """Turn a 136-byte ``I`` packet into an Input, or raise ValueError."""
    if len(packet) != 136 or packet[0:1] != INPUT:
        raise ValueError("not an input report")

    flags = packet[1]
    report = packet[8:136]
    out = Input(report=report, backlight=packet[4],
                keyframe=bool(flags & 1), frames_waiting=(flags >> 1) & 7)

    out.buttons = ((report[2] << 8) | report[3]) & ~1
    out.buttons |= _sticks_and_side(report, out)

    for i, name in enumerate(("lx", "ly", "rx", "ry")):
        raw = report[6 + 2 * i] | (report[7 + 2 * i] << 8)
        value = raw - STICK_CENTER - center[i]
        setattr(out, name, value)

    out.volume = report[14]
    raw_batt = report[5] - (12 if report[4] & 0x40 else 0)
    out.battery = -1 if report[5] == 0 else (
        0 if raw_batt <= 136 else 100 if raw_batt >= 158 else (raw_batt - 136) * 100 // 22)
    out.charging = bool(report[4] & 0x40)
    out.plugged = bool(report[4] & 0x01)

    x_total = y_total = count = 0
    for i in range(10):
        x = report[36 + 4 * i] | (report[37 + 4 * i] << 8)
        y = report[38 + 4 * i] | (report[39 + 4 * i] << 8)
        if x & y & TOUCH_VALID:
            x_total += x & TOUCH_MASK
            y_total += y & TOUCH_MASK
            count += 1
    if count:
        out.touched = True
        out.tx = clamp((x_total // count - TOUCH_X_MIN) * width // (TOUCH_X_MAX - TOUCH_X_MIN), 0, width - 1)
        out.ty = clamp((TOUCH_Y_MAX - y_total // count) * height // (TOUCH_Y_MAX - TOUCH_Y_MIN), 0, height - 1)
    return out


def _sticks_and_side(report: bytes, out: Input) -> int:
    """L3, R3 and TV ride in the report's side byte, not the button word."""
    side = report[0x50]
    extra = 0
    if side & 0x80:
        extra |= 1 << 24     # L3
    if side & 0x40:
        extra |= 1 << 25     # R3
    if side & 0x20:
        extra |= 1 << 26     # TV
    return extra


def clamp(value: int, low: int, high: int) -> int:
    return low if value < low else high if value > high else value


def decode_resend(packet: bytes) -> list[tuple[int, int]]:
    """``N`` packets: pairs of (frame, packet index); 0xffff means every packet."""
    if not packet or packet[0:1] != RESEND:
        raise ValueError("not a resend request")
    count = packet[1]
    if len(packet) < 4 + 8 * count:
        raise ValueError("short resend request")
    wanted = []
    for i in range(count):
        frame = struct.unpack_from("<I", packet, 4 + 8 * i)[0]
        index = packet[8 + 8 * i] | (packet[9 + 8 * i] << 8)
        wanted.append((frame, index))
    return wanted


class GamePad:
    """A host-side session with one GamePad running wup-homebrew's Stream.

    Discovery follows upstream: the pad announces itself with ``B``\\ 3 on
    broadcast port 50001; the first one heard is the one used. Passing ``ip``
    skips discovery.
    """

    def __init__(self, name: str = "PSDS", *, width: int = 854, height: int = 480):
        self.name = name.encode("ascii")[:24].ljust(24, b"\0")
        self.width, self.height = width, height
        self.sock: socket.socket | None = None
        self.peer: tuple[str, int] | None = None
        self.center: tuple[int, int, int, int] = (0, 0, 0, 0)
        self.quit_asked = False
        self.want_mic = False
        self.want_camera = False
        self.want_nfc = False
        self.want_sensorbar = False
        self.offer_quit = False
        self.light = 0            # backlight 1..6, bit 7 keeps the pad's own
        self.home_light = 0

    # -- discovery and session ------------------------------------------------

    def discover(self, timeout: float = 3.0, port: int = BEACON_PORT) -> str:
        """Return the address of the first GamePad announcing itself."""
        listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            listener.bind(("", port))
            listener.settimeout(timeout)
            packet, from_address = listener.recvfrom(16)
        except socket.timeout as exc:
            raise ConnectionError("no GamePad announced itself") from exc
        finally:
            listener.close()
        if packet[0:1] != BEACON:
            raise ConnectionError("unexpected announcement")
        return from_address[0]

    def open(self, ip: str | None = None, timeout: float = 5.0) -> bool:
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("", 0))
        self.sock.settimeout(0.2)
        address = ip if ip is not None else self.discover(timeout)
        self.peer = (address, PAD_PORT)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.send_hello()
            try:
                report = self.read_input()
            except ConnectionError:
                continue
            if report is not None:
                self._learn_sticks(report)
                return True
        raise ConnectionError("the GamePad did not answer")

    def close(self) -> None:
        if self.sock is not None:
            self.sock.close()
            self.sock = None

    def _learn_sticks(self, report: Input) -> None:
        """Each pad rests a little off centre; learn where it sits."""
        raw = report.report
        center = []
        for i in range(4):
            value = (raw[6 + 2 * i] | raw[7 + 2 * i] << 8) - STICK_CENTER
            center.append(value if -STICK_CALM < value < STICK_CALM else 0)
        self.center = tuple(center)  # type: ignore[assignment]

    # -- the wire -------------------------------------------------------------

    def send_hello(self) -> None:
        flags = (int(self.want_mic) | int(self.want_camera) << 1 | int(self.want_nfc) << 2
                 | int(self.want_sensorbar) << 3 | int(self.offer_quit) << 4)
        packet = bytearray(32)
        packet[0:2] = HELLO + b"\x03"
        packet[2] = flags
        packet[3] = self.light
        packet[4] = self.home_light
        packet[8:32] = self.name
        self._send(bytes(packet))

    def send_video_packet(self, frame: int, offset: int, total: int, data: bytes,
                          keyframe: bool = False) -> None:
        header = bytearray(16)
        header[0:2] = b"V" + bytes([int(keyframe)])
        struct.pack_into("<I", header, 4, frame)
        struct.pack_into("<I", header, 8, offset)
        struct.pack_into("<I", header, 12, total)
        self._send(bytes(header) + data)

    def _send(self, packet: bytes) -> None:
        if self.sock is None or self.peer is None:
            raise ConnectionError("no session")
        self.sock.sendto(packet, self.peer)

    # -- what the pad says ----------------------------------------------------

    def read_input(self, timeout: float | None = 0.2) -> Input | None:
        """The newest input report, or None if none arrived in time."""
        packet = self._receive(timeout)
        while packet is not None:
            if packet[0:1] == INPUT:
                return decode_input(packet, self.width, self.height, self.center)
            self._note_side_channel(packet)
            packet = self._receive(0.0)
        return None

    def _note_side_channel(self, packet: bytes) -> None:
        if packet[0:1] == QUIT and len(packet) >= 4 and packet[1] == 1:
            self.quit_asked = True

    def _receive(self, timeout: float | None) -> bytes | None:
        if self.sock is None:
            raise ConnectionError("no session")
        self.sock.settimeout(timeout)
        try:
            packet, _ = self.sock.recvfrom(1500)
        except (socket.timeout, TimeoutError, BlockingIOError, OSError):
            return None
        return packet

    def poll(self) -> tuple[Input | None, list[tuple[int, int]]]:
        """Input plus any video packets the pad is missing.

        Everything waiting is drained here: a resend request must not be lost
        behind a newer input report.
        """
        report: Input | None = None
        wanted: list[tuple[int, int]] = []
        while True:
            packet = self._receive(0.0 if (report is not None or wanted) else 0.2)
            if packet is None:
                break
            if packet[0:1] == INPUT:
                report = decode_input(packet, self.width, self.height, self.center)
            elif packet[0:1] == RESEND:
                wanted.extend(decode_resend(packet))
            else:
                self._note_side_channel(packet)
        return report, wanted
