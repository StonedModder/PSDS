"""Use the real SDK client to exercise the installed stdio entry point."""

import asyncio
import json
from contextlib import asynccontextmanager
from pathlib import Path
import sys

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

ROOT = Path(__file__).resolve().parents[2]


@asynccontextmanager
async def client(*args):
    params = StdioServerParameters(
        command=sys.executable, args=[str(ROOT / 'serve_debug.py'), *args], cwd=ROOT
    )
    async with asyncio.timeout(30), stdio_client(params) as (reader, writer):
        async with ClientSession(reader, writer) as session:
            await session.initialize()
            yield session


def is_error(result):
    data = result.model_dump()
    return bool(data.get('is_error') or data.get('isError'))


async def text_result(session, name, **args):
    result = await session.call_tool(name, args)
    text = result.content[0].text
    if is_error(result) or text.startswith('Error executing tool'):
        raise AssertionError(text)
    return json.loads(text)


async def fails(session, name, **args):
    result = await session.call_tool(name, args)
    return is_error(result) or result.content[0].text.startswith('Error executing tool')


async def call(session, name, **args):
    return await text_result(session, name, **args)


def test_launch_without_target():
    async def run():
        async with client() as session:
            status = await call(session, 'status')
            assert status['connected'] is False and status['mode'] == 'fixture'
            assert status['read_only'] is True and status['last_error'] is None
            assert await fails(session, 'capture')
            resources = (await session.list_resources()).resources
            assert {str(r.uri) for r in resources} >= {'debug://guide/protocol', 'debug://session/state'}
            guide = await session.read_resource('debug://guide/protocol')
            assert '## Version 1' in guide.contents[0].text
            assert len((await session.list_prompts()).prompts) >= 1
    assert (ROOT / 'debugger/__main__.py').is_file(), 'No stdio entry point'
    asyncio.run(run())


def test_attach_read_only():
    from test_link import peer, HELLO, STATE
    async def run():
        async with peer([HELLO,STATE,STATE,STATE]) as (port,commands):
            async with client('--forward',str(port),'--target','host','--build','contract-1') as session:
                result=await call(session,'connect')
                assert result['read_only'] and result['connected'] and result['frame']==3
                assert await fails(session, 'step', frames=2)
                assert await fails(session, 'pad_press', button='A')
                assert await fails(session, 'playback', action='resume')
                assert (await call(session,'status'))['frame']==3
                assert not (await call(session,'disconnect'))['connected']
                assert commands==['HELLO','STATUS']
    asyncio.run(run())


def test_script_and_rollback():
    from test_link import peer, HELLO, STATE
    live=dict(STATE,paused=False)
    after=dict(STATE,frame=5,actions=1)
    async def run():
        replies=[HELLO,live,live,STATE,after,after,dict(ok=True,frame=5,audio_frames=0,peak_l=0,peak_r=0,underruns=0,dropped=0,render_us=0),dict(after,paused=False)]
        async with peer(replies) as (port,commands):
            async with client('--forward',str(port),'--target','host','--build','contract-1','--control') as session:
                await call(session,'connect')
                for args in [[{'op':'step','frames':1},{'op':'touch','x':320,'y':1}],
                         [{'op':'step','frames':False}],[{'op':'press','button':'No'}],
                         [{'op':'step','frames':1,'extra':0}],[],[{'op':'step','frames':600}]*10]:
                    assert await fails(session, 'run_scenario', steps=args)
                assert commands==['HELLO','STATUS']
                steps=[{'op':'touch','space':'gamepad','x':746,'y':479,'frames':2},
                       {'op':'step','frames':598},
                       {'op':'step','frames':1}]
                assert await fails(session,'run_scenario',steps=steps)
                steps=[{'op':'touch','space':'gamepad','x':746,'y':479,'frames':2},
                       {'op':'expect','field':'actions','value':99},{'op':'step','frames':4}]
                report=await call(session,'run_scenario',steps=steps)
                assert not report['passed'] and report['failed_step']==2 and report['restored']
                assert commands==['HELLO','STATUS','STATUS','PAUSE','TOUCH 319 239 2',
                                  'STATUS','STATS','RESUME']
                assert not any(s.startswith('STEP') for s in commands)
                assert (await call(session,'evidence'))['scenario']['failed_step']==2
                assert not (await call(session,'disconnect'))['connected']
    asyncio.run(run())


def test_interactive_disconnect_restores_pause():
    from test_link import peer, HELLO, STATE
    live=dict(STATE,paused=False)
    async def run():
        async with peer([HELLO,live,STATE,live]) as (port,commands):
            async with client('--forward',str(port),'--target','host','--build','contract-1','--control') as session:
                await call(session,'connect')
                assert (await call(session,'playback',action='pause'))['paused']
                assert (await call(session,'disconnect'))['restored']
                assert commands==['HELLO','STATUS','PAUSE','RESUME']
    asyncio.run(run())