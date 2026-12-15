"""The console_* tools: same stdio entry point, fake payload script, no console.

The fake records every argv the server sends; these tests assert the exact argv
for each command and that the grab PNG lands in an artifact file.
"""

import asyncio
import hashlib
import json
import os
import sys
import tempfile
from contextlib import asynccontextmanager
from pathlib import Path

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

ROOT = Path(__file__).resolve().parents[2]
FAKE = ROOT / 'tests' / 'fake_payload.py'

REQUEST = '/data/homebrew/PPSA12345/devloop-shot'
FOLDER = '/data/homebrew/PPSA12345/baseq3/screenshots'


class Harness:
    def __init__(self, mode='ok'):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.log = self.root / 'argv.log'
        self.artifacts = self.root / 'artifacts'
        self.mode = mode

    def env(self):
        return {**os.environ, **{
            'PSDS_PAYLOAD_SCRIPT': str(FAKE),
            'PSDS_FAKE_PAYLOAD_LOG': str(self.log),
            'PSDS_CONSOLE_ARTIFACTS': str(self.artifacts),
            'PSDS_FAKE_MODE': self.mode,
        }}

    def sent(self):
        if not self.log.is_file():
            return []
        # Full argv as the server sent it: [python, script, *protocol words].
        return [json.loads(line) for line in self.log.read_text(encoding='utf-8').splitlines()]

    def tails(self):
        return [line[2:] for line in self.sent()]

    def close(self):
        self.tmp.cleanup()


@asynccontextmanager
async def client(harness, *args):
    params = StdioServerParameters(
        command=sys.executable, args=[str(ROOT / 'serve_debug.py'), *args],
        cwd=ROOT, env=harness.env())
    async with asyncio.timeout(30), stdio_client(params) as (reader, writer):
        async with ClientSession(reader, writer) as session:
            await session.initialize()
            yield session


def is_error(result):
    data = result.model_dump()
    return bool(data.get('is_error') or data.get('isError'))


async def call(session, name, **args):
    result = await session.call_tool(name, args)
    text = result.content[0].text
    if is_error(result) or text.startswith('Error executing tool'):
        raise AssertionError(text)
    return json.loads(text)


async def fails(session, name, **args):
    result = await session.call_tool(name, args)
    return is_error(result) or result.content[0].text.startswith('Error executing tool')


def test_console_commands_send_exact_argv():
    harness = Harness()
    try:
        async def run():
            async with client(harness) as session:
                names = {tool.name for tool in (await session.list_tools()).tools}
                assert names >= {'console_ping', 'console_launch', 'console_kill',
                                 'console_fixmode', 'console_grab'}
                ping = await call(session, 'console_ping')
                assert ping['ok'] and ping['answer'].startswith('ok ps5loop 1 pid=4242')
                launch = await call(session, 'console_launch', title_id='PPSA12345')
                assert 'ok launch PPSA12345' in launch['answer']
                killed = await call(session, 'console_kill')
                assert 'ok kill result=' in killed['answer']
                fixed = await call(session, 'console_fixmode', title_id='PPSA99303')
                assert 'ok fixmode PPSA99303' in fixed['answer']
                for reply in (ping, launch, killed, fixed):
                    assert reply['argv'][0] == sys.executable
                    assert reply['argv'][1] == str(FAKE)
                assert harness.sent() == [reply['argv'] for reply in
                                          (ping, launch, killed, fixed)]
                assert harness.tails() == [
                    ['ping'],
                    ['raw', 'launch', 'PPSA12345'],
                    ['raw', 'kill'],
                    ['raw', 'fixmode', 'PPSA99303'],
                ]
        asyncio.run(run())
    finally:
        harness.close()


def test_console_grab_writes_png_artifact():
    harness = Harness()
    try:
        async def run():
            async with client(harness) as session:
                grab = await call(session, 'console_grab', request=REQUEST, folder=FOLDER)
                assert grab['answer'].startswith('ok file size=')
                path = Path(grab['path'])
                png = path.read_bytes()
                assert path.parent == harness.artifacts
                assert png.startswith(b'\x89PNG')
                assert grab['size'] == len(png)
                assert grab['sha256'] == hashlib.sha256(png).hexdigest()
                assert harness.tails() == [['raw', 'grab', REQUEST, FOLDER]]
        asyncio.run(run())
    finally:
        harness.close()


def test_console_validation_rejects_before_spawning():
    harness = Harness()
    try:
        async def run():
            async with client(harness) as session:
                assert await fails(session, 'console_launch', title_id='PPSA 1')
                assert await fails(session, 'console_launch', title_id='PPSA;reboot')
                assert await fails(session, 'console_fixmode', title_id='x' * 33)
                assert await fails(session, 'console_grab',
                                   request='/user/av_contents/photo/x', folder=FOLDER)
                assert await fails(session, 'console_grab',
                                   request=REQUEST, folder='/data/monMMO/screenshots')
                assert await fails(session, 'console_grab',
                                   request='/data/homebrew/AAAA1/x', folder='/data/homebrew/B/shots')
                assert harness.sent() == []
                # The fixture session is untouched by all of this.
                status = await call(session, 'status')
                assert status['connected'] is False and status['mode'] == 'fixture'
        asyncio.run(run())
    finally:
        harness.close()


def test_console_refusal_is_a_tool_error():
    harness = Harness(mode='fail')
    try:
        async def run():
            async with client(harness) as session:
                assert await fails(session, 'console_ping')
                assert await fails(session, 'console_kill')
                assert harness.tails() == [['ping'], ['raw', 'kill']]
        asyncio.run(run())
    finally:
        harness.close()


def test_fixture_tools_still_work():
    harness = Harness()
    try:
        async def run():
            async with client(harness) as session:
                names = {tool.name for tool in (await session.list_tools()).tools}
                assert names >= {'status', 'connect', 'disconnect', 'playback', 'step',
                                 'pad_press', 'capture', 'screen_image', 'diff_frames',
                                 'stats', 'events', 'run_scenario', 'evidence'}
                status = await call(session, 'status')
                assert status['connected'] is False and status['read_only'] is True
                assert await fails(session, 'capture')
        asyncio.run(run())
    finally:
        harness.close()
