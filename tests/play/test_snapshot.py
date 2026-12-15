"""Snapshot tests: exact resume, corruption rejection, mismatch rejection (E01-E03)."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from miniguest import MiniGuest
from play.input import InputRouter, SourceState, pad_lower_full
from play.loop import PlayLoop
from play.snapshot import (ABI, GuestState, SnapshotCorrupt, SnapshotError,
                           SnapshotMismatch, SnapshotStore, decode, encode)

FINGERPRINT = "gfp-0123456789abcdef"
OTHER = "gfp-fedcba9876543210"


def state(frame: int = 7) -> GuestState:
    return GuestState(frame=frame, memory=bytes(range(256)) * 4,
                      services={"cpu": b"\x01\x02", "hid": b"page"})


class Format(unittest.TestCase):
    def test_round_trip_keeps_memory_and_service_state(self):
        original = state()
        restored = decode(encode(original, fingerprint=FINGERPRINT), fingerprint=FINGERPRINT)
        self.assertEqual(restored, original)
        self.assertEqual(restored.digest(), original.digest())

    def test_corruption_is_rejected(self):
        blob = bytearray(encode(state(), fingerprint=FINGERPRINT))
        blob[-1] ^= 0xFF  # a flipped payload byte
        with self.assertRaises(SnapshotCorrupt):
            decode(bytes(blob), fingerprint=FINGERPRINT)

    def test_truncation_is_rejected(self):
        blob = encode(state(), fingerprint=FINGERPRINT)
        with self.assertRaises(SnapshotCorrupt):
            decode(blob[:-4], fingerprint=FINGERPRINT)   # interrupted write
        with self.assertRaises(SnapshotCorrupt):
            decode(b"", fingerprint=FINGERPRINT)
        with self.assertRaises(SnapshotCorrupt):
            decode(b"NOTASNAP" + blob[8:], fingerprint=FINGERPRINT)

    def test_header_damage_is_rejected(self):
        blob = bytearray(encode(state(), fingerprint=FINGERPRINT))
        blob[40] ^= 0xFF  # inside the JSON header
        with self.assertRaises(SnapshotCorrupt):
            decode(bytes(blob), fingerprint=FINGERPRINT)

    def test_mismatch_is_rejected_by_game_and_abi(self):
        blob = encode(state(), fingerprint=FINGERPRINT)
        with self.assertRaises(SnapshotMismatch):
            decode(blob, fingerprint=OTHER)     # different game content
        with self.assertRaises(SnapshotMismatch):
            decode(blob, fingerprint=FINGERPRINT, abi=ABI + 1)  # different runtime


class Store(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.store = SnapshotStore(Path(self.tmp.name) / "states")

    def test_durable_and_memory_stores_agree(self):
        self.store.save("mid", state(), fingerprint=FINGERPRINT)
        memory = SnapshotStore()  # no directory: in-memory (E02)
        memory.save("mid", state(), fingerprint=FINGERPRINT)
        self.assertEqual(self.store.load("mid", fingerprint=FINGERPRINT),
                         memory.load("mid", fingerprint=FINGERPRINT))

    def test_missing_key_and_unsafe_keys(self):
        with self.assertRaises(SnapshotCorrupt):
            self.store.load("nope", fingerprint=FINGERPRINT)
        for key in ("", "a/b", "a\\b", "x" * 65):
            with self.assertRaises(SnapshotError):
                self.store.save(key, state(), fingerprint=FINGERPRINT)

    def test_save_is_atomic_and_a_crash_keeps_the_previous_snapshot(self):
        self.store.save("slot", state(frame=1), fingerprint=FINGERPRINT)
        # Simulate a crash mid-write of a second save: garbage temp beside it.
        (Path(self.tmp.name) / "states" / "slot.snap.tmp").write_bytes(b"partial")
        self.assertEqual(self.store.load("slot", fingerprint=FINGERPRINT).frame, 1)
        leftovers = list((Path(self.tmp.name) / "states").glob("*.tmp"))
        self.assertTrue(all(p.name.endswith(".snap.tmp") for p in leftovers))

    def test_a_corrupt_snapshot_never_touches_ordinary_saves(self):
        from play.saves import GameIdentity, SaveStore

        saves = SaveStore(Path(self.tmp.name) / "psds")
        game = GameIdentity(content_digest="ab" * 32, title_id="PPSA00001")
        saves.create(game, "player")
        saves.put(game, "player", "00000001.sav", b"progress")
        before = saves.read(game, "player", "00000001.sav")

        self.store.save("slot", state(), fingerprint=FINGERPRINT)
        path = Path(self.tmp.name) / "states" / "slot.snap"
        blob = bytearray(path.read_bytes())
        blob[-1] ^= 0xFF
        path.write_bytes(bytes(blob))
        with self.assertRaises(SnapshotCorrupt):
            self.store.load("slot", fingerprint=FINGERPRINT)
        # E03: rejecting a checkpoint never changes ordinary saves.
        self.assertEqual(saves.read(game, "player", "00000001.sav"), before)


class FakeClock:
    """Instant time: pacing sleeps only move the fake clock."""

    def __init__(self) -> None:
        self.now_ns = 0

    def clock(self) -> int:
        return self.now_ns

    def sleep(self, seconds: float) -> None:
        self.now_ns += int(seconds * 1e9)


class Resume(unittest.TestCase):
    """E01/E03: run a program, snapshot mid-loop, resume to the identical state."""

    def timeline(self, frame: int) -> SourceState:
        if frame % 7 == 0:
            return SourceState(name="gamepad", buttons=frozenset({"A", "Up"}), left=(0.5, -0.25))
        if 40 <= frame < 200 and frame % 3 == 0:
            return SourceState(name="gamepad", touch=(100 + frame % 500, 50 + frame % 400))
        return SourceState(name="gamepad")

    def session(self):
        clock = FakeClock()
        router = InputRouter()
        router.connect("gamepad", pad_lower_full())
        guest = MiniGuest(hid_service=router)
        loop = PlayLoop(guest, input_for=lambda frame: router.submit(self.timeline(frame), tick=frame),
                        clock_ns=clock.clock, sleep=clock.sleep)
        return guest, loop

    def test_snapshot_mid_loop_resumes_to_the_identical_final_state(self):
        guest, loop = self.session()
        loop.run(120, fast_forward=True)

        store = SnapshotStore(Path(self.tmp_dir()) / "checkpoints")
        store.save("mid", guest.dump_state(), fingerprint=FINGERPRINT)
        loop.run(180, fast_forward=True)  # on to frame 300
        final = guest.dump_state()

        restored_guest, restored_loop = self.session()
        restored_guest.restore_state(store.load("mid", fingerprint=FINGERPRINT))
        restored_loop.next_frame = 120
        restored_loop.run(180, fast_forward=True)
        resumed = restored_guest.dump_state()

        self.assertEqual(resumed.frame, 300)
        self.assertEqual(final.digest(), resumed.digest())
        self.assertEqual(final.memory, resumed.memory)          # identical guest memory
        self.assertEqual(final.services, resumed.services)      # identical service state

    def test_resumed_frames_run_the_same_schedule(self):
        _, loop = self.session()
        _, resumed_loop = self.session()
        plans = [loop.plan(frame) for frame in range(120, 300)]
        resumed_loop.next_frame = 120
        self.assertEqual([resumed_loop.plan(plan.frame) for plan in plans], plans)

    def test_resume_at_a_different_pace_is_still_identical(self):
        store = SnapshotStore()
        guest, loop = self.session()
        loop.run(120, fast_forward=True)
        store.save("mid", guest.dump_state(), fingerprint=FINGERPRINT)
        loop.run(180, speed=2.0)  # paced at 2x, not fast-forward
        final = guest.dump_state()

        restored_guest, restored_loop = self.session()
        restored_guest.restore_state(store.load("mid", fingerprint=FINGERPRINT))
        restored_loop.next_frame = 120
        restored_loop.run(180, fast_forward=True)
        self.assertEqual(final.digest(), restored_guest.dump_state().digest())

    def tmp_dir(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        return tmp.name


if __name__ == "__main__":
    unittest.main()
