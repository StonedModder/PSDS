"""Host proof of the PSDS /data/PSDS storage layer.

Builds tests/native/test_storage.cpp together with the shipping logic in
<ps5-baseline>/native/storage.cpp against mock syscalls and runs it. The C++
binary prints one line per test; these tests pin the pass count and the
required behaviors from the storage contract (layout, round trip, path
refusals, clean errors when the escape is unavailable).
"""

import subprocess
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
BINARY = (HERE / '..' / '..' / 'build' / 'host' / 'storage-tests').resolve()

EXPECTED_TESTS = 29

REQUIRED_TESTS = [
    'ensure_layout creates root and subdirs',
    'write/read/delete round trip',
    'refuses .. segments',
    'refuses absolute and empty paths',
    'refused paths issue no syscalls',
    'ensure_layout reports escape_unavailable',
    'file ops report escape_unavailable',
    'sandbox intact degrades cleanly',
    'prepare builds layout when available',
]


class StorageNativeTests(unittest.TestCase):
    output = ''
    returncode = -1

    @classmethod
    def setUpClass(cls):
        build = subprocess.run(['make', '-C', str(HERE)], capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(f'native build failed:\n{build.stdout}\n{build.stderr}')
        run = subprocess.run([str(BINARY)], capture_output=True, text=True)
        cls.output = run.stdout + run.stderr
        cls.returncode = run.returncode

    def test_suite_passes(self):
        self.assertEqual(self.returncode, 0, self.output)

    def test_reports_the_expected_test_count(self):
        self.assertIn(f'# all {EXPECTED_TESTS} tests passed', self.output)

    def test_covers_the_required_behaviors(self):
        for name in REQUIRED_TESTS:
            with self.subTest(name=name):
                self.assertIn(f'- {name}\n', self.output)


if __name__ == '__main__':
    unittest.main()
