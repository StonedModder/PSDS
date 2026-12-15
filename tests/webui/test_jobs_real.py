"""Real job pipeline: builder invocation, streamed logs, cancel, verify gate.

Every test drives the pipeline with a tiny fake builder script (a plain local
Python process that speaks the builder CLI's contract: log lines on stdout plus
one JSON result line). One test runs the real ``builder.cli`` over a synthetic
homebrew image to prove the shipped pipeline is wired to the actual builder.
No console is involved anywhere.
"""
import hashlib
import json
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from webui.app import create_app
from webui.jobs import JobManager

# Mirrors the builder CLI contract: print log lines, then one JSON result line.
FAKE_BUILDER = r'''
import os, subprocess, sys, time
scenario = sys.argv[1]
def log(line):
    print(line, flush=True)
if scenario == "success":
    log("prepare: ok")
    log("recomp: ok")
    log('{"ok": true, "verified": true, "format": "3DSX"}')
elif scenario == "unverified":
    log("prepare: ok")
    log('{"ok": true, "verified": false, "format": "3DSX"}')
elif scenario == "reject":
    log('{"ok": false, "verified": false, "error": "invalid image"}')
    raise SystemExit(2)
elif scenario == "crash":
    log("no result here")
    raise SystemExit(3)
elif scenario == "slow":
    log("prepare: ok")
    # Same process group: dies with the group if cancel reaches it.
    subprocess.Popen([sys.executable, "-c",
        "import os, pathlib, time; time.sleep(1.5); "
        "pathlib.Path(os.environ['FAKE_MARKER']).write_text('alive')"])
    time.sleep(60)
    log("too late")
'''


def homebrew(code=4, ro=0, data=8, bss=8, counts=(0,) * 6):
    """Tiny valid 3DSX image (same fixture builder/preflight accepts)."""
    segments = max(0, code + ro + data - bss + 4 * sum(counts))
    return (struct.pack("<4sHH6I", b"3DSX", 32, 8, 0, 0, code, ro, data, bss) +
            struct.pack("<6I", *counts) + bytes(segments))


class JobPipelineTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        games = self.data / 'games'
        games.mkdir(parents=True)
        (games / 'demo.3dsx').write_bytes(b'3DSX' + bytes(60))
        self.script = self.root / 'fake_builder.py'
        self.script.write_text(FAKE_BUILDER)
        self.app = create_app(state_dir=self.state, data_dir=self.data)

    def _builder_cmd(self, scenario):
        return [sys.executable, str(self.script), scenario]

    def _use(self, scenario):
        self.app.jobs.builder_cmd = self._builder_cmd(scenario)

    def _auth(self):
        return {'Authorization': f'Bearer {self.app.token}'}

    def _json(self, method, path, payload=None):
        headers = {**self._auth(), 'Content-Type': 'application/json'}
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def _start(self, payload):
        status, _, body = self._json('POST', '/api/jobs', payload)
        self.assertEqual(status, 200, body)
        return json.loads(body)['id']

    def _wait(self, job_id, states, timeout=5):
        deadline = time.time() + timeout
        info = {}
        while time.time() < deadline:
            status, _, body = self.app.handle('GET', f'/api/jobs/{job_id}', self._auth(), b'')
            self.assertEqual(status, 200)
            info = json.loads(body)
            if info.get('state') in states:
                return info
            time.sleep(0.02)
        self.fail(f'job stuck in {info.get("state")!r}, wanted {states}')

    def _log(self, job_id, offset=0):
        status, _, body = self.app.handle(
            'GET', f'/api/jobs/{job_id}/log?offset={offset}', self._auth(), b'')
        self.assertEqual(status, 200, body)
        return json.loads(body)

    def test_success_streams_builder_log_and_verifies(self):
        self._use('success')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'verified')
        self.assertTrue(info['verified'])
        self.assertIsNone(info['error'])
        log = self._log(job_id)
        self.assertEqual(log['lines'][0], 'builder: start')
        self.assertIn('prepare: ok', log['lines'])
        self.assertIn('recomp: ok', log['lines'])
        self.assertEqual(log['lines'][-1], 'builder: exit 0')
        self.assertTrue(log['eof'])
        self.assertEqual(log['next_offset'], len(log['lines']))
        # Cleanup stays gated on the verified build.
        status, _, body = self._json('POST', f'/api/jobs/{job_id}/cleanup')
        self.assertEqual(status, 200, body)
        self.assertFalse((self.data / 'games' / 'demo.3dsx').exists())

    def test_verified_only_when_preflight_reports_verified_image(self):
        # ok but NOT verified: the job must never become verified.
        self._use('unverified')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'failed')
        self.assertFalse(info['verified'])
        self.assertEqual(info['error'], 'build failed')
        self.assertTrue(self._log(job_id)['eof'])

    def test_preflight_rejection_becomes_job_failure(self):
        self._use('reject')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'failed')
        self.assertFalse(info['verified'])
        self.assertEqual(info['error'], 'invalid image')
        status, _, _ = self._json('POST', f'/api/jobs/{job_id}/cleanup')
        self.assertEqual(status, 409)

    def test_builder_crash_without_result_fails(self):
        self._use('crash')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'failed')
        self.assertEqual(info['error'], 'no builder result')

    def test_cancel_kills_process_group_and_keeps_partial_log(self):
        marker = self.root / 'survivor.marker'
        import os
        os.environ['FAKE_MARKER'] = str(marker)
        self.addCleanup(os.environ.pop, 'FAKE_MARKER', None)
        self._use('slow')
        job_id = self._start({'alias': 'demo'})
        # Wait until the builder has actually logged before cancelling.
        deadline = time.time() + 5
        while time.time() < deadline:
            if 'prepare: ok' in self._log(job_id)['lines']:
                break
            time.sleep(0.02)
        else:
            self.fail('builder never started logging')
        status, _, body = self._json('POST', f'/api/jobs/{job_id}/cancel')
        self.assertEqual(status, 200, body)
        self.assertTrue(json.loads(body)['cancelled'])
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'failed')
        self.assertEqual(info['error'], 'cancelled')
        # Partial log is preserved after the kill.
        lines = self._log(job_id)['lines']
        self.assertIn('builder: start', lines)
        self.assertIn('prepare: ok', lines)
        self.assertTrue(self._log(job_id)['eof'])
        # The process group died: the same-group child never wrote its marker.
        time.sleep(2.0)
        self.assertFalse(marker.exists(), 'process group survived cancel')

    def test_supplied_game_folder(self):
        self._use('success')
        folder = self.root / 'my dumps'
        folder.mkdir()
        (folder / 'other.3ds').write_bytes(b'x' * 64)
        job_id = self._start({'alias': 'other', 'root': str(folder)})
        info = self._wait(job_id, ('verified', 'failed'))
        self.assertEqual(info['state'], 'verified')
        self.assertTrue((folder / 'other.3ds').exists())

    def test_bad_game_folder_rejected(self):
        self._use('success')
        status, _, body = self._json('POST', '/api/jobs', {'alias': 'demo', 'root': 42})
        self.assertEqual(status, 400, body)
        status, _, body = self._json('POST', '/api/jobs',
                                     {'alias': 'demo', 'root': str(self.root / 'absent')})
        self.assertEqual(status, 404, body)

    def test_real_builder_rejects_bad_image_and_accepts_verified_image(self):
        # The default builder command runs builder.cli (preflight) for real.
        self.assertEqual(self.app.jobs.builder_cmd, JobManager(self.data).builder_cmd)
        games = self.data / 'games'
        (games / 'demo.3dsx').write_bytes(b'not an image')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'), timeout=30)
        self.assertEqual(info['state'], 'failed')
        self.assertFalse(info['verified'])
        self.assertEqual(info['error'], 'invalid image')
        # The standalone CLI gives the same outcome on the same inputs.
        run = subprocess.run([sys.executable, '-m', 'builder.cli', '--root', str(games),
                              '--alias', 'demo', '--verify'],
                             capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 2)
        self.assertEqual(json.loads(run.stdout)['error'], info['error'])

        # Same pipeline, valid homebrew image + digest sidecar -> verified.
        (games / 'demo.3dsx').write_bytes(homebrew())
        digest = hashlib.sha256(homebrew()).hexdigest()
        (games / 'demo.3dsx.sha256').write_text(digest + '\n')
        job_id = self._start({'alias': 'demo'})
        info = self._wait(job_id, ('verified', 'failed'), timeout=30)
        self.assertEqual(info['state'], 'verified', info)
        self.assertTrue(info['verified'])
        self.assertIn('"format": "3DSX"', ' '.join(self._log(job_id)['lines']))
        run = subprocess.run([sys.executable, '-m', 'builder.cli', '--root', str(games),
                              '--alias', 'demo', '--verify'],
                             capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 0)
        self.assertEqual(json.loads(run.stdout),
                         {'ok': True, 'format': '3DSX', 'verified': True})
        self.assertTrue(info['verified'])  # UI outcome matches the CLI outcome

    def test_compat_report_route(self):
        record = {
            'program': '0004000000055D00', 'region': 'USA', 'revision': 'Rev 2',
            'update': 'none', 'addons': 'none', 'mods': 'none', 'runtime': 'v0.1',
            'renderer': 'default', 'gamepad_mode': 'none', 'setup': 'PS5',
            'results': {'Build': 'Boots', 'Boot': 'Boots', 'Play': 'Untested',
                        'Save / reload': 'Untested', 'GamePad': 'Untested'},
        }
        status, _, body = self._json('POST', '/api/compat/report', {'records': [record]})
        self.assertEqual(status, 200, body)
        table = json.loads(body)['table']
        self.assertIn('| Case | Build | Boot | Play | Save / reload | GamePad | Evidence |', table)
        self.assertIn('## PS5', table)
        bad = dict(record, results=dict(record['results'], Play='Almost playable'))
        status, _, body = self._json('POST', '/api/compat/report', {'records': [bad]})
        self.assertEqual(status, 400, body)


if __name__ == '__main__':
    unittest.main()
