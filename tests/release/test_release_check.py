"""Release gates (wiki/42-Release.md Z01-Z08): accept a clean distribution,
reject games, keys and private files — with disposable marker negatives."""
import hashlib
import json
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

from tools import release_check

REPO = Path(__file__).resolve().parents[2]


def git(root, *args):
    return subprocess.run(['git', *args], cwd=root, capture_output=True,
                          text=True, timeout=30, check=True)


def make_repo(root: Path):
    """Minimal clean distribution fixture: all four gates must pass."""
    git(root, 'init', '-q')
    (root / 'LICENSE').write_text((REPO / 'LICENSE').read_text())
    (root / 'README.md').write_text(
        '# Fixture\n\n## Building\n\n```sh\nmake setup   # uv sync --frozen\nmake test\n```\n')
    (root / 'uv.lock').write_text('locked\n')
    (root / 'tools').mkdir()
    (root / 'tools' / 'check.py').write_text('print("ok")\n')
    (root / 'THIRD_PARTY_NOTICES.md').write_text((REPO / 'THIRD_PARTY_NOTICES.md').read_text())
    git(root, 'add', '-A')
    git(root, '-c', 'user.name=t', '-c', 'user.email=t@t', 'commit', '-qm', 'fixture')


class ReleaseCheckFixtureTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / 'dist'
        self.root.mkdir()
        make_repo(self.root)

    def gates(self):
        return {gate['gate']: gate for gate in release_check.run_checks(self.root)['gates']}

    def assert_gate(self, name, ok, contains=None):
        gate = self.gates()[name]
        self.assertEqual(gate['ok'], ok, gate)
        if contains:
            self.assertIn(contains, gate['detail'])

    # -- license -----------------------------------------------------------
    def test_clean_fixture_passes_all_gates(self):
        report = release_check.run_checks(self.root)
        self.assertTrue(report['ok'], report)
        self.assertEqual([g['gate'] for g in report['gates']],
                         ['license', 'no-game-data', 'build-instructions', 'third-party'])

    def test_missing_license_rejected(self):
        (self.root / 'LICENSE').unlink()
        self.assert_gate('license', False, 'LICENSE missing')

    def test_wrong_license_text_rejected(self):
        (self.root / 'LICENSE').write_text('MIT License\n\nPermission is hereby granted...\n')
        self.assert_gate('license', False, 'not the verbatim GPL-3.0')

    def test_missing_or_later_designation_rejected(self):
        for name in ('README.md', 'THIRD_PARTY_NOTICES.md'):
            path = self.root / name
            path.write_text(path.read_text().replace('GPL-3.0-or-later', 'GPL-3.0'))
        self.assert_gate('license', False, 'GPL-3.0-or-later')

    # -- no game data / keys ----------------------------------------------
    def test_game_data_and_keys_rejected_anywhere_in_tree(self):
        markers = ['game.3ds', 'game.cci', 'game.cxi', 'game.cia', 'game.3dsx',
                   'title.app', 'save.sav', 'prod.keys', 'aes_keys.txt',
                   'boot9.bin', 'movable.sed', 'weird.key']
        for marker in markers:
            with self.subTest(marker=marker):
                path = self.root / 'tools' / marker
                path.write_bytes(b'marker')
                self.assert_gate('no-game-data', False, marker)
                path.unlink()

    def test_tracked_game_data_rejected(self):
        (self.root / 'game.3ds').write_bytes(b'marker')
        git(self.root, 'add', '-f', 'game.3ds')
        self.assert_gate('no-game-data', False, 'game.3ds')

    def test_private_dump_must_stay_untracked(self):
        # The real dump in private/ is local-only input: allowed while untracked.
        dump = self.root / 'private' / 'dumps' / 'Real Dump (USA).3ds'
        dump.parent.mkdir(parents=True)
        dump.write_bytes(b'pretend dump')
        self.assert_gate('no-game-data', True, 'private/ untracked')
        # The moment it is tracked, the gate fails.
        git(self.root, 'add', '-f', 'private/dumps/Real Dump (USA).3ds')
        self.assert_gate('no-game-data', False, 'tracked private input')

    def test_real_repository_passes(self):
        report = release_check.run_checks(REPO)
        self.assertTrue(report['ok'], json.dumps(report, indent=2))

    # -- build instructions ------------------------------------------------
    def test_missing_build_instructions_rejected(self):
        (self.root / 'README.md').write_text('# Fixture\n\nNo build here.\n')
        self.assert_gate('build-instructions', False, 'no frozen lockfile sync')

    def test_unlocked_dependencies_rejected(self):
        (self.root / 'uv.lock').unlink()
        self.assert_gate('build-instructions', False, 'uv.lock missing')

    def test_untracked_lockfile_rejected(self):
        git(self.root, 'rm', '-q', '--cached', 'uv.lock')
        self.assert_gate('build-instructions', False, 'uv.lock not tracked')

    def test_build_instructions_in_building_doc(self):
        (self.root / 'README.md').write_text('# Fixture\n')
        (self.root / 'docs').mkdir()
        (self.root / 'docs' / 'BUILDING.md').write_text(
            '## Building\n\nuv sync --frozen\n\nthen run pytest.\n')
        self.assert_gate('build-instructions', True)

    # -- third-party notices ----------------------------------------------
    def test_missing_notice_rejected(self):
        path = self.root / 'THIRD_PARTY_NOTICES.md'
        text = path.read_text().splitlines()
        path.write_text('\n'.join(line for line in text if 'ps5-opengl' not in line))
        self.assert_gate('third-party', False, 'ps5-opengl')

    def test_missing_pinned_revision_rejected(self):
        path = self.root / 'THIRD_PARTY_NOTICES.md'
        path.write_text(path.read_text().replace('490f369db7e04528eb41c4b4dc0ff0ab523cc3d4', 'deadbeef'))
        self.assert_gate('third-party', False, 'missing pinned revision: ps5-opengl')

    def test_missing_license_in_notice_rejected(self):
        path = self.root / 'THIRD_PARTY_NOTICES.md'
        path.write_text(path.read_text().replace('BSD-3-Clause', 'MIT'))
        self.assert_gate('third-party', False, 'missing license: googletest')

    def test_missing_notices_file_rejected(self):
        (self.root / 'THIRD_PARTY_NOTICES.md').unlink()
        self.assert_gate('third-party', False, 'THIRD_PARTY_NOTICES.md missing')

    # -- archive scan ------------------------------------------------------
    def _zip(self, members):
        path = self.root / 'dist.zip'
        with zipfile.ZipFile(path, 'w') as archive:
            for name, data in members.items():
                archive.writestr(name, data)
        return path

    def test_clean_archive_with_checksums_passes(self):
        payload = b'innocent bytes'
        sums = f'{hashlib.sha256(payload).hexdigest()}  app.bin\n'
        ok, detail = release_check.check_archive(
            self._zip({'app.bin': payload, 'SHA256SUMS': sums}))
        self.assertTrue(ok, detail)

    def test_archive_with_game_data_rejected(self):
        ok, detail = release_check.check_archive(
            self._zip({'game.3ds': b'x', 'SHA256SUMS': ' ' * 0}))
        self.assertFalse(ok)
        self.assertIn('game data', detail)

    def test_archive_checksum_mismatch_rejected(self):
        ok, detail = release_check.check_archive(
            self._zip({'app.bin': b'x', 'SHA256SUMS': '0' * 64 + '  app.bin\n'}))
        self.assertFalse(ok)
        self.assertIn('checksum mismatch', detail)

    def test_archive_without_checksums_rejected(self):
        ok, detail = release_check.check_archive(self._zip({'app.bin': b'x'}))
        self.assertFalse(ok)
        self.assertIn('SHA256SUMS missing', detail)

    def test_cli_json_mode(self):
        self.assertEqual(release_check.main([str(self.root), '--json']), 0)
        report = release_check.run_checks(self.root)
        self.assertEqual(json.loads(json.dumps(report))['ok'], True)


class ReleaseCheckCliTests(unittest.TestCase):
    def test_cli_exit_codes(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name) / 'dist'
        root.mkdir()
        make_repo(root)
        self.assertEqual(release_check.main([str(root)]), 0)
        (root / 'LICENSE').unlink()
        self.assertEqual(release_check.main([str(root)]), 1)
        self.assertEqual(release_check.main([str(root / 'absent')]), 3)


if __name__ == '__main__':
    unittest.main()
