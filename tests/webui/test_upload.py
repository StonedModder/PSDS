"""Upload tickets: mint, stream body, commit via preflight."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from webui.app import create_app
from webui.limits import MAX_OPEN_TICKETS, MAX_UPLOAD_BYTES


class UploadTicketTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        self.app = create_app(state_dir=self.state, data_dir=self.data)

    def tearDown(self):
        self.tmp.cleanup()

    def _auth(self):
        return {'Authorization': f'Bearer {self.app.token}'}

    def _json(self, method, path, payload=None, extra=None):
        headers = dict(self._auth())
        headers['Content-Type'] = 'application/json'
        if extra:
            headers.update(extra)
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def test_ticket_upload_commit_happy_path(self):
        status, _, body = self._json('POST', '/api/upload/ticket', {
            'alias': 'demo', 'suffix': '.3dsx', 'size': 64,
        })
        self.assertEqual(status, 200, body)
        ticket = json.loads(body)['ticket']
        self.assertEqual(len(ticket), 32)

        payload = b'3DSX' + bytes(60)
        status, _, body = self.app.handle(
            'PUT', f'/api/upload/{ticket}',
            {**self._auth(), 'Content-Length': str(len(payload))}, payload)
        self.assertEqual(status, 200, body)
        self.assertTrue(json.loads(body)['ok'])

        with mock.patch('webui.upload.inspect_game', return_value={
            'ok': True, 'format': '3DSX', 'verified': False,
        }) as inspect:
            status, _, body = self._json('POST', f'/api/upload/{ticket}/commit')
        self.assertEqual(status, 200, body)
        result = json.loads(body)
        self.assertTrue(result['ok'])
        self.assertEqual(result['format'], '3DSX')
        self.assertEqual(result['alias'], 'demo')
        inspect.assert_called_once()
        stored = self.data / 'games' / 'demo.3dsx'
        self.assertTrue(stored.is_file())
        self.assertEqual(stored.read_bytes(), payload)

    def test_commit_rejects_failed_preflight_and_leaves_no_library_file(self):
        status, _, body = self._json('POST', '/api/upload/ticket', {
            'alias': 'bad', 'suffix': '.cia', 'size': 8,
        })
        ticket = json.loads(body)['ticket']
        self.app.handle('PUT', f'/api/upload/{ticket}', self._auth(), b'notacia!')
        with mock.patch('webui.upload.inspect_game', return_value={
            'ok': False, 'verified': False, 'error': 'invalid image',
        }):
            status, _, body = self._json('POST', f'/api/upload/{ticket}/commit')
        self.assertEqual(status, 422)
        self.assertEqual(json.loads(body)['error'], 'invalid image')
        self.assertFalse((self.data / 'games' / 'bad.cia').exists())

    def test_ticket_cap_and_size_limit(self):
        for i in range(MAX_OPEN_TICKETS):
            status, _, body = self._json('POST', '/api/upload/ticket', {
                'alias': f'g{i}', 'suffix': '.3dsx', 'size': 1,
            })
            self.assertEqual(status, 200, body)
        status, _, body = self._json('POST', '/api/upload/ticket', {
            'alias': 'overflow', 'suffix': '.3dsx', 'size': 1,
        })
        self.assertEqual(status, 503)

        status, _, body = self._json('POST', '/api/upload/ticket', {
            'alias': 'huge', 'suffix': '.3ds', 'size': MAX_UPLOAD_BYTES + 1,
        })
        self.assertEqual(status, 413)

    def test_path_escape_alias_rejected(self):
        status, _, body = self._json('POST', '/api/upload/ticket', {
            'alias': '../x', 'suffix': '.3dsx', 'size': 1,
        })
        self.assertEqual(status, 400)


if __name__ == '__main__':
    unittest.main()
