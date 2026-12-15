"""Exercise malformed peers over real loopback streams, never a console."""
import asyncio
from contextlib import asynccontextmanager
import json
from pathlib import Path

import pytest

HELLO = dict(ok=True, protocol=1, target='host', app='ps5-3ds', build='contract-1',scene='two-screens')
STATE = dict(ok=True,frame=3,paused=True,actions=0,button=None,touch=None)


@asynccontextmanager
async def peer(replies):
    commands=[]
    async def handle(reader, writer):
        try:
            for response in replies:
                line = await reader.readline()
                if not line:
                    break
                commands.append(line.decode().strip())
                if response is None:
                    await reader.read()
                    break
                if isinstance(response,dict):
                    response = json.dumps(response).encode()+b'\n'
                writer.write(response)
                await writer.drain()
        finally:
            writer.close()
            await writer.wait_closed()
    async with await asyncio.start_server(handle,'127.0.0.1',0) as server:
        yield server.sockets[0].getsockname()[1],commands


def test_session():
    assert Path('debugger/link.py').exists(), 'Missing native connection'
    from debugger.link import Link
    async def run():
        async with peer([HELLO,STATE,dict(ok=False,error='busy'),STATE]) as (port,commands):
            link=Link(port, 'contract-1','host')
            info=await link.connect()
            assert info['build']=='contract-1' and info['mode']=='forward'
            assert (await link.request('STATUS'))['frame']==3
            with pytest.raises(ValueError,match='busy'):
                await link.request('STEP 5')
            assert (await link.request('STATUS'))['paused']
            await link.close()
            assert commands==['HELLO','STATUS','STEP 5','STATUS']
    asyncio.run(run())


@pytest.mark.parametrize('reply', [dict(HELLO,target='ps5'),dict(HELLO,build='wrong'),
    dict(HELLO,protocol=True), dict(HELLO, private='sensitive'), b'x'*4096+b'\n',
    b'{"ok":true,"ok":false}\n', b'\x00\xff\n',b'{}',None])
def test_refuse_bad_handshake(reply):
    from debugger.link import Link
    async def run():
        async with peer([reply]) as (port,commands):
            link=Link(port,'contract-1','host',timeout=0.15)
            with pytest.raises(ValueError) as exc:
                await link.connect()
            assert 'sensitive' not in str(exc.value)
            assert not link.connected and link.last_error and commands==['HELLO']
    asyncio.run(run())


@pytest.mark.parametrize(('cmd','response'),[
 ('CAPTURE',b'{"ok":true,"frame":4,"bytes":518400}\ntruncated'),
 ('CAPTURE',dict(ok=True,frame=3,bytes=0)),('STATUS',dict(STATE,frame=2)),
 ('STATUS',dict(STATE,touch=[1,2])),('STEP 3',dict(STATE,frame=4)),
 ('STATUS',dict(STATE,frame=False)),('EVENTS',dict(ok=True,events=[dict(frame=1,code='/home/me')])),
 ('STATS',dict(ok=True,frame=3)),('STATUS',None)])
def test_lost_session(cmd,response):
    from debugger.link import Link
    async def run():
        async with peer([HELLO,STATE,response]) as (port,commands):
            link=Link(port,'contract-1','host',timeout=0.15)
            await link.connect()
            await link.request('STATUS')
            with pytest.raises(ValueError):
                await link.request(cmd)
            assert not link.connected and link.last_error
            assert commands==['HELLO','STATUS',cmd]
    asyncio.run(run())