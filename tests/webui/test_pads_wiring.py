"""The /api/pads flow proven against the pad/ pairing library.

The web UI pair flow is the pad library's challenge/confirm: codes come from
pad.pairing, tokens are per-app HMACs derived from each pad's own device secret
(pad.transport.issue_token), and they are remembered in a pad.registry store.
No global secret exists anywhere in this chain.
"""
import json
import tempfile
import unittest
from pathlib import Path

from pad.errors import Status
from pad.registry import registry_open
from pad.session import session_open
from pad.transport import FakePad, FakeTransport

from webui.app import create_app
from webui.pads import APP_ID


class PadWiringTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        self.transport = FakeTransport()
        self.app = create_app(state_dir=self.state, data_dir=self.data,
                              pad_transport=self.transport)

    def tearDown(self):
        self.tmp.cleanup()

    def _auth(self):
        return {'Authorization': f'Bearer {self.app.token}'}

    def _json(self, method, path, payload=None):
        headers = {**self._auth(), 'Content-Type': 'application/json'}
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def _pair(self, name='LabPad', pad_id=None):
        status, _, body = self._json('POST', '/api/pads/pair/start',
                                     {} if pad_id is None else {'pad_id': pad_id})
        self.assertEqual(status, 200, body)
        code = json.loads(body)['code']
        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': code, 'name': name})
        self.assertEqual(status, 200, body)
        return json.loads(body)

    def test_announced_pad_is_challenged_and_paired(self):
        pad = FakePad(pad_id='gamepad-01', name='Attic GamePad')
        self.transport.pads.append(pad)

        status, _, body = self._json('POST', '/api/pads/pair/start', {'pad_id': 'gamepad-01'})
        self.assertEqual(status, 200, body)
        code = json.loads(body)['code']
        self.assertRegex(code, r'^\d{6}$')

        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': '000000' if code != '000000' else '111111',
                                      'name': 'Attic GamePad'})
        self.assertEqual(status, 403, body)

        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': code, 'name': 'Attic GamePad'})
        self.assertEqual(status, 200, body)
        entry = json.loads(body)
        self.assertEqual(entry['id'], 'gamepad-01')
        self.assertEqual(pad.name, 'Attic GamePad')

        # The token is the pad library's: remembered per app, HMAC-derived from
        # this pad's device secret, and good for a real pad session.
        token = self.app.pads.token('gamepad-01')
        self.assertRegex(token, r'^[0-9a-f]{64}$')
        self.assertTrue(self.transport.verify_token(APP_ID, pad, token))
        status, session = session_open(self.app.pads.registry, 'gamepad-01', None)
        self.assertEqual(status, Status.OK)
        self.assertIs(session.pad, pad)

    def test_token_is_per_app_and_per_device(self):
        pad_a = FakePad(pad_id='pad-a')
        pad_b = FakePad(pad_id='pad-b')
        self.transport.pads.extend([pad_a, pad_b])
        entry_a = self._pair('A', 'pad-a')
        entry_b = self._pair('B', 'pad-b')
        token_a = self.app.pads.token(entry_a['id'])
        token_b = self.app.pads.token(entry_b['id'])

        # Different pad, different device secret, different token.
        self.assertNotEqual(token_a, token_b)
        # Same pad, different app: the webui token proves nothing elsewhere.
        other = FakeTransport(pads=[FakePad(pad_id='pad-a', device_secret=pad_a.device_secret)])
        status, other_reg = registry_open('someone-else', None, transport=other)
        self.assertEqual(status, Status.OK)
        status, foreign = session_open(other_reg, 'pad-a', token_a)
        self.assertEqual(status, Status.DENIED)
        # And no same-token repeats across pads either.
        self.assertNotEqual(token_a, other.issue_token('someone-else', other.pads[0], '000000'))

    def test_confirm_expiry_and_replay(self):
        self.transport.now_ms = 1_000_000
        status, _, body = self._json('POST', '/api/pads/pair/start')
        code = json.loads(body)['code']
        self.transport.now_ms += 120_001
        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': code, 'name': 'LatePad'})
        self.assertEqual(status, 410, body)

        status, _, body = self._json('POST', '/api/pads/pair/start')
        code = json.loads(body)['code']
        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': code, 'name': 'OncePad'})
        self.assertEqual(status, 200, body)
        # A consumed challenge cannot be spent twice.
        status, _, body = self._json('POST', '/api/pads/pair/confirm',
                                     {'code': code, 'name': 'TwicePad'})
        self.assertEqual(status, 410, body)

    def test_registry_persists_tokens_and_names(self):
        entry = self._pair('ShelfPad')
        # A fresh app over the same state dir sees the token and the name.
        second = create_app(state_dir=self.state, data_dir=self.data,
                            pad_transport=self.transport)
        self.assertEqual(second.pads.token(entry['id']), self.app.pads.token(entry['id']))
        status, _, body = second.handle('GET', '/api/pads',
                                        {'Authorization': f'Bearer {second.token}'}, b'')
        self.assertEqual(json.loads(body)['pads'][0]['name'], 'ShelfPad')
        # Forgetting removes the remembered token from the store.
        status, _, _ = self._json('DELETE', f"/api/pads/{entry['id']}")
        self.assertEqual(status, 200)
        self.assertIsNone(self.app.pads.token(entry['id']))


if __name__ == '__main__':
    unittest.main()
