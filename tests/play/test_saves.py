"""Save tests: fingerprint-keyed folders, recovery, corruption, migrate/repair.

The wiki's open question (01-Open-Items): "Can a player recover a save
independently of title identity? S07 and S08 decide."  These tests are that
decision: save folders carry a game fingerprint, not a title id, and the
recovery test proves a save survives a title-id change.
"""

from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
import zipfile
from pathlib import Path

from play.saves import (BACKUPS, DATA, MANIFEST, META, GameIdentity, ImportRejected,
                        MigrationNotConfirmed, SaveError, SaveNotFound, SaveStore,
                        Unrecoverable, detect_layout, safe_relpath)


def digest(seed: bytes) -> str:
    return hashlib.sha256(seed).hexdigest()


GAME = GameIdentity(content_digest=digest(b"paper-mario"), title_id="PPSA00001",
                    program_id="0004000000123400", name="Paper Mario", region="EUR")
REBUILT = GameIdentity(content_digest=digest(b"paper-mario"), title_id="PPSA00002",
                       program_id="0004000000123400", name="Paper Mario", region="EUR")
MODDED = GameIdentity(content_digest=digest(b"paper-mario-qtmod"), title_id="PPSA00003",
                      name="Paper Mario QT Mod", region="EUR", variant="qt-mod")


class SavesBase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "PSDS"
        self.store = SaveStore(self.root)
        self.source = Path(self.tmp.name) / "backup"
        self.source.mkdir()
        (self.source / "00000001.sav").write_bytes(b"\x00" * 512 + b"SAVE-1")
        (self.source / "extdata.bin").write_bytes(b"EXT")

    def slot(self, game=GAME, user="player"):
        return self.store.slot_dir(game, user)


class Identity(SavesBase):
    def test_fingerprint_is_a_property_of_content_not_title_id(self):
        self.assertEqual(GAME.fingerprint(), REBUILT.fingerprint())
        self.assertTrue(GAME.fingerprint().startswith("gfp-"))
        self.assertEqual(len(GAME.fingerprint()), 20)
        self.assertNotIn("PPSA", GAME.fingerprint())
        self.assertNotEqual(GAME.fingerprint(), MODDED.fingerprint())
        with self.assertRaises(ValueError):
            GameIdentity(content_digest="not-a-digest").fingerprint()

    def test_layout_lives_under_the_data_psd_saves_contract(self):
        self.store.import_save(GAME, "player", self.source)
        slot = self.slot()
        self.assertEqual(slot, self.root / "saves" / GAME.fingerprint() / "player" / "EUR-vanilla")
        self.assertTrue((self.root / "saves" / GAME.fingerprint() / MANIFEST).is_file())
        self.assertTrue((slot / DATA / "00000001.sav").is_file())
        self.assertTrue((slot / META).is_file())

    def test_unsafe_names_and_paths_are_refused(self):
        for bad in ("..", "a/../b", "/abs", "a\0b", "a\\b", ""):
            with self.assertRaises(ImportRejected):
                safe_relpath(bad)
        with self.assertRaises(ImportRejected):
            self.store.slot_dir(GAME, "bad/user")
        with self.assertRaises(ValueError):
            GameIdentity(content_digest=GAME.content_digest, region="..").slot_key()


class Lifecycle(SavesBase):
    """S02: no save -> create -> update -> close -> reload, no cross-talk."""

    def test_create_update_close_reload(self):
        self.assertIsNone(self.store.find(GAME, "player"))
        self.store.create(GAME, "player")
        self.store.put(GAME, "player", "00000001.sav", b"first")
        reopened = SaveStore(self.root)  # a full close and reopen
        self.assertEqual(reopened.read(GAME, "player", "00000001.sav"), b"first")
        reopened.put(GAME, "player", "00000001.sav", b"second")
        self.assertTrue(reopened.verify(GAME, "player").ok)
        self.assertEqual(SaveStore(self.root).read(GAME, "player", "00000001.sav"), b"second")

    def test_games_users_regions_and_mod_variants_never_mix(self):
        other_game = GameIdentity(content_digest=digest(b"zelda"), title_id="PPSA00001", region="EUR")
        jpn = GameIdentity(content_digest=GAME.content_digest, title_id="PPSA00001", region="JPN")
        for game, user in ((GAME, "player"), (GAME, "sibling"), (other_game, "player"),
                           (jpn, "player"), (MODDED, "player")):
            self.store.create(game, user)
            self.store.put(game, user, "00000001.sav", f"save-of-{game.fingerprint()}-{user}".encode())
        for game, user in ((GAME, "player"), (GAME, "sibling"), (other_game, "player"),
                           (jpn, "player"), (MODDED, "player")):
            with self.subTest(game=game.fingerprint(), user=user):
                data = self.store.read(game, user, "00000001.sav")
                self.assertEqual(data, f"save-of-{game.fingerprint()}-{user}".encode())
        # Regions share the game folder but never a slot; a mod variant is
        # different content, so it gets its own game folder (M07).
        self.assertNotEqual(self.slot(GAME), self.slot(jpn))
        self.assertEqual(self.slot(GAME).parent, self.slot(jpn).parent)
        self.assertNotEqual(self.slot(GAME).parent, self.slot(MODDED).parent)


