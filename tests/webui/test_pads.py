"""Paired-pad management endpoints (no console required)."""
import json
import tempfile
import unittest
from pathlib import Path

from webui.app import create_app
from webui.limits import MAX_PADS


class PadTests(unittest.TestCase):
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

    def _json(self, method, path, payload=None):
        headers = {**self._auth(), 'Content-Type': 'application/json'}
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def test_pair_list_and_remove(self):
        status, _, body = self._json('POST', '/api/pads/pair/start')
        self.assertEqual(status, 200, body)
        code = json.loads(body)['code']
        self.assertEqual(len(code), 6)
        self.assertTrue(code.isdigit())

        status, _, body = self._json('POST', '/api/pads/pair/confirm', {
            'code': code, 'name': 'GamePad-1',
        })
        self.assertEqual(status, 200, body)
        pad = json.loads(body)
        self.assertTrue(pad['ok'])
        pad_id = pad['id']

        status, _, body = self.app.handle('GET', '/api/pads', self._auth(), b'')
        self.assertEqual(status, 200)
        listing = json.loads(body)
        self.assertEqual(len(listing['pads']), 1)
        self.assertEqual(listing['pads'][0]['id'], pad_id)
        self.assertEqual(listing['pads'][0]['name'], 'GamePad-1')

        status, _, body = self.app.handle(
            'DELETE', f'/api/pads/{pad_id}', self._auth(), b'')
        self.assertEqual(status, 200)
        status, _, body = self.app.handle('GET', '/api/pads', self._auth(), b'')
        self.assertEqual(json.loads(body)['pads'], [])

    def test_wrong_code_and_cap(self):
        status, _, body = self._json('POST', '/api/pads/pair/start')
        code = json.loads(body)['code']
        status, _, body = self._json('POST', '/api/pads/pair/confirm', {
            'code': '000000' if code != '000000' else '111111',
            'name': 'x',
        })
        self.assertEqual(status, 403)

        for i in range(MAX_PADS):
            status, _, body = self._json('POST', '/api/pads/pair/start')
            c = json.loads(body)['code']
            status, _, body = self._json('POST', '/api/pads/pair/confirm', {
                'code': c, 'name': f'pad-{i}',
            })
            self.assertEqual(status, 200, body)
        status, _, body = self._json('POST', '/api/pads/pair/start')
        self.assertEqual(status, 503)


if __name__ == '__main__':
    unittest.main()
