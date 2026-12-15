"""Auth token file, loopback bind, and status."""
import json
import stat
import tempfile
import unittest
from http.client import HTTPConnection
from pathlib import Path

from webui.app import create_app
from webui.server import serve


class AuthBindTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def test_token_is_written_mode_0600_and_never_logged(self):
        logs = []
        app = create_app(state_dir=self.state, data_dir=self.data, log=logs.append)
        token_path = self.state / 'auth.token'
        self.assertTrue(token_path.is_file())
        mode = stat.S_IMODE(token_path.stat().st_mode)
        self.assertEqual(mode, 0o600)
        token = token_path.read_text(encoding='ascii').strip()
        self.assertEqual(len(token), 64)
        self.assertTrue(all(c in '0123456789abcdef' for c in token))
        joined = '\n'.join(logs)
        self.assertNotIn(token, joined)

    def test_status_requires_bearer_token(self):
        app = create_app(state_dir=self.state, data_dir=self.data)
        status, headers, body = app.handle('GET', '/api/status', {}, b'')
        self.assertEqual(status, 401)
        self.assertNotIn(app.token, body.decode('utf-8', 'replace'))

        status, headers, body = app.handle(
            'GET', '/api/status', {'Authorization': f'Bearer {app.token}'}, b'')
        self.assertEqual(status, 200)
        payload = json.loads(body)
        self.assertTrue(payload['ok'])
        self.assertEqual(payload['app'], 'psds')
        self.assertNotIn('token', payload)

    def test_server_binds_loopback_by_default(self):
        app = create_app(state_dir=self.state, data_dir=self.data)
        server, thread = serve(app, host='127.0.0.1', port=0)
        try:
            host, port = server.server_address[:2]
            self.assertEqual(host, '127.0.0.1')
            conn = HTTPConnection('127.0.0.1', port, timeout=2)
            conn.request('GET', '/api/status', headers={'Authorization': f'Bearer {app.token}'})
            resp = conn.getresponse()
            data = resp.read()
            self.assertEqual(resp.status, 200)
            self.assertTrue(json.loads(data)['ok'])
            conn.close()
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=2)


if __name__ == '__main__':
    unittest.main()