class ImportExport(SavesBase):
    def test_import_folder_and_export_is_byte_for_byte(self):
        report = self.store.import_save(GAME, "player", self.source)
        self.assertEqual(report.layout, "flat")
        self.assertIsNone(report.title_id)
        dest = Path(self.tmp.name) / "exported"
        export = self.store.export_save(GAME, "player", dest)
        self.assertEqual(sorted(export.files), ["00000001.sav", "extdata.bin"])
        self.assertEqual((dest / "00000001.sav").read_bytes(),
                         (self.source / "00000001.sav").read_bytes())
        self.assertEqual((dest / "extdata.bin").read_bytes(), b"EXT")
        self.assertTrue(self.store.verify(GAME, "player").ok)

    def test_checkpoint_layout_records_the_title_id_and_checks_it(self):
        checkpoint = Path(self.tmp.name) / "3ds" / "Checkpoint" / "saves" / "0004000000123400" \
            / "Paper Mario" / "2026-12-15"
        checkpoint.mkdir(parents=True)
        (checkpoint / "00000001.sav").write_bytes(b"checkpoint copy")
        self.assertEqual(detect_layout(checkpoint), ("checkpoint", "0004000000123400"))
        report = self.store.import_save(GAME, "player", checkpoint,
                                       expected_title_id="0004000000123400")
        self.assertEqual(report.title_id, "0004000000123400")
        self.assertIn("0004000000123400", self.store.manifest(GAME)["title_ids"])
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", checkpoint, expected_title_id="0004000000999999")

    def test_jksm_layout_is_recognised(self):
        jksv = Path(self.tmp.name) / "JKSV" / "Paper Mario"
        jksv.mkdir(parents=True)
        (jksv / "00000001.sav").write_bytes(b"jksm copy")
        self.assertEqual(detect_layout(jksv), ("jksm", None))
        report = self.store.import_save(GAME, "player", jksv)
        self.assertEqual(report.layout, "jksm")

    def test_import_of_a_zip_matches_the_folder(self):
        archive = Path(self.tmp.name) / "backup.zip"
        with zipfile.ZipFile(archive, "w") as zf:
            zf.writestr("00000001.sav", b"\x00" * 512 + b"SAVE-1")
            zf.writestr("extdata.bin", b"EXT")
        self.store.import_save(GAME, "player", archive)
        self.assertEqual(self.store.read(GAME, "player", "00000001.sav"),
                         (self.source / "00000001.sav").read_bytes())

    def test_import_validation_refuses_bad_backups(self):
        (self.source / "00000001.sav").write_bytes(b"x" * 512 + b"SAVE-1")
        oversized = Path(self.tmp.name) / "big"
        oversized.mkdir()
        (oversized / "huge.sav").write_bytes(b"\x00" * (8 * 1024 * 1024 + 1))
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", oversized)

        empty = Path(self.tmp.name) / "empty"
        empty.mkdir()
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", empty)

        link = Path(self.tmp.name) / "links"
        link.mkdir()
        (link / "00000001.sav").symlink_to(self.source / "00000001.sav")
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", link)

        archive = Path(self.tmp.name) / "bad.zip"
        with zipfile.ZipFile(archive, "w") as zf:
            zf.writestr("../escape.sav", b"escape")
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", archive)

        archive2 = Path(self.tmp.name) / "dupes.zip"
        with zipfile.ZipFile(archive2, "w") as zf:
            zf.writestr("a/sav.bin", b"one")
            zf.writestr("a/SAV.BIN", b"case-collision")
        with self.assertRaises(ImportRejected):
            self.store.import_save(GAME, "player", archive2)

    def test_export_refuses_unverified_data(self):
        self.store.import_save(GAME, "player", self.source)
        (self.slot() / DATA / "00000001.sav").write_bytes(b"tampered")
        with self.assertRaises(SaveError):
            self.store.export_save(GAME, "player", Path(self.tmp.name) / "out")


