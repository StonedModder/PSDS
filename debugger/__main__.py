"""Local development debugger for the native 3DS-on-PS5 runtime.

Stdio only. Private loopback forward or the original two-screen fixture. No files,
process control, save access or public listener.
"""
import argparse
import json
from pathlib import Path
from typing import Annotated, Any, Literal

from mcp.server.fastmcp import FastMCP, Image
from mcp.types import ToolAnnotations
from pydantic import Field

from . import schemas
from .schemas import Closed, Diff, Evidence, Events, Scenario, Screen, Session, State, Stats
from .station import Station

ROOT = Path(__file__).resolve().parents[1]
READ = ToolAnnotations(readOnlyHint=True,openWorldHint=False)
MOVE = ToolAnnotations(readOnlyHint=False,destructiveHint=False,openWorldHint=False)

parser = argparse.ArgumentParser(add_help=False)
parser.add_argument('--forward',type=int)
parser.add_argument('--target',choices=('host','ps5'),default='host')
parser.add_argument('--build')
parser.add_argument('--control',action='store_true')
parser.add_argument('--timeout',type=float,default=3.0)
args,_ = parser.parse_known_args()
if args.forward is not None and not 1024 <= args.forward <= 65535:
    raise SystemExit('Forwarded port must be 1024-65535.')
if args.forward and not args.build:
    raise SystemExit('--build is required with --forward.')
station = Station(args)

mcp = FastMCP('3DS on PS5',instructions=(
    'Inspect and test one running development build. Start with status, connect, then capture. '
    'Playback and input change state, so require --control and restore ordinary play on disconnect.'),
    log_level='WARNING')


@mcp.tool(annotations=READ)
async def status() -> Session:
    """Session, build identity and frame state. Does not launch anything."""
    return schemas.Session.model_validate(station.summary())


@mcp.tool(annotations=MOVE)
async def connect() -> Session:
    """Attach to the forwarded build, or start the local two-screen fixture."""
    try:
        return schemas.Session.model_validate(await station.connect())
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=MOVE)
async def disconnect() -> Closed:
    """Release input and restore playback before closing."""
    try:
        return schemas.Closed.model_validate(await station.disconnect())
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=MOVE)
async def playback(action: Literal['pause','resume']) -> State:
    """Pause or resume the program without discarding progress."""
    try:
        return schemas.State.model_validate(await station.playback(action))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=MOVE)
async def step(frames: Annotated[int,Field(ge=1,le=600,description='Neutral frames to advance.')]) -> State:
    """Advance paused frames. The program pauses first if it was running."""
    try:
        return schemas.State.model_validate(await station.step(frames))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=MOVE)
async def pad_press(button: Literal['A','B','X','Y','L','R','START','SELECT','UP','DOWN','LEFT','RIGHT']) -> State:
    """Hold one control for one frame while paused, then release it."""
    try:
        return schemas.State.model_validate(await station.press(button))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=READ)
async def capture(screen: Literal['top','bottom'] = 'bottom') -> Screen:
    """Capture both screens from one frame and describe one of them."""
    try:
        return schemas.Screen.model_validate(await station.capture(screen))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=READ)
async def screen_image(frame_id: str, screen: Literal['top','bottom'] = 'bottom') -> Image:
    """Return a captured screen as a PNG image."""
    try:
        return Image(data=station.frames.png(frame_id,screen),format='png')
    except ValueError as exc:
        raise ValueError('Capture not found or expired.') from exc


@mcp.tool(annotations=READ)
async def diff_frames(before: str, after: str, screen: Literal['top','bottom'] = 'bottom',
    x: int | None = None, y: int | None = None, width: int | None = None, height: int | None = None,
    tolerance: Annotated[int,Field(ge=0,le=255)] = 0) -> Diff:
    """Compare two captures. Give all four region fields or none."""
    region = (x,y,width,height)
    if any(v is not None for v in region) and any(v is None for v in region):
        raise ValueError('Give all four region fields or none.')
    try:
        return schemas.Diff.model_validate(station.frames.diff(before,after,screen,region if x is not None else None,tolerance))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=READ)
async def stats() -> Stats:
    """Audio, frame, drop and last render timing counters."""
    try:
        return schemas.Stats.model_validate(await station.stats())
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=READ)
async def events() -> Events:
    """Recent bounded runtime events, oldest first."""
    try:
        return schemas.Events.model_validate(await station.events())
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=MOVE)
async def run_scenario(steps: list[dict[str, Any]]) -> Scenario:
    """Run 1-24 ordered steps, stop at the first failure and restore playback.

    Steps: {"op":"step","frames":1-600}; {"op":"press","button":"A"};
    {"op":"touch","space":"gamepad"|"lower","x","y","frames"} (gamepad pixels are
    mapped into the lower screen); {"op":"capture","screen":"top"|"bottom"};
    {"op":"expect","field":"frame"|"paused"|"actions"|"button"|"touch","value":...}.
    """
    try:
        return schemas.Scenario.model_validate(await station.scenario(steps))
    except ValueError as exc:
        raise ValueError(str(exc)) from None


@mcp.tool(annotations=READ)
async def evidence() -> Evidence:
    """Last scenario result and the state observed after it."""
    if not station.evidence:
        raise ValueError('No scenario has run in this session.')
    return schemas.Evidence.model_validate(station.evidence)


@mcp.resource('debug://guide/protocol',mime_type='text/markdown')
def protocol() -> str:
    """Version 1 protocol and its fixed limits."""
    return (ROOT / 'wiki/45-Debug-Protocol.md').read_text(encoding='utf-8')


@mcp.resource('debug://guide/testing',mime_type='text/markdown')
def testing() -> str:
    """How this project decides that a result counts."""
    return (ROOT / 'wiki/03-Evidence.md').read_text(encoding='utf-8')


@mcp.resource('debug://session/state',mime_type='application/json')
def session_state() -> str:
    """Current session summary as JSON."""
    return json.dumps(station.summary(),sort_keys=True)


@mcp.prompt()
def diagnose() -> str:
    """Investigate a stalled or wrong-looking frame."""
    return ('Call status; stop if disconnected. Capture both screens. Compare with the previous '
            'capture and read events and stats. State whether the program is paused, stalled in '
            'the app, or rendering the wrong content. Do not send input or change playback.')


@mcp.prompt()
def verify_input() -> str:
    """Check that one control reaches the program."""
    return ('Connect with control. Capture. Run a two-step scenario: press the control, then '
            'capture. Compare the region that should change, and report the changed pixel count. '
            'Disconnect and confirm playback was restored.')


@mcp.prompt()
def screen_layout() -> str:
    """Check the lower-screen geometry and border rejection."""
    return ('Capture. Confirm the top image is 400x240 and the lower is 320x240. Run a touch at '
            'the centre with expect actions, then at a GamePad border pixel with expect actions '
            'unchanged. Report the rejected pixel and the mapping used.')


if __name__ == '__main__':
    mcp.run(transport='stdio')