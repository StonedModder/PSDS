"""Recomp job control, live log stream, and post-build source cleanup."""
import json
import tempfile
import threading
import time
import unittest
from pathlib import Path
from webui.app import create_app


class JobTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        # Seed a committed game file for jobs.
        games = self.data / 'games'
        games.mkdir(parents=True)
        (games / 'demo.3dsx').write_bytes(b'3DSX' + bytes(60))
        self.app = create_app(state_dir=self.state, data_dir=self.data)

    def tearDown(self):
        self.tmp.cleanup()

    def _auth(self):
        return {'Authorization': f'Bearer {self.app.token}'}

    def _json(self, method, path, payload=None):
        headers = {**self._auth(), 'Content-Type': 'application/json'}
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def test_job_runs_streams_log_and_allows_cleanup_after_verified(self):
        # Inject a fast deterministic runner.
        def runner(job):
            job.append_log('prepare')
            job.append_log('recomp')
            job.mark_verified()
            job.append_log('done')

        self.app.jobs.set_runner(runner)
        status, _, body = self._json('POST', '/api/jobs', {'alias': 'demo'})
        self.assertEqual(status, 200, body)
        job_id = json.loads(body)['id']

        # Wait briefly for the background runner.
        deadline = time.time() + 2
        while time.time() < deadline:
            status, _, body = self.app.handle('GET', f'/api/jobs/{job_id}', self._auth(), b'')
            info = json.loads(body)
            if info.get('state') == 'verified':
                break
            time.sleep(0.01)
        self.assertEqual(info['state'], 'verified')
        self.assertTrue(info['verified'])

        status, _, body = self.app.handle(
            'GET', f'/api/jobs/{job_id}/log?offset=0', self._auth(), b'')
        self.assertEqual(status, 200)
        log = json.loads(body)
        self.assertEqual(log['lines'], ['prepare', 'recomp', 'done'])
        self.assertEqual(log['next_offset'], 3)
        self.assertTrue(log['eof'])

        # Source cleanup only after verified.
        status, _, body = self._json('POST', f'/api/jobs/{job_id}/cleanup')
        self.assertEqual(status, 200, body)
        self.assertTrue(json.loads(body)['cleaned'])
        self.assertFalse((self.data / 'games' / 'demo.3dsx').exists())

    def test_cleanup_refused_before_verified(self):
        def runner(job):
            job.append_log('working')
            time.sleep(0.2)
            job.mark_failed('boom')

        self.app.jobs.set_runner(runner)
        status, _, body = self._json('POST', '/api/jobs', {'alias': 'demo'})
        job_id = json.loads(body)['id']
        status, _, body = self._json('POST', f'/api/jobs/{job_id}/cleanup')
        self.assertEqual(status, 409)
        self.assertTrue((self.data / 'games' / 'demo.3dsx').exists())

    def test_cancel_stops_running_job(self):
        gate = threading.Event()

        def runner(job):
            job.append_log('start')
            gate.wait(timeout=2)
            if job.cancelled:
                job.mark_failed('cancelled')
            else:
                job.mark_verified()

        self.app.jobs.set_runner(runner)
        status, _, body = self._json('POST', '/api/jobs', {'alias': 'demo'})
        job_id = json.loads(body)['id']
        time.sleep(0.05)
        status, _, body = self._json('POST', f'/api/jobs/{job_id}/cancel')
        self.assertEqual(status, 200)
        gate.set()
        deadline = time.time() + 2
        while time.time() < deadline:
            status, _, body = self.app.handle('GET', f'/api/jobs/{job_id}', self._auth(), b'')
            if json.loads(body)['state'] in ('failed', 'verified'):
                break
            time.sleep(0.01)
        self.assertEqual(json.loads(body)['state'], 'failed')

    def test_missing_game_rejected(self):
        status, _, body = self._json('POST', '/api/jobs', {'alias': 'missing'})
        self.assertEqual(status, 404)


if __name__ == '__main__':
    unittest.main()