class Corruption(SavesBase):
    """S03: detect corruption, preserve the last verified copy, repair."""

    def test_flipped_byte_is_detected_and_repaired_from_a_backup(self):
        self.store.import_save(GAME, "player", self.source)
        self.store.backup(GAME, "player")
        target = self.slot() / DATA / "00000001.sav"
        target.write_bytes(target.read_bytes()[:-1] + b"!")  # one flipped byte

        report = self.store.verify(GAME, "player")
        self.assertFalse(report.ok)
        self.assertEqual(report.corrupt, ["00000001.sav"])

        repair = self.store.repair(GAME, "player")
        self.assertEqual(repair.restored, ["00000001.sav"])
        self.assertTrue(repair.ok)
        self.assertEqual(target.read_bytes(), (self.source / "00000001.sav").read_bytes())
        self.assertTrue(self.store.verify(GAME, "player").ok)

    def test_missing_file_is_restored_and_a_stray_file_is_quarantined(self):
        self.store.import_save(GAME, "player", self.source)
        self.store.backup(GAME, "player")
        (self.slot() / DATA / "extdata.bin").unlink()
        (self.slot() / DATA / "stray.tmp").write_bytes(b"half-written")

        repair = self.store.repair(GAME, "player")
        self.assertEqual(repair.restored, ["extdata.bin"])
        self.assertTrue((self.slot() / DATA / "extdata.bin").is_file())
        self.assertFalse((self.slot() / DATA / "stray.tmp").exists())
        self.assertEqual((self.slot() / "quarantine" / "stray.tmp").read_bytes(), b"half-written")
        self.assertTrue(self.store.verify(GAME, "player").ok)

    def test_corrupt_meta_is_repaired_from_a_backup(self):
        self.store.import_save(GAME, "player", self.source)
        self.store.backup(GAME, "player")
        (self.slot() / META).write_bytes(b"{ not json")
        self.assertFalse(self.store.verify(GAME, "player").ok)
        repair = self.store.repair(GAME, "player")
        self.assertEqual(repair.restored, [META])
        self.assertTrue(self.store.verify(GAME, "player").ok)

    def test_without_a_verified_copy_nothing_is_destroyed(self):
        self.store.import_save(GAME, "player", self.source)
        target = self.slot() / DATA / "00000001.sav"
        target.write_bytes(b"corrupt beyond repair")
        repair = self.store.repair(GAME, "player")
        self.assertFalse(repair.ok)
        self.assertEqual(repair.unrecoverable, ["00000001.sav"])
        self.assertEqual(target.read_bytes(), b"corrupt beyond repair")  # preserved
        self.assertFalse(self.store.verify(GAME, "player").ok)

    def test_backups_are_kept_bounded(self):
        from play.saves import BACKUP_KEEP
        self.store.import_save(GAME, "player", self.source)
        ids = [self.store.backup(GAME, "player") for _ in range(BACKUP_KEEP + 3)]
        self.assertEqual(ids[-1], BACKUP_KEEP + 3)
        meta = json.loads((self.slot() / META).read_bytes().decode())
        kept = {entry["id"] for entry in meta["backups"]}
        self.assertEqual(len(kept), BACKUP_KEEP)
        self.assertEqual(len(list((self.slot() / BACKUPS).iterdir())), BACKUP_KEEP)


class Recovery(SavesBase):
    """The wiki's question: recovery independent of title identity (S07, S08)."""

    def test_a_rebuilt_title_id_finds_and_recovers_the_save(self):
        self.store.import_save(GAME, "player", self.source)
        self.assertEqual(self.store.manifest(GAME)["title_ids"], ["PPSA00001"])

        # The game is rebuilt under a new title id: same content, new identity.
        self.assertEqual(GAME.fingerprint(), REBUILT.fingerprint())
        self.assertIsNotNone(self.store.find(REBUILT, "player"))   # found without any id match
        self.assertEqual(self.store.read(REBUILT, "player", "00000001.sav"),
                         (self.source / "00000001.sav").read_bytes())

        report = self.store.migrate(GAME, REBUILT, "player", confirm=True)
        self.assertEqual(report.action, "reattached")
        self.assertGreaterEqual(report.backup, 1)                  # a verified backup first
        self.assertEqual(report.title_ids, ["PPSA00001", "PPSA00002"])
        self.assertEqual(self.store.manifest(REBUILT)["title_ids"], ["PPSA00001", "PPSA00002"])
        self.assertEqual(self.store.read(REBUILT, "player", "00000001.sav"),
                         (self.source / "00000001.sav").read_bytes())  # progress intact
        self.assertTrue(self.store.verify(REBUILT, "player").ok)

    def test_migration_requires_confirmation(self):
        self.store.import_save(GAME, "player", self.source)
        with self.assertRaises(MigrationNotConfirmed):
            self.store.migrate(GAME, REBUILT, "player", confirm=False)

    def test_migration_to_changed_content_copies_and_preserves_the_original(self):
        self.store.import_save(GAME, "player", self.source)
        report = self.store.migrate(GAME, MODDED, "player", confirm=True)
        self.assertEqual(report.action, "copied")
        self.assertEqual(self.store.read(MODDED, "player", "00000001.sav"),
                         (self.source / "00000001.sav").read_bytes())
        self.assertTrue(self.store.verify(MODDED, "player").ok)
        # S08: the original stays byte for byte.
        self.assertEqual(self.store.read(GAME, "player", "00000001.sav"),
                         (self.source / "00000001.sav").read_bytes())
        self.assertTrue(self.store.verify(GAME, "player").ok)

    def test_migration_of_a_corrupt_save_with_no_backup_is_refused(self):
        self.store.import_save(GAME, "player", self.source)
        (self.slot() / DATA / "00000001.sav").write_bytes(b"corrupt")
        with self.assertRaises(Unrecoverable):
            self.store.migrate(GAME, REBUILT, "player", confirm=True)

    def test_unknown_save_reports_not_found(self):
        with self.assertRaises(SaveNotFound):
            self.store.require(GAME, "player")


if __name__ == "__main__":
    unittest.main()
