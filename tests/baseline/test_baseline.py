import hashlib
import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / 'tools/check_baseline.py'


spec = importlib.util.spec_from_file_location('baseline', SCRIPT)
assert spec and spec.loader
baseline = importlib.util.module_from_spec(spec)
spec.loader.exec_module(baseline)


class BaselineTests(unittest.TestCase):
    def test_requires_checkout_root(self):
        with tempfile.TemporaryDirectory() as path:
            result = subprocess.run([sys.executable, SCRIPT, path], capture_output=True, text=True)
            self.assertEqual(result.returncode, 1)
            self.assertIn('checkout', result.stdout)
    def test_clean_tree_and_dirty_cases(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / 'Makefile'
            source.write_bytes(b'all:')
            blob = hashlib.sha1(b'blob 4\0all:').hexdigest()
            tree = f'100644 blob {blob}\tMakefile\0'
            index = f'100644 {blob} 0\tMakefile\0'
            baseline.verify_files(root, tree, index)
            with self.assertRaisesRegex(ValueError, 'index'):
                baseline.verify_files(root, tree, '')
            extra = root / '.env'
            extra.touch()
            with self.assertRaisesRegex(ValueError, '.env'):
                baseline.verify_files(root, tree, index)
            extra.unlink()
            source.write_bytes(b'bad:')
            with self.assertRaisesRegex(ValueError, 'Makefile'):
                baseline.verify_files(root, tree, index)

    def test_ps1_checkout_eol_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            blob = hashlib.sha1(b'blob 2\0a\n').hexdigest()
            for name in ('build.ps1', 'Makefile'):
                path = root / name
                path.write_bytes(b'a\r\n')
                args = root, f'100644 blob {blob}\t{name}\0', f'100644 {blob} 0\t{name}\0'
                if name.endswith('.ps1'):
                    baseline.verify_files(*args)
                else:
                    with self.assertRaises(ValueError):
                        baseline.verify_files(*args)
                path.unlink()

    def test_missing_tools_and_default_target(self):
        self.assertIn('clang-18', baseline.missing_tools(lambda name: name != 'clang-18'))
        self.assertIn('clang-format-18|clang-format', baseline.missing_tools(lambda name: False))
        self.assertEqual([], baseline.missing_tools(lambda name: True))

    def test_reject_missing_changed_and_symlinked_artifacts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            expected = hashlib.sha256(b'abc').hexdigest()
            with self.assertRaises(FileNotFoundError):
                baseline.inspect_file(root, 'lib', expected)
            (root / 'lib').write_bytes(b'abc')
            self.assertEqual(baseline.inspect_file(root, 'lib', expected), expected)
            (root / 'link').symlink_to('lib')
            with self.assertRaises(ValueError):
                baseline.inspect_file(root, 'link', expected)
            (root / 'lib').write_bytes(b'abd')
            with self.assertRaisesRegex(ValueError, 'digest'):
                baseline.inspect_file(root, 'lib', expected)

    def test_not_just_elf_magic(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'build').mkdir()
            (root / 'build/eboot.elf').write_bytes(b'\x7fELF' + bytes(120))
            with self.assertRaisesRegex(ValueError, 'FE10'):
                baseline.inspect_file(root, 'build/eboot.elf')

    def test_wrong_pin(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            (root / '.git').mkdir()
            with patch.object(baseline, 'git', side_effect=[str(root), 'a' * 40]):
                with self.assertRaisesRegex(ValueError, 'wrong checkout pin'):
                    baseline.check_source(root)

    def test_build_uses_all_read_only_copy_operations(self):
        text = (Path(__file__).resolve().parents[2] / 'tools/check_baseline.py').read_text()
        self.assertNotIn('subprocess.run', text)
        self.assertNotIn('make', text.split('RUNTIME =')[1])
