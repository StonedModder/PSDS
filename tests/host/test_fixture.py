import json
from pathlib import Path
import subprocess
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[2]


class Fixture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.binary = Path(directory.name) / 'two-screens'
        subprocess.run(['make', '-C', 'native/debug', 'OUT=' + directory.name],
                       cwd=ROOT, check=True)

    def session(self, data):
        result = subprocess.run([self.binary], input=data, capture_output=True,
                                timeout=10, check=True)
        self.assertEqual(result.stderr, b'')
        return result.stdout

    def replies(self, *commands):
        raw = self.session(b''.join(c.encode() + b'\n' for c in commands))
        lines = raw.splitlines(keepends=True)
        self.assertEqual(len(lines), len(commands))
        for line in lines:
            self.assertTrue(line.endswith(b'\n') and len(line) <= 4096)
        return list(map(json.loads, lines))

    def test_identity(self):
        hello, = self.replies('HELLO')
        self.assertRegex(hello.pop('build'), r'^[a-zA-Z0-9._-]{1,64}$')
        self.assertEqual(hello, dict(ok=True, protocol=1, target='host',
                                     app='ps5-3ds', scene='two-screens'))

    def state(self, frame, actions=0):
        return dict(ok=True, paused=True, frame=frame, actions=actions,
                    button=None, touch=None)

    def test_steps(self):
        self.assertEqual(self.replies('STATUS', 'STEP 1', 'STEP 600', 'STATUS'),
                         [self.state(i) for i in (0, 1, 601, 601)])

    def test_boundaries(self):
        buttons = 'A B X Y L R START SELECT UP DOWN LEFT RIGHT'.split()
        commands = [f'PRESS {key} 120' for key in buttons]
        commands += ['TOUCH 0 0 1', 'TOUCH 319 239 120', 'STEP 1', 'STATUS']
        expected = [self.state(120*i, i) for i in range(1, 13)]
        expected += [self.state(1441, 13), self.state(1561, 14),
                     self.state(1562, 14), self.state(1562, 14)]
        self.assertEqual(self.replies(*commands), expected)

    def test_strict_lines(self):
        bad = ['', ' HELLO', 'HELLO ', 'STATUS\r', 'STATUS\0', 'STEP 0',
               'STEP +1', 'STEP -1', 'STEP  1', 'STEP 1 ', 'STEP 1x', 'STEP 601',
               'STEP 4294967297', 'STEP 1 2', 'PRESS A 121', 'PRESS A 0',
               'PRESS a 1', 'PRESS AA 1', 'PRESS A 1 1', 'TOUCH 320 0 1',
               'TOUCH 0 240 1', 'TOUCH 0 0 0', 'TOUCH 0 0 121', 'TOUCH 0 1',
               'TOUCH 0\t0 1', 'TOUCH 0 0 1 1', 'SAVE', 'RESET', 'PAUSE 1',
               'HELLO 1', 'é', 'y'*95, 'y'*96, 'STEP '+'0'*90+'1',
               'x'*10000+'RESUME']
        self.assertEqual(self.replies(*bad, 'STATUS', 'STEP '+'0'*89+'1'),
                         [dict(ok=False, error='invalid')]*len(bad) +
                         [self.state(0), self.state(1)])
        self.assertEqual(self.session(b'STEP 1'), b'')

    def test_realtime(self):
        with subprocess.Popen([self.binary], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE) as p:
            def send(command):
                p.stdin.write(command.encode() + b'\n')
                p.stdin.flush()
                return json.loads(p.stdout.readline())

            try:
                self.assertEqual(send('PAUSE'), self.state(0))
                start = time.monotonic()
                self.assertFalse(send('RESUME')['paused'])
                for op in ('STEP 1', 'PRESS X 1', 'TOUCH 0 0 1'):
                    self.assertEqual(send(op), dict(ok=False, error='running'))
                time.sleep(.1)
                self.assertGreaterEqual(send('RESUME')['frame'], 5)
                time.sleep(.1)
                stop = send('PAUSE')
                self.assertLessEqual(stop['frame'], (time.monotonic()-start)*60+1)
                self.assertGreaterEqual(stop['frame'], 11)
                self.assertEqual(stop, self.state(stop['frame']))
                time.sleep(.04)
                self.assertEqual(send('PAUSE'), stop)
            finally:
                p.communicate(timeout=3)

    def test_history(self):
        ops = ['PRESS B 2', 'TOUCH 1 2 3'] * 5
        replies = self.replies(*ops, 'EVENTS', 'PRESS B -1', 'EVENTS',
                               'STEP 1', 'STEP 2', 'STEP 3', 'STEP 4', 'STEP 5',
                               'EVENTS', 'EVENTS', 'STATUS')
        expected = []
        for base in range(0, 25, 5):
            for offset, code in [(1, 'press'), (2, 'release'),
                                 (3, 'touch'), (5, 'release')]:
                expected.append(dict(frame=base+offset, code=code))
        self.assertEqual(replies[10], dict(ok=True, events=expected))
        self.assertEqual(replies[12], dict(ok=True, events=expected))
        self.assertEqual(replies[18], dict(ok=True, events=expected[1:] + [
            dict(frame=n, code='step') for n in (26, 28, 31, 35, 40)]))
        self.assertEqual(replies[19], replies[18])
        self.assertEqual(replies[20], self.state(40, 10))

    def capture(self, *ops):
        data = self.session((''.join(op+'\n' for op in ops)+'CAPTURE\nSTATUS\n').encode())
        for _ in ops:
            reply, data = data.split(b'\n', 1)
            self.assertTrue(json.loads(reply)['ok'])
        header, body = data.split(b'\n', 1)
        self.assertTrue(json.loads(header)['ok'])
        self.assertGreater(len(body), 518400)
        status = json.loads(body[518400:])
        self.assertEqual(json.loads(header), dict(ok=True, frame=status['frame'], bytes=518400))
        return body[:288000], body[288000:518400]

    def test_pixels(self):
        start = self.capture()
        for surface in start:
            self.assertGreater(len(set(surface)), 8)
        self.assertEqual((len(start[0]), len(start[1])), (288000, 230400))
        self.assertNotEqual(start[0][:230400], start[1])
        neutral = self.capture('STEP 4')
        left = self.capture('PRESS LEFT 3', 'STEP 1')
        right = self.capture('PRESS RIGHT 3', 'STEP 1')
        touch = self.capture('TOUCH 319 239 4')
        for i in range(2):
            self.assertEqual(len({pair[i] for pair in (start, neutral, left, right, touch)}), 5)
        self.assertEqual(touch[1][-3:], bytes((255, 225, 96)))
        self.assertEqual(left, self.capture('PRESS LEFT 1', 'PRESS LEFT 2', 'STEP 1'))
        self.assertNotEqual(left, self.capture('PRESS LEFT 4'))

    def test_audio(self):
        zero, _, neutral, _, held, _, after = self.replies(
            'STATS', 'STEP 60', 'STATS', 'PRESS A 2', 'STATS', 'STEP 1', 'STATS')
        for stats, frame in zip((zero, neutral, held, after), (0, 60, 62, 63)):
            self.assertEqual(stats['frame'], frame)
            self.assertEqual(stats['audio_frames'], frame*800)
            self.assertIs(type(stats['render_us']), int)
            self.assertGreaterEqual(stats['render_us'], 0)
            self.assertIsNone(stats['underruns'])
            self.assertIsNone(stats['dropped'])
            for key in ('peak_l', 'peak_r'):
                self.assertTrue(0 <= stats[key] <= 32768)
                self.assertEqual(stats[key] > 0, frame > 0)
        self.assertNotEqual(neutral['peak_l'], neutral['peak_r'])
        self.assertGreater(held['peak_l'], neutral['peak_l'])
        self.assertEqual(after['peak_l'], neutral['peak_l'])

    def test_release_and_repeat(self):
        self.assertEqual(self.replies('PRESS A 5', 'STATUS', 'STATUS')[-1],
                         self.state(5, 1))
        self.assertEqual(self.capture('PRESS A 5', 'STEP 1'),
                         self.capture('STEP 6'))
        script = b'HELLO\nSTEP 3\nPRESS X 2\nTOUCH 7 8 3\nCAPTURE\nEVENTS\n'
        self.assertEqual(self.session(script), self.session(script))