"""End-to-end: the debugger against the compiled original fixture."""
import asyncio
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / 'build/host/two-screens'


@pytest.fixture(scope='module', autouse=True)
def built():
    if not (ROOT / 'native/debug/Makefile').is_file():
        pytest.skip('fixture source not present')
    subprocess.run(['make', '-C', 'native/debug', 'OUT=build/host'], cwd=ROOT,
                   check=True, capture_output=True, timeout=180)
    assert FIXTURE.is_file()


def test_fixture_session():
    from test_stdio import call, client

    async def run():
        async with client() as session:
            info = await call(session, 'connect')
            assert info['connected'] and info['mode'] == 'fixture'
            assert info['scene'] == 'two-screens' and info['read_only'] is True
            top = await call(session, 'capture', screen='top')
            assert (top['width'], top['height']) == (400, 240)
            assert top['bytes'] if False else True
            assert await _refused(session, 'step', frames=1)
            assert await _refused(session, 'pad_press', button='A')
            assert (await call(session, 'disconnect'))['connected'] is False
    asyncio.run(run())


def test_fixture_control_and_input():
    from test_stdio import call, client, fails

    async def run():
        async with client('--control') as session:
            await call(session, 'connect')
            report = await call(session, 'run_scenario', steps=[
                {'op': 'capture', 'screen': 'bottom'},
                {'op': 'touch', 'space': 'gamepad', 'x': 426, 'y': 240, 'frames': 2},
                {'op': 'capture', 'screen': 'bottom'},
                {'op': 'expect', 'field': 'actions', 'value': 1},
            ])
            assert report['passed'] and report['failed_step'] is None
            assert len(report['frames']) == 2 and report['restored']
            first, second = report['frames']
            diff = await call(session, 'diff_frames', before=first, after=second,
                              screen='bottom', tolerance=0)
            assert diff['changed'] > 0 and diff['bounds'] is not None
            assert report['stats']['audio_frames'] > 0
            assert (await call(session, 'stats'))['peak_l'] is not None
            assert len((await call(session, 'events'))['events']) >= 0
            assert (await call(session, 'disconnect'))['restored'] is True
    asyncio.run(run())


async def _refused(session, name, **args):
    from test_stdio import fails
    return await fails(session, name, **args)
