"""Typed responses. Every tool returns one of these, so clients get real fields."""
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field

Count = Annotated[int, Field(ge=0)]
Peak = Annotated[int, Field(ge=0, le=32768)]


class Out(BaseModel):
    model_config = ConfigDict(extra='forbid')


class Session(Out):
    connected: bool
    mode: Literal['fixture','forward']
    target: Literal['host','ps5']
    read_only: bool
    build: str | None = None
    scene: str | None = None
    executable_sha256: str | None = None
    frame: Count | None = None
    paused: bool | None = None
    actions: Count | None = None
    button: str | None = None
    touch: list[int] | None = None
    last_error: str | None = None


class Closed(Out):
    connected: bool
    restored: bool


class State(Out):
    frame: Count
    paused: bool
    actions: Count
    button: str | None
    touch: list[int] | None


class Screen(Out):
    id: str
    frame: Count
    width: int
    height: int
    sha256: str
    black_pct: float
    mean_rgb: list[float]


class Stats(Out):
    frame: Count
    audio_frames: Count | None
    peak_l: Peak | None
    peak_r: Peak | None
    underruns: Count | None
    dropped: Count | None
    render_us: Count | None


class Event(Out):
    frame: Count
    code: str


class Events(Out):
    events: list[Event]


class Step(Out):
    op: str
    ok: bool
    field: str | None = None
    id: str | None = None


class Scenario(Out):
    passed: bool
    steps: list[Step]
    failed_step: int | None
    frames: list[str]
    stats: Stats | None
    restored: bool


class Evidence(Out):
    scenario: Scenario
    state: State | None


class Diff(Out):
    screen: Literal['top','bottom']
    region: list[int]
    tolerance: int
    changed: Count
    changed_pct: float
    bounds: list[int] | None
    max_delta: int


class ConsoleReply(Out):
    """One payload text-protocol answer and the exact argv that asked for it."""
    ok: bool
    command: str
    answer: str
    argv: list[str]


class ConsoleGrab(Out):
    """A grabbed frame saved as a PNG artifact, with its provenance."""
    ok: bool
    command: str
    answer: str
    argv: list[str]
    path: str
    size: Count
    sha256: str
