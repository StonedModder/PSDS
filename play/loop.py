"""The play loop: 59.83 Hz pacing, per-frame scheduling, fast-forward.

The 3DS screens refresh at 59.83 Hz, so a frame is 1/59.83 seconds and the
loop schedules every frame's work against that grid rather than against
wall time.  A frame's plan is a pure function of the frame index:

1. **CPU**      - one quantum of guest CPU ticks, cut from the ARM11 clock
                  by exact rational accumulation (no per-frame rounding
                  drift, so a long run never gains or loses a tick).
2. **graphics** - one present / vblank slot for the frame.
3. **audio**    - the frame's sample count at the 3DS DSP rate, again with
                  exact accumulation: samples per frame alternate (never
                  ``round(rate / 59.83)`` every frame), so audio never
                  drifts against video over a long session (W03's rule).

Because the plan is deterministic in ``(frame index, config)``, a host can
run a guest deterministically: the same program with the same input script
reaches the same state at 1x paced, at 2x, or in fast-forward - only the
wall-clock sleeping differs.  Fast-forward runs every frame's full plan
unthrottled; it never skips CPU, graphics or audio work.
"""

from __future__ import annotations

import time
from dataclasses import dataclass
from fractions import Fraction
from typing import Callable, Protocol

SCREEN_HZ = 59.83  # the 3DS screens' vertical refresh rate
SCREEN_HZ_EXACT = Fraction(5983, 100)
TICK_RATE_HZ = 268_000_000  # ARM11 clock the CPU quanta are cut from (configurable)
AUDIO_RATE_HZ = 32728  # the 3DS DSP's native sample rate (configurable)

PHASE_ORDER = ("cpu", "graphics", "audio")


@dataclass(frozen=True)
class FramePlan:
    """What one frame runs: CPU quantum, graphics slot, audio block."""

    frame: int
    cpu_ticks: int
    graphics_slot: int
    audio_samples: int

    @property
    def vblank(self) -> bool:
        return True  # every planned frame presents exactly once


class FrameScheduler:
    """Pure per-frame scheduling against the 59.83 Hz grid.

    Counts come from floor accumulation over the frame index, so
    ``plan(n)`` depends on nothing but ``n`` and the rates, and the sum over
    frames ``0..n-1`` equals exactly ``floor(n * rate / 59.83)``.
    """

    def __init__(self, *, tick_rate: int = TICK_RATE_HZ, audio_rate: int = AUDIO_RATE_HZ,
                 screen_hz: Fraction = SCREEN_HZ_EXACT) -> None:
        if screen_hz <= 0 or tick_rate <= 0 or audio_rate <= 0:
            raise ValueError("rates must be positive")
        self.tick_rate = tick_rate
        self.audio_rate = audio_rate
        self.screen_hz = screen_hz

    def _span(self, rate: int, frames: int) -> int:
        # rate * frames / screen_hz, floored - exact integer arithmetic.
        value = Fraction(rate) * frames / self.screen_hz
        return value.numerator // value.denominator

    def plan(self, frame: int) -> FramePlan:
        if frame < 0:
            raise ValueError("frame index must be >= 0")
        return FramePlan(
            frame=frame,
            cpu_ticks=self._span(self.tick_rate, frame + 1) - self._span(self.tick_rate, frame),
            graphics_slot=1,
            audio_samples=self._span(self.audio_rate, frame + 1) - self._span(self.audio_rate, frame),
        )

    def ticks_between(self, first: int, last: int) -> int:
        """Total CPU ticks for frames ``first`` (inclusive) to ``last`` (exclusive)."""
        return self._span(self.tick_rate, last) - self._span(self.tick_rate, first)

    def samples_between(self, first: int, last: int) -> int:
        """Total audio samples for frames ``first`` to ``last`` - drift-free."""
        return self._span(self.audio_rate, last) - self._span(self.audio_rate, first)

    def frame_time_ns(self, frame: int) -> int:
        """Timestamp of frame ``frame`` from frame 0, in nanoseconds (rounded down)."""
        value = Fraction(10**9) * frame / self.screen_hz
        return value.numerator // value.denominator


class FrameGuest(Protocol):
    """What the play loop drives, in the fixed phase order."""

    def run_cpu(self, ticks: int, state: object | None = None) -> None: ...

    def render(self) -> None: ...

    def push_audio(self, samples: int) -> None: ...


@dataclass(frozen=True)
class RunReport:
    """What a run actually did."""

    first_frame: int
    frames: int
    wall_seconds: float
    paced_seconds: float  # what 1x pacing alone would have taken
    fast_forward: bool

    @property
    def speed(self) -> float:
        if self.wall_seconds <= 0:
            return float("inf")
        return self.paced_seconds / self.wall_seconds


class PlayLoop:
    """Run a guest's frames against the schedule.

    ``input_for(frame)`` (optional) is called at the start of each frame so
    input routing can hand the guest its HID page state; wall-clock pacing
    is injected (``clock_ns`` / ``sleep``) so tests never sleep.
    """

    def __init__(self, guest: FrameGuest, *, scheduler: FrameScheduler | None = None,
                 input_for: Callable[[int], object | None] | None = None,
                 clock_ns: Callable[[], int] = time.monotonic_ns,
                 sleep: Callable[[float], None] = time.sleep) -> None:
        self.guest = guest
        self.scheduler = scheduler or FrameScheduler()
        self.input_for = input_for
        self._clock_ns = clock_ns
        self._sleep = sleep
        self.next_frame = 0

    def plan(self, frame: int) -> FramePlan:
        return self.scheduler.plan(frame)

    def run(self, frames: int, *, speed: float = 1.0, fast_forward: bool = False) -> RunReport:
        """Run ``frames`` frames from ``next_frame``.

        ``speed`` multiplies the pace (2.0 = twice real time, still every
        frame's full plan).  ``fast_forward`` runs unthrottled.  The guest
        outcome is identical either way.
        """
        if frames < 0:
            raise ValueError("frames must be >= 0")
        if speed <= 0:
            raise ValueError("speed must be > 0")
        first = self.next_frame
        started = self._clock_ns()
        for step in range(frames):
            frame = first + step
            plan = self.scheduler.plan(frame)
            state = self.input_for(frame) if self.input_for is not None else None
            self.guest.run_cpu(plan.cpu_ticks, state)
            self.guest.render()
            self.guest.push_audio(plan.audio_samples)
            self.next_frame = frame + 1
            if not fast_forward:
                self._pace(started, step + 1, speed)
        wall = (self._clock_ns() - started) / 1e9
        paced = self.scheduler.frame_time_ns(frames) / 1e9 / speed
        return RunReport(first_frame=first, frames=frames, wall_seconds=wall,
                         paced_seconds=paced, fast_forward=fast_forward)

    def _pace(self, started_ns: int, done: int, speed: float) -> None:
        """Sleep to the frame's deadline on the grid.

        Deadlines derive from the run start, so sleep jitter cannot drift:
        frame ``done`` ends at ``start + frame_time_ns(done) / speed``.
        """
        deadline = started_ns + int(self.scheduler.frame_time_ns(done) / speed)
        remaining = (deadline - self._clock_ns()) / 1e9
        if remaining > 0:
            self._sleep(remaining)
