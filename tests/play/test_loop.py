"""Play-loop tests: the 59.83 Hz frame schedule, pacing and fast-forward."""

from __future__ import annotations

import unittest

from miniguest import MiniGuest
from play.loop import AUDIO_RATE_HZ, PHASE_ORDER, SCREEN_HZ, FrameScheduler, PlayLoop


class FakeClock:
    """A clock whose sleep actually moves time - pacing without waiting."""

    def __init__(self) -> None:
        self.now_ns = 0
        self.sleeps: list[float] = []

    def clock(self) -> int:
        return self.now_ns

    def sleep(self, seconds: float) -> None:
        self.sleeps.append(seconds)
        self.now_ns += int(seconds * 1e9)


def load(guest: MiniGuest) -> tuple[int, int, int]:
    return guest.cycles, guest.frame, guest.audio_samples


class Schedule(unittest.TestCase):
    def test_frame_grid_is_5983_hz(self):
        scheduler = FrameScheduler()
        # 5983 frames is exactly 100 seconds of 59.83 Hz video.
        self.assertEqual(scheduler.frame_time_ns(5983), 100 * 10**9)
        self.assertAlmostEqual(10**9 / scheduler.frame_time_ns(1), SCREEN_HZ, places=2)
        self.assertAlmostEqual(SCREEN_HZ, 59.83)

    def test_plan_is_a_pure_function_of_the_frame(self):
        a, b = FrameScheduler(), FrameScheduler()
        for frame in (0, 1, 5982, 5983, 100_000):
            self.assertEqual(a.plan(frame), b.plan(frame))
        # Order of evaluation must not matter (deterministic host runs).
        self.assertEqual(FrameScheduler().plan(777), a.plan(777))

    def test_audio_never_rounds_every_frame_to_the_same_count(self):
        scheduler = FrameScheduler()
        samples = [scheduler.plan(frame).audio_samples for frame in range(5983)]
        self.assertTrue(all(count in (547, 548) for count in samples), samples[:10])
        self.assertGreater(len(set(samples)), 1)  # frames differ: no naive rounding
        # ...but the long-run sum is exact: 100 s of 32728 Hz audio, zero drift.
        self.assertEqual(scheduler.samples_between(0, 5983), 100 * AUDIO_RATE_HZ)

    def test_cpu_quanta_sum_exactly(self):
        scheduler = FrameScheduler()
        self.assertEqual(scheduler.ticks_between(0, 5983), 100 * scheduler.tick_rate)
        plans = [scheduler.plan(frame) for frame in range(200)]
        self.assertEqual(sum(plan.cpu_ticks for plan in plans), scheduler.ticks_between(0, 200))
        self.assertTrue(all(plan.vblank and plan.graphics_slot == 1 for plan in plans))

    def test_invalid_rates_and_frames_are_refused(self):
        with self.assertRaises(ValueError):
            FrameScheduler(tick_rate=0)
        with self.assertRaises(ValueError):
            FrameScheduler().plan(-1)


class Pacing(unittest.TestCase):
    def setUp(self):
        self.clock = FakeClock()
        self.guest = MiniGuest()
        self.loop = PlayLoop(self.guest, clock_ns=self.clock.clock, sleep=self.clock.sleep)

    def test_paced_run_sleeps_on_the_frame_grid_without_drift(self):
        report = self.loop.run(60)
        self.assertEqual(len(self.clock.sleeps), 60)
        self.assertAlmostEqual(sum(self.clock.sleeps), 60 / 59.83, places=4)
        self.assertAlmostEqual(report.wall_seconds, 60 / 59.83, places=4)
        self.assertAlmostEqual(report.paced_seconds, 60 / 59.83, places=6)
        # Deadlines are absolute from the run start: the clock lands on the
        # frame grid, whatever the per-sleep float rounding did.
        self.assertAlmostEqual(self.clock.now_ns, self.loop.scheduler.frame_time_ns(60), delta=60)

    def test_phase_order_is_cpu_graphics_audio(self):
        self.loop.run(3)
        self.assertEqual(set(self.guest.order[0:3]), set(PHASE_ORDER))
        self.assertEqual(self.guest.order[:3], ["cpu", "graphics", "audio"])
        self.assertEqual(self.guest.order, ["cpu", "graphics", "audio"] * 3)

    def test_fast_forward_runs_the_full_plan_unthrottled(self):
        paced = PlayLoop(MiniGuest(), clock_ns=self.clock.clock, sleep=self.clock.sleep)
        paced.run(300)
        slept = list(self.clock.sleeps)
        self.clock.sleeps.clear()

        guest = MiniGuest()
        fast = PlayLoop(guest, clock_ns=self.clock.clock, sleep=self.clock.sleep)
        report = fast.run(300, fast_forward=True)
        self.assertEqual(self.clock.sleeps, [])       # no sleeping at all
        self.assertTrue(report.fast_forward)
        self.assertEqual(report.speed, float("inf"))

        # Every frame still ran its full CPU/graphics/audio plan.
        reference = MiniGuest()
        PlayLoop(reference).run(300, fast_forward=True)
        self.assertEqual(load(guest), load(reference))
        self.assertEqual(guest.digest(), reference.digest())
        self.assertEqual(len(slept), 300)

    def test_paced_and_fast_forward_reach_the_same_state(self):
        paced_guest = MiniGuest()
        PlayLoop(paced_guest, clock_ns=self.clock.clock, sleep=self.clock.sleep).run(200)
        fast_guest = MiniGuest()
        PlayLoop(fast_guest).run(200, fast_forward=True)
        self.assertEqual(load(paced_guest), load(fast_guest))
        self.assertEqual(paced_guest.digest(), fast_guest.digest())

    def test_speed_multiplier_scales_the_pace(self):
        self.loop.run(60, speed=2.0)
        self.assertAlmostEqual(sum(self.clock.sleeps), 30 / 59.83, places=4)
        self.assertAlmostEqual(self.loop.scheduler.frame_time_ns(60) / 2, self.clock.now_ns, delta=1000)

    def test_a_second_run_continues_the_frame_count(self):
        self.loop.run(10)
        report = self.loop.run(5, fast_forward=True)
        self.assertEqual(report.first_frame, 10)
        self.assertEqual(self.loop.next_frame, 15)

    def test_bad_arguments_are_refused(self):
        with self.assertRaises(ValueError):
            self.loop.run(1, speed=0)
        with self.assertRaises(ValueError):
            self.loop.run(-1)

    def test_input_is_routed_once_per_frame(self):
        seen: list[int] = []
        guest = MiniGuest()
        loop = PlayLoop(guest, input_for=lambda frame: seen.append(frame) or None)
        loop.run(7, fast_forward=True)
        self.assertEqual(seen, list(range(7)))


if __name__ == "__main__":
    unittest.main()
