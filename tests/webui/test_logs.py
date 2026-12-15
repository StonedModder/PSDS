"""Log ring and GET /api/logs tail."""
import json
import tempfile
import unittest
from pathlib import Path

from webui.app import create_app


class LogTailTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def _auth(self, app):
        return {'Authorization': f'Bearer {app.token}'}

    def test_log_tail_returns_recent_lines_only(self):
        app = create_app(state_dir=self.state, data_dir=self.data)
        for i in range(5):
            app.record_log(f'line-{i}')
        status, _, body = app.handle('GET', '/api/logs?tail=3', self._auth(app), b'')
        self.assertEqual(status, 200)
        payload = json.loads(body)
        self.assertEqual(payload['lines'], ['line-2', 'line-3', 'line-4'])
        self.assertGreaterEqual(payload['total'], 5)
        self.assertTrue(all(payload['lines'][i].endswith(f'-{i + 2}') for i in range(3)))

    def test_log_tail_rejects_oversized_tail(self):
        app = create_app(state_dir=self.state, data_dir=self.data)
        status, _, body = app.handle('GET', '/api/logs?tail=999999', self._auth(app), b'')
        self.assertEqual(status, 400)
        self.assertIn(b'invalid', body)


if __name__ == '__main__':
    unittest.main()
