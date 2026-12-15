import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def run(*args):
    return subprocess.run([sys.executable, '-m', 'builder.cli', *args], cwd=ROOT,
                          capture_output=True, text=True, timeout=60)


class CliTests(unittest.TestCase):
    def test_missing_image_is_a_clean_rejection(self):
        result = run('--root', str(ROOT), '--alias', 'definitely-not-here')
        self.assertEqual(result.returncode, 2)
        self.assertEqual(json.loads(result.stdout),
                         {'ok': False, 'verified': False, 'error': 'missing image'})
        self.assertNotIn(str(ROOT), result.stdout + result.stderr)

    def test_bad_alias_is_rejected_without_a_traceback(self):
        result = run('--root', str(ROOT), '--alias', '../escape')
        self.assertIn(result.returncode, (2, 3))
        self.assertNotIn('Traceback', result.stderr)

    def test_symlinked_path_prefix_is_accepted(self):
        with tempfile.TemporaryDirectory() as base:
            real = Path(base) / 'real'
            real.mkdir()
            (real / 'demo.3dsx').write_bytes(b'3DSX' + bytes(60))
            link = Path(base) / 'link'
            os.symlink(real, link)
            result = run('--root', str(link), '--alias', 'demo')
            self.assertEqual(result.returncode, 2, result.stdout)
            self.assertNotIn('invalid request', result.stdout)


if __name__ == '__main__':
    unittest.main()
