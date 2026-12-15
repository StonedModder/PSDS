"""A tiny deterministic guest program for the play tests.

Not an emulator: a program with a memory image, a CPU accumulator, an
audio counter and service state, driven frame by frame through the real
play loop.  Every step is a pure function of (state, input, plan), so two
runs of the same program with the same inputs must end byte-identical -
which is what the snapshot/resume test proves.
"""

from __future__ import annotations

import hashlib
import struct
from typing import Protocol

from play.input import GuestInputState
from play.snapshot import GuestState

RAM = 4096


class HidService(Protocol):
    """What the input router offers for persistence."""

    def dump_service_state(self) -> bytes: ...

    def restore_service_state(self, blob: bytes) -> None: ...


class MiniGuest:
    """The test program: LCG-stepped memory writes driven by HID input.

    The HID input service is guest-visible service state (as it is on real
    hardware), so it rides in snapshots: pass the router as ``hid_service``.
    """

    def __init__(self, hid_service: HidService | None = None) -> None:
        self.memory = bytearray(RAM)
        self.acc = 0x12345678
        self.cycles = 0
        self.frame = 0
        self.audio_samples = 0
        self.hid = bytes(0x2B0)
        self.shell_closed = False
        self.hid_service = hid_service
        self.order: list[str] = []

    # -- the play loop's guest interface -------------------------------------
    def run_cpu(self, ticks: int, state: object | None = None) -> None:
        self.order.append("cpu")
        self.cycles += ticks
        if state is not None:
            routed = state if isinstance(state, GuestInputState) else None
            assert routed is not None
            self.hid = bytes(routed.hid)
            self.shell_closed = routed.shell_closed
        noise = sum(self.hid) + int(self.shell_closed)
        self.acc = (self.acc * 1664525 + ticks * 1013904223 + noise) & 0xFFFFFFFF
        self.memory[self.acc % RAM] ^= (self.acc >> 16) & 0xFF
        self.memory[(self.acc >> 8) % RAM] = (self.frame ^ ticks) & 0xFF

    def render(self) -> None:
        self.order.append("graphics")
        self.frame += 1
        self.memory[0:8] = struct.pack("<QQ", self.frame & 0xFFFFFFFFFFFFFFFF, self.acc)[:8]

    def push_audio(self, samples: int) -> None:
        self.order.append("audio")
        self.audio_samples += samples
        self.memory[(self.audio_samples) % RAM] ^= samples & 0xFF

    # -- persistence ---------------------------------------------------------
    def dump_state(self) -> GuestState:
        services = {
            "cpu": struct.pack("<QQQQ", self.cycles, self.acc, self.frame, self.audio_samples),
            "hid": self.hid,
            "flags": struct.pack("<I", int(self.shell_closed)),
        }
        if self.hid_service is not None:
            services["hid-service"] = self.hid_service.dump_service_state()
        return GuestState(frame=self.frame, memory=bytes(self.memory), services=services)

    def restore_state(self, state: GuestState) -> None:
        self.memory = bytearray(state.memory)
        self.cycles, self.acc, self.frame, self.audio_samples = struct.unpack("<QQQQ", state.services["cpu"])
        self.hid = state.services["hid"]
        self.shell_closed = bool(struct.unpack("<I", state.services["flags"])[0])
        if self.hid_service is not None and "hid-service" in state.services:
            self.hid_service.restore_service_state(state.services["hid-service"])

    def digest(self) -> str:
        state = self.dump_state()
        h = hashlib.sha256()
        h.update(state.memory)
        for name in sorted(state.services):
            h.update(state.services[name])
        return h.hexdigest()
