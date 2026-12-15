"""Host proof of the GamePad second screen and the 'V' packet video path.

Builds tests/native/test_pad_screen.cpp and test_wup_video.cpp together with
the shipping logic in <ps5-baseline>/native (pad_screen.cpp, wup_video.cpp and
the wire primitives in wup_transport.cpp) and runs them. The C++ binaries
print one line per test; these tests pin the pass counts and the required
behaviors: packet framing vectors, resend handling including the 0xffff
whole-frame case, screen composition for empty/selected states, and the pad
status struct populated from a decoded input report.
"""

import subprocess
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAKE = ['make', '-C', str(HERE), '-f', 'Makefile.padscreen']

EXPECTED_SCREEN_TESTS = 6
EXPECTED_VIDEO_TESTS = 9

REQUIRED_TESTS = [
    'empty state draws chrome, message and hints',
    'selected state scales art and title',
    'art letterboxes and pillarboxes',
    'long titles shrink and truncate inside the margins',
    'frame follows the selection struct',
    'video packets carry their offsets',
    'tail slice is short',
    'keyframe flag rides byte one',
    'resend re-emits a missing packet',
    'whole frame resend uses 0xffff',
    'resend datagrams parse like the reference',
    'frames age out of the resend window',
    'raw encoder and test pattern',
    'status comes from a decoded input report',
]


class PadScreenNativeTests(unittest.TestCase):
    output = ''
    returncode = -1

    @classmethod
    def setUpClass(cls):
        build = subprocess.run(MAKE, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(f'native build failed:\n{build.stdout}\n{build.stderr}')
        run = subprocess.run(MAKE + ['run'], capture_output=True, text=True)
        cls.output = run.stdout + run.stderr
        cls.returncode = run.returncode

    def test_suite_passes(self):
        self.assertEqual(self.returncode, 0, self.output)

    def test_reports_the_expected_test_counts(self):
        self.assertIn(f'# all {EXPECTED_SCREEN_TESTS} tests passed', self.output)
        self.assertIn(f'# all {EXPECTED_VIDEO_TESTS} tests passed', self.output)

    def test_covers_the_required_behaviors(self):
        for name in REQUIRED_TESTS:
            with self.subTest(name=name):
                self.assertIn(f'- {name}\n', self.output)


if __name__ == '__main__':
    unittest.main()
