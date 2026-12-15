"""One app, one ordered stream. Caller holds the session lock across sequences."""
import asyncio
import hashlib
import json
import re
from contextlib import suppress
from pathlib import Path
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / 'build/host/two-screens'
BUTTONS = Literal['A','B','X','Y','L','R','START','SELECT','UP','DOWN','LEFT','RIGHT']
Count = Annotated[int,Field(ge=0,le=2**64-1)]
Peak = Annotated[int,Field(ge=0,le=32768)]
PAIR_BYTES = (400+320)*240*3


class Packet(BaseModel):
    model_config = ConfigDict(strict=True,extra='forbid')


class Hello(Packet):
    protocol: Annotated[int,Field(ge=1,le=1)]
    app: Literal['ps5-3ds']
    build: Annotated[str,Field(pattern=r'^[A-Za-z0-9._-]{1,64}$')]
    target: Literal['host','ps5']
    scene: Literal['two-screens','title']


class State(Packet):
    frame: Count
    paused: bool
    actions: Count
    button: None
    touch: None


class Stats(Packet):
    frame: Count
    audio_frames: Count | None
    peak_l: Peak | None
    peak_r: Peak | None
    underruns: Count | None
    dropped: Count | None
    render_us: Count | None


class Event(Packet):
    frame: Count
    code: Annotated[str,Field(pattern=r'^[a-z][a-z0-9_]{0,31}$')]


class Events(Packet):
    events: Annotated[list[Event], Field(max_length=24)]


class Capture(Packet):
    frame: Count
    bytes: Literal[PAIR_BYTES]


class Rejected(ValueError):
    """An explicit, recoverable rejection from the app."""


def unique(pairs):
    value = dict(pairs)
    if len(value) != len(pairs):
        raise ValueError('Duplicate key')
    return value


class Link:
    def __init__(self, port=None, build=None, target='host', *, timeout=3.0):
        if port is not None and not (build and 1024 <= port <= 65535):
            raise ValueError('Specify a forwarded port and expected build.')
        self.port, self.build, self.target, self.timeout = port, build, target, timeout
        self.mode = 'forward' if port else 'fixture'
        self.reader = self.writer = self.process = None
        self.info = self.state = self.last_error = None
        self.frame = 0

    @property
    def connected(self):
        return self.info is not None

    async def close(self):
        self.info = self.state = self.reader = None
        self.frame = 0
        writer, process = self.writer, self.process
        self.writer = self.process = None
        if writer:
            writer.close()
            with suppress(OSError,TimeoutError):
                await asyncio.wait_for(writer.wait_closed(),0.4)
        if process:
            try:
                await asyncio.wait_for(process.wait(),0.6)
            except TimeoutError:
                with suppress(ProcessLookupError):
                    process.kill()
                await process.wait()

    async def connect(self):
        if self.connected:
            raise ValueError('Disconnect the active session first.')
        self.last_error = None
        digest = None
        try:
            async with asyncio.timeout(self.timeout):
                if self.port:
                    self.reader,self.writer = await asyncio.open_connection('127.0.0.1',self.port,limit=4096)
                else:
                    if FIXTURE.resolve() != FIXTURE or not FIXTURE.is_file():
                        raise FileNotFoundError
                    with FIXTURE.open('rb') as stream:
                        digest = hashlib.file_digest(stream,'sha256').hexdigest()
                    self.process = await asyncio.create_subprocess_exec(
                        FIXTURE, cwd=ROOT, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                        stderr=asyncio.subprocess.DEVNULL,limit=4096,env={'LC_ALL':'C'})
                    self.reader, self.writer = self.process.stdout,self.process.stdin
                hello = await self._exchange('HELLO')
                if (hello['target']!=self.target or (self.build and hello['build']!=self.build)
                        or (not self.port and hello['scene']!='two-screens')):
                    raise ValueError
                self.info = dict(hello,mode=self.mode, executable_sha256=digest)
                return self.info
        except BaseException as exc:
            await self._fail(exc)

    async def _fail(self,exc):
        if isinstance(exc, TimeoutError):
            reason='App timed out.'
        elif isinstance(exc,(FileNotFoundError, PermissionError)) and not self.port:
            reason='Build the host fixture first.'
        elif isinstance(exc, (EOFError,OSError)):
            reason='App connection lost or unavailable.'
        elif isinstance(exc, asyncio.CancelledError):
            reason='Session cancelled.'
        else:
            reason='Unexpected app or invalid reply.'
        self.last_error=reason
        await self.close()
        if not isinstance(exc,Exception):
            raise exc
        raise ValueError(reason) from None

    async def request(self, command):
        if not self.connected:
            raise ValueError('Connect first.')
        try:
            async with asyncio.timeout(self.timeout):
                return await self._exchange(command)
        except Rejected:
            raise
        except BaseException as exc:
            await self._fail(exc)

    async def _exchange(self, command):
        op=command.split(' ')[0]
        if op not in ('STATUS','PAUSE','RESUME','STEP','PRESS','TOUCH','CAPTURE','STATS','EVENTS','HELLO') or not re.fullmatch('[A-Z0-9 ]{1,95}',command):
            raise ValueError
        self.writer.write(command.encode('ascii')+b'\n')
        await self.writer.drain()
        raw=await self.reader.readuntil(b'\n')
        if len(raw)>4096:
            raise ValueError
        data=json.loads(raw.decode('ascii'),object_pairs_hook=unique)
        ok=data.pop('ok')
        if ok is False and set(data)=={'error'} and data['error'] in ('invalid','paused','running','busy','unsupported'):
            raise Rejected('App rejected request: '+data['error'])
        if ok is not True:
            raise ValueError
        model={'CAPTURE':Capture,'HELLO':Hello,'EVENTS':Events,'STATS':Stats}.get(op,State)
        result=model.model_validate(data).model_dump()
        if model is State:
            self._accept_state(result,op,command)
        if model is Events:
            frames=[event['frame'] for event in result['events']]
            if frames!=sorted(frames):
                raise ValueError
        if 'frame' in result:
            frame=result['frame']
            if frame<self.frame or (model is not State and self.state and self.state['paused'] and frame!=self.state['frame']):
                raise ValueError
            self.frame=frame
        if model is Capture:
            result['rgb']=await self.reader.readexactly(PAIR_BYTES)
        return result

    def _accept_state(self,state,op,command):
        prev=self.state
        if prev and state['actions']<prev['actions']:
            raise ValueError
        if op in ('STEP','PRESS','TOUCH'):
            if (not prev or not prev['paused'] or not state['paused']
                or state['frame']!=prev['frame']+int(command.split()[-1])
                or state['actions']!=prev['actions']+int(op!='STEP')):
                raise ValueError
        elif op in ('PAUSE','RESUME') and state['paused']!=(op=='PAUSE'):
            raise ValueError
        self.state=state
