"""The /api/console proxy: exact argv to the payload client, strict validation.

Every test here runs tests/fake_payload.py — never the live console.
"""
import json
import tempfile
import unittest
from pathlib import Path

from webui.app import create_app
from webui.console import ConsoleProxy

ROOT = Path(__file__).resolve().parents[2]
FAKE = ROOT / 'tests' / 'fake_payload.py'

REQUEST = '/data/homebrew/PPSA12345/devloop-shot'
FOLDER = '/data/homebrew/PPSA12345/baseq3/screenshots'


class ConsoleProxyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        self.argv_log = self.root / 'argv.log'
        self.mode = 'ok'
        self.app = create_app(
            state_dir=self.state, data_dir=self.data,
            console=ConsoleProxy(script=FAKE, env={
                'PSDS_FAKE_PAYLOAD_LOG': str(self.argv_log),
            }))

    def tearDown(self):
        self.tmp.cleanup()

    def _auth(self):
        return {'Authorization': f'Bearer {self.app.token}'}

    def _json(self, method, path, payload=None):
        headers = {**self._auth(), 'Content-Type': 'application/json'}
        body = b'' if payload is None else json.dumps(payload).encode('utf-8')
        return self.app.handle(method, path, headers, body)

    def _sent(self):
        if not self.argv_log.is_file():
            return []
        lines = self.argv_log.read_text(encoding='utf-8').splitlines()
        return [json.loads(line) for line in lines]

    def _tails(self):
        """What the proxy sent after [python, script]."""
        return [argv[2:] for argv in self._sent()]

    def test_status_uses_ping(self):
        status, headers, body = self.app.handle('GET', '/api/console', self._auth(), b'')
        self.assertEqual(status, 200, body)
        reply = json.loads(body)
        self.assertTrue(reply['ok'])
        self.assertEqual(reply['command'], 'status')
        self.assertTrue(reply['answer'].startswith('ok ps5loop 1 pid=4242'))
        self.assertEqual(self._tails(), [['ping']])
        # argv lists all the way down: the client is invoked as [python, script, ...].
        sent = self._sent()[0]
        self.assertEqual(sent[1], str(FAKE))
        self.assertEqual(sent[2:], ['ping'])

    def test_launch_kill_fixmode_exact_argv(self):
        status, _, body = self._json('POST', '/api/console/launch', {'title_id': 'PPSA12345'})
        self.assertEqual(status, 200, body)
        self.assertIn('ok launch PPSA12345', json.loads(body)['answer'])

        status, _, body = self._json('POST', '/api/console/kill', {})
        self.assertEqual(status, 200, body)
        self.assertIn('ok kill result=', json.loads(body)['answer'])

        status, _, body = self._json('POST', '/api/console/fixmode', {'title_id': 'PPSA99303'})
        self.assertEqual(status, 200, body)
        self.assertIn('ok fixmode PPSA99303', json.loads(body)['answer'])

        self.assertEqual(self._tails(), [
            ['raw', 'launch', 'PPSA12345'],
            ['raw', 'kill'],
            ['raw', 'fixmode', 'PPSA99303'],
        ])

    def test_grab_returns_png_bytes(self):
        status, headers, body = self._json('POST', '/api/console/grab', {
            'request': REQUEST, 'folder': FOLDER})
        self.assertEqual(status, 200, body)
        self.assertEqual(headers['Content-Type'], 'image/png')
        self.assertTrue(body.startswith(b'\x89PNG'), body[:16])
        self.assertIn('ok file size=', headers['X-PSDS-Console-Answer'])
        self.assertEqual(self._tails(), [['raw', 'grab', REQUEST, FOLDER]])

    def test_bad_title_ids_never_start_a_process(self):
        for bad in ('', 'x' * 33, 'PPSA; rm -rf /', 'PPSA 12', 'a/b', 'PPSA$(id)', '\n',
                    'PPSA_1', 123, None, 'PPSA#1'):
            with self.subTest(title=bad):
                for path in ('/api/console/launch', '/api/console/fixmode'):
                    status, _, body = self._json('POST', path, {'title_id': bad})
                    self.assertEqual(status, 400, body)
        self.assertEqual(self._sent(), [])

    def test_bad_request_paths_never_start_a_process(self):
        cases = [
            {'request': '/user/av_contents/photo/x', 'folder': FOLDER},
            {'request': '/data/homebrew/PPSA12345/../etc/passwd', 'folder': FOLDER},
            {'request': '/data/homebrew/PPSA12345//devloop-shot', 'folder': FOLDER},
            {'request': '/data/homebrew//devloop-shot', 'folder': FOLDER},
            {'request': '/data/homebrew/PPSA12345/devloop-shot/', 'folder': FOLDER},
            {'request': 'data/homebrew/PPSA12345/x', 'folder': FOLDER},
            {'request': '/data/homebrew/PPSA12345/dev loop', 'folder': FOLDER},
            {'request': '/data/homebrew/PPSA12345/dev\nshot', 'folder': FOLDER},
            {'request': REQUEST, 'folder': '/data/monMMO/screenshots'},
            {'request': REQUEST, 'folder': FOLDER + '/' + 'a' * 65},
            {'request': REQUEST},                      # missing folder
            {'request': REQUEST, 'folder': FOLDER, 'extra': 1},
            'not a dict',
        ]
        for body in cases:
            with self.subTest(body=body):
                raw = body if isinstance(body, bytes) else json.dumps(body).encode('utf-8')
                status, _, out = self.app.handle(
                    'POST', '/api/console/grab',
                    {**self._auth(), 'Content-Type': 'application/json'}, raw)
                self.assertEqual(status, 400, out)
        # Different title ids on the two paths: one request file, another title's folder.
        status, _, out = self._json('POST', '/api/console/grab', {
            'request': '/data/homebrew/AAAA1/devloop-shot', 'folder': '/data/homebrew/BBBB2/shots'})
        self.assertEqual(status, 400, out)
        self.assertEqual(self._sent(), [])

    def test_kill_rejects_any_argument(self):
        status, _, body = self._json('POST', '/api/console/kill', {'title_id': 'PPSA1'})
        self.assertEqual(status, 400, body)
        self.assertEqual(self._sent(), [])

    def test_console_failure_is_502_not_500(self):
        app = create_app(
            state_dir=self.state, data_dir=self.data,
            console=ConsoleProxy(script=self.root / 'gone.py'))
        status, _, body = app.handle('GET', '/api/console',
                                     {'Authorization': f'Bearer {app.token}'}, b'')
        self.assertEqual(status, 502, body)
        self.assertFalse(json.loads(body)['ok'])

    def test_requires_bearer(self):
        status, _, _ = self.app.handle('GET', '/api/console', {}, b'')
        self.assertEqual(status, 401)
        self.assertEqual(self._sent(), [])


if __name__ == '__main__':
    unittest.main()
