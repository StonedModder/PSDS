"""3DS save handling under ``/data/PSDS/saves``: fingerprint-keyed, recoverable.

The storage contract (``docs/STORAGE.md``) fixes the root and the path policy:
everything lives under ``/data/PSDS`` and no operation may use an absolute
path, a ``..`` segment or an embedded NUL.  Within that, save folders are
keyed by a **game fingerprint**, never by a title id:

    /data/PSDS/saves/<fingerprint>/manifest.json      game identity record
    /data/PSDS/saves/<fingerprint>/<user>/<region>-<variant>/
        data/            the save files (opaque 3DS save data)
        meta.json        per-file sha256 + sizes, title id, backup index
        backups/<n>/     verified copies (data/ + meta.json), newest N kept
        quarantine/      files a repair refused to destroy

The fingerprint is ``gfp-`` + sha256 of the game's content digest - a
property of the game **content**, not of any build identity.  That is the
answer to the wiki's open question ("Can a player recover a save
independently of title identity? S07 and S08 decide"): a rebuilt title with
a new ``TITLE_ID`` and the same content lands on the same folder, so the
player's progress survives; :meth:`SaveStore.migrate` then re-attaches the
recorded id (with confirmation and a verified backup, S08) and keeps the
original.  Corruption is caught by the per-file sha256 set in ``meta.json``
and repaired from the newest verified backup (S03); when no verified copy
exists nothing is destroyed and the error is recoverable, not silent.

Import accepts a plain folder, a ZIP, and recognises Checkpoint and JKSM
backup layouts (S04): paths are re-validated, per-file and total sizes are
capped, duplicate and case-colliding names are rejected, symlinks are
never followed, and a detected title id must match the expected one.
"""

from __future__ import annotations

import hashlib
import json
import re
import shutil
import zipfile
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath

BASE_DIR = Path("/data/PSDS")
SAVES = "saves"
MANIFEST = "manifest.json"
META = "meta.json"
DATA = "data"
BACKUPS = "backups"
QUARANTINE = "quarantine"

FINGERPRINT_PREFIX = "gfp-"
FINGERPRINT_TAG = b"PSDS-SAVE-FP1\0"

MAX_IMPORT_FILE = 8 * 1024 * 1024    # per file (S05's 8 MiB ceiling)
MAX_IMPORT_TOTAL = 32 * 1024 * 1024  # per import
MAX_SEGMENT = 128
MAX_DEPTH = 16
BACKUP_KEEP = 5

IDENTITY_RE = re.compile(r"^(PPSA\d{6}|[0-9A-F]{16})$")
SAFE_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")


class SaveError(Exception):
    """Base class for recoverable save errors."""


class SaveNotFound(SaveError):
    pass


class ImportRejected(SaveError):
    pass


class MigrationNotConfirmed(SaveError):
    pass


class Unrecoverable(SaveError):
    pass


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


@dataclass(frozen=True)
class GameIdentity:
    """Who a save belongs to.

    ``content_digest`` is a sha256 hex digest of the game's core content
    (the recompiled program's source material).  ``title_id`` is whatever
    identity the built title carries (e.g. ``PPSA00001`` from ``make init``);
    it is recorded in the manifest but never keys a folder.
    """

    content_digest: str
    title_id: str = ""
    program_id: str = ""
    name: str = ""
    region: str = ""
    variant: str = "vanilla"

    def fingerprint(self) -> str:
        if not self.content_digest or not re.fullmatch(r"[0-9a-fA-F]{64}", self.content_digest):
            raise ValueError("content_digest must be a sha256 hex digest")
        digest = hashlib.sha256(FINGERPRINT_TAG + self.content_digest.lower().encode()).hexdigest()
        return FINGERPRINT_PREFIX + digest[:16]

    def slot_key(self) -> str:
        region = self.region or "ZZ"
        key = f"{region}-{self.variant}"
        if not SAFE_NAME_RE.fullmatch(key):
            raise ValueError(f"region/variant make an unsafe slot name: {key!r}")
        return key


@dataclass
class VerifyReport:
    ok: bool
    checked: int = 0
    corrupt: list[str] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)
    extra: list[str] = field(default_factory=list)


@dataclass
class RepairReport:
    restored: list[str] = field(default_factory=list)
    unrecoverable: list[str] = field(default_factory=list)
    backup: int | None = None

    @property
    def ok(self) -> bool:
        return not self.unrecoverable


@dataclass
class ImportReport:
    layout: str
    title_id: str | None
    files: dict[str, str]  # relative path -> sha256
    total_bytes: int


@dataclass
class ExportReport:
    dest: Path
    files: dict[str, str]
    total_bytes: int


@dataclass
class MigrateReport:
    action: str  # "reattached" (same content, new title id) or "copied"
    fingerprint: str
    title_ids: list[str]
    backup: int


def safe_relpath(rel: str) -> PurePosixPath:
    """The storage.cpp path policy, for paths inside a save."""
    if not rel or "\0" in rel or "\\" in rel or rel.startswith("/"):
        raise ImportRejected(f"unsafe save path: {rel!r}")
    parts = PurePosixPath(rel).parts
    if len(parts) > MAX_DEPTH or any(p in ("", ".", "..") or len(p) > MAX_SEGMENT for p in parts):
        raise ImportRejected(f"unsafe save path: {rel!r}")
    return PurePosixPath(*parts)


def detect_layout(source: Path) -> tuple[str, str | None]:
    """Recognise a user backup's layout: Checkpoint, JKSM or flat."""
    for part in source.parts:
        if part == "JKSV":
            return "jksm", None
        if IDENTITY_RE.fullmatch(part):
            return "checkpoint", part
    return "flat", None


def _atomic_write(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    tmp.replace(path)


def _read_json(path: Path) -> dict:
    return json.loads(path.read_bytes().decode("utf-8"))


class SaveStore:
    """Import, export, verify, repair and migrate 3DS saves under /data/PSDS."""

    def __init__(self, root: Path = BASE_DIR) -> None:
        self.root = Path(root)

    # -- layout ---------------------------------------------------------------
    @property
    def saves_dir(self) -> Path:
        return self.root / SAVES

    def game_dir(self, game: GameIdentity) -> Path:
        return self.saves_dir / game.fingerprint()

    def slot_dir(self, game: GameIdentity, user: str) -> Path:
        self._check_name(user)
        return self.game_dir(game) / user / game.slot_key()

    def _check_name(self, name: str) -> None:
        if not SAFE_NAME_RE.fullmatch(name):
            raise ImportRejected(f"unsafe name: {name!r}")

    # -- identity -------------------------------------------------------------
    def manifest(self, game: GameIdentity) -> dict:
        path = self.game_dir(game) / MANIFEST
        if not path.is_file():
            return {}
        return _read_json(path)

    def _write_manifest(self, game: GameIdentity, *, title_id: str = "") -> dict:
        path = self.game_dir(game) / MANIFEST
        record = self.manifest(game)
        seen = list(record.get("title_ids", []))
        for candidate in (game.title_id, title_id):
            if candidate and candidate not in seen:
                seen.append(candidate)
        record = {
            "format": 1,
            "fingerprint": game.fingerprint(),
            "content_digest": game.content_digest.lower(),
            "name": game.name,
            "program_id": game.program_id,
            "title_ids": seen,
            "created": record.get("created", _now()),
            "updated": _now(),
        }
        _atomic_write(path, json.dumps(record, indent=2, sort_keys=True).encode())
        return record

    # -- lifecycle (S02) ------------------------------------------------------
    def create(self, game: GameIdentity, user: str) -> Path:
        """Start with no save: an empty, verified slot."""
        slot = self.slot_dir(game, user)
        (slot / DATA).mkdir(parents=True, exist_ok=True)
        self._write_manifest(game)
        self._write_meta(game, user, title_id=game.title_id)
        return slot

    def put(self, game: GameIdentity, user: str, rel: str, data: bytes) -> None:
        """Write one save file (the slot's working copy)."""
        slot = self.slot_dir(game, user)
        (slot / DATA).mkdir(parents=True, exist_ok=True)
        target = slot / DATA / safe_relpath(rel)
        _atomic_write(target, data)
        meta = self._meta(game, user)
        meta["files"][str(safe_relpath(rel))] = {"size": len(data), "sha256": _sha256(data)}
        meta["verified"] = ""  # changed since the last verified copy
        self._save_meta(game, user, meta)
        self._write_manifest(game)

    def read(self, game: GameIdentity, user: str, rel: str) -> bytes:
        return (self.slot_dir(game, user) / DATA / safe_relpath(rel)).read_bytes()

    def find(self, game: GameIdentity, user: str) -> Path | None:
        """Locate a save by **fingerprint**: title identity is not consulted.

        This is the recovery path: the same game content under a new title
        id finds the old folder.
        """
        slot = self.slot_dir(game, user)
        return slot if (slot / META).is_file() else None

    def require(self, game: GameIdentity, user: str) -> Path:
        slot = self.find(game, user)
        if slot is None:
            raise SaveNotFound(f"no save for {game.fingerprint()} / {user}")
        return slot

    # -- meta -----------------------------------------------------------------
    def _meta(self, game: GameIdentity, user: str) -> dict:
        path = self.slot_dir(game, user) / META
        if path.is_file():
            try:
                meta = _read_json(path)
                if meta.get("format") == 1 and isinstance(meta.get("files"), dict):
                    meta.setdefault("backups", [])
                    return meta
            except (ValueError, UnicodeDecodeError):
                pass
        return {"format": 1, "title_id": game.title_id, "region": game.region,
                "variant": game.variant, "files": {}, "backups": [], "verified": ""}

    def _write_meta(self, game: GameIdentity, user: str, *, title_id: str = "") -> dict:
        meta = self._meta(game, user)
        if title_id:
            meta["title_id"] = title_id
        self._save_meta(game, user, meta)
        return meta

    def _save_meta(self, game: GameIdentity, user: str, meta: dict) -> None:
        meta["updated"] = _now()
        _atomic_write(self.slot_dir(game, user) / META,
                      json.dumps(meta, indent=2, sort_keys=True).encode())

    # -- import / export (S04, S06) ------------------------------------------
    def import_save(self, game: GameIdentity, user: str, source: Path, *,
                    expected_title_id: str | None = None) -> ImportReport:
        """Import a user backup (folder, ZIP, Checkpoint or JKSM layout)."""
        source = Path(source)
        if not source.exists():
            raise ImportRejected(f"import source does not exist: {source}")
        layout, found_id = detect_layout(source)
        if expected_title_id and found_id and found_id != expected_title_id:
            raise ImportRejected(
                f"backup is for title id {found_id}, expected {expected_title_id}")
        files = self._collect(source, layout)
        if not files:
            raise ImportRejected("empty save")

        slot = self.slot_dir(game, user)
        data_dir = slot / DATA
        if data_dir.exists():
            shutil.rmtree(data_dir)
        backups = slot / BACKUPS
        if backups.exists():
            shutil.rmtree(backups)  # a fresh import is the new baseline
        data_dir.mkdir(parents=True, exist_ok=True)
        meta = {"format": 1, "title_id": game.title_id, "region": game.region,
                "variant": game.variant, "files": {}, "backups": [], "verified": ""}
        total = 0
        for rel, blob in sorted(files.items()):
            _atomic_write(data_dir / safe_relpath(rel), blob)
            meta["files"][rel] = {"size": len(blob), "sha256": _sha256(blob)}
            total += len(blob)
        self._save_meta(game, user, meta)
        self._write_manifest(game, title_id=found_id or "")
        return ImportReport(layout=layout, title_id=found_id,
                            files=meta["files"], total_bytes=total)

    def _collect(self, source: Path, layout: str) -> dict[str, bytes]:
        if source.is_dir():
            return self._collect_folder(source)
        if source.suffix.lower() == ".zip":
            return self._collect_zip(source)
        raise ImportRejected(f"unsupported import source: {source}")

    def _collect_folder(self, source: Path) -> dict[str, bytes]:
        files: dict[str, bytes] = {}
        total = 0
        for path in sorted(source.rglob("*")):
            if path.is_symlink():
                raise ImportRejected(f"links are not imported: {path}")
            if path.is_dir():
                continue
            rel = str(safe_relpath(str(path.relative_to(source))))
            blob = path.read_bytes()
            total = self._accept(files, rel, blob, total)
        return files

    def _collect_zip(self, source: Path) -> dict[str, bytes]:
        files: dict[str, bytes] = {}
        total = 0
        try:
            archive = zipfile.ZipFile(source)
        except zipfile.BadZipFile as exc:
            raise ImportRejected(f"malformed archive: {source}") from exc
        with archive:
            for info in archive.infolist():
                if info.is_dir():
                    continue
                rel = str(safe_relpath(info.filename))
                if info.file_size > MAX_IMPORT_FILE:
                    raise ImportRejected(f"file too large: {info.filename}")
                blob = archive.read(info)
                total = self._accept(files, rel, blob, total)
        return files

    @staticmethod
    def _accept(files: dict[str, bytes], rel: str, blob: bytes, total: int) -> int:
        lowered = rel.lower()
        if any(existing.lower() == lowered for existing in files):
            raise ImportRejected(f"duplicate save file: {rel}")
        if not blob:
            raise ImportRejected(f"empty save file: {rel}")
        if len(blob) > MAX_IMPORT_FILE:
            raise ImportRejected(f"file too large: {rel}")
        total += len(blob)
        if total > MAX_IMPORT_TOTAL:
            raise ImportRejected("import above the size limit")
        files[rel] = blob
        return total

    def export_save(self, game: GameIdentity, user: str, dest: Path) -> ExportReport:
        """Copy a save out, byte for byte (S06).  Refuses unverified data."""
        report = self.verify(game, user)
        if not report.ok:
            raise SaveError("save is not verified; repair it before exporting")
        slot = self.require(game, user)
        entries: dict = self._meta(game, user)["files"]
        dest = Path(dest)
        dest.mkdir(parents=True, exist_ok=True)
        files: dict[str, str] = {}
        total = 0
        for rel in sorted(entries):
            blob = (slot / DATA / rel).read_bytes()
            _atomic_write(dest / safe_relpath(rel), blob)
            files[rel] = _sha256(blob)
            total += len(blob)
        return ExportReport(dest=dest, files=files, total_bytes=total)

    # -- verify / repair (S03) ------------------------------------------------
    def verify(self, game: GameIdentity, user: str) -> VerifyReport:
        """Checksum every file against meta.json; catch corruption."""
        slot = self.slot_dir(game, user)
        try:
            meta = _read_json(slot / META)
            entries = meta["files"]
        except (OSError, ValueError, KeyError, UnicodeDecodeError):
            return VerifyReport(ok=False, corrupt=[META])
        corrupt: list[str] = []
        missing: list[str] = []
        seen: set[str] = set()
        for rel, record in sorted(entries.items()):
            path = slot / DATA / rel
            seen.add(rel)
            if not path.is_file():
                missing.append(rel)
                continue
            if path.stat().st_size != record.get("size") or _sha256(path.read_bytes()) != record.get("sha256"):
                corrupt.append(rel)
        extra = []
        data_dir = slot / DATA
        if data_dir.is_dir():
            for path in sorted(data_dir.rglob("*")):
                if path.is_file():
                    rel = str(path.relative_to(data_dir))
                    if rel not in seen:
                        extra.append(rel)
        return VerifyReport(ok=not corrupt and not missing, checked=len(entries),
                            corrupt=corrupt, missing=missing, extra=extra)

    def backup(self, game: GameIdentity, user: str) -> int:
        """Take a verified copy (data/ + meta.json) and prune old ones."""
        report = self.verify(game, user)
        if not report.ok:
            raise SaveError("cannot back up a corrupt save")
        slot = self.slot_dir(game, user)
        meta = self._meta(game, user)
        ids = [entry["id"] for entry in meta["backups"]]
        next_id = max(ids, default=0) + 1
        backup_dir = slot / BACKUPS / str(next_id)
        if backup_dir.exists():
            shutil.rmtree(backup_dir)
        shutil.copytree(slot / DATA, backup_dir / DATA)
        shutil.copy2(slot / META, backup_dir / META)
        meta["backups"].append({"id": next_id, "verified": _now()})
        meta["verified"] = _now()
        meta["backups"] = meta["backups"][-BACKUP_KEEP:]
        self._save_meta(game, user, meta)
        kept = {str(entry["id"]) for entry in meta["backups"]}
        for child in (slot / BACKUPS).iterdir() if (slot / BACKUPS).is_dir() else []:
            if child.name not in kept:
                shutil.rmtree(child, ignore_errors=True)
        return next_id

    def repair(self, game: GameIdentity, user: str) -> RepairReport:
        """Restore corrupt or missing files from the newest verified backup.

        Nothing is ever destroyed: a file with no verified copy stays where
        it is and is reported as unrecoverable (a recoverable error, not a
        silent data loss).  Files no verified copy ever recorded are moved
        to ``quarantine/`` rather than deleted.
        """
        report = self.verify(game, user)
        if report.ok and not report.extra:
            return RepairReport()
        slot = self.slot_dir(game, user)
        ids = self._backup_ids(game, user)
        damaged = list(report.corrupt) + list(report.missing)
        out = RepairReport()
        for backup_id in ids:
            candidate = slot / BACKUPS / str(backup_id)
            for rel in list(damaged):
                source = candidate / META if rel == META else candidate / DATA / rel
                if not source.is_file():
                    continue
                target = slot / META if rel == META else slot / DATA / rel
                _atomic_write(target, source.read_bytes())
                damaged.remove(rel)
                out.restored.append(rel)
                out.backup = backup_id
            if not damaged:
                break
        for rel in report.extra:  # never delete player data
            source = slot / DATA / rel
            quarantine = slot / QUARANTINE / rel
            quarantine.parent.mkdir(parents=True, exist_ok=True)
            source.replace(quarantine)
        out.unrecoverable = sorted(damaged)
        return out

    def _backup_ids(self, game: GameIdentity, user: str) -> list[int]:
        """Backup ids from meta.json **and** the directory - meta may be the casualty."""
        slot = self.slot_dir(game, user)
        ids = {entry["id"] for entry in self._meta(game, user).get("backups", [])
               if isinstance(entry, dict) and isinstance(entry.get("id"), int)}
        backups = slot / BACKUPS
        if backups.is_dir():
            for child in backups.iterdir():
                if child.name.isdigit():
                    ids.add(int(child.name))
        return sorted(ids, reverse=True)

    # -- migrate (S08) --------------------------------------------------------
    def migrate(self, source: GameIdentity, target: GameIdentity, user: str, *,
                confirm: bool) -> MigrateReport:
        """Move a save between identities - only with confirmation and a backup.

        Same content, new title id (the rebuild case): the folder is
        re-attached and the manifest's title-id history grows - the player's
        save recovers independently of title identity.  Changed content (a
        different build or mod): the save is copied to the target's folder
        and the original is preserved untouched.
        """
        if not confirm:
            raise MigrationNotConfirmed("migration needs explicit confirmation")
        slot = self.require(source, user)
        if not self.verify(source, user).ok:
            self.repair(source, user)
            if not self.verify(source, user).ok:
                raise Unrecoverable("save is corrupt and has no verified copy")
        backup_id = self.backup(source, user)

        if source.fingerprint() == target.fingerprint():
            meta = self._meta(source, user)
            meta["title_id"] = target.title_id or meta.get("title_id", "")
            self._save_meta(source, user, meta)
            record = self._write_manifest(target, title_id=target.title_id)
            return MigrateReport(action="reattached", fingerprint=target.fingerprint(),
                                title_ids=list(record["title_ids"]), backup=backup_id)

        # Content changed: copy, never move (S08: preserve the original).
        target_slot = self.slot_dir(target, user)
        (target_slot / DATA).mkdir(parents=True, exist_ok=True)
        entries = self._meta(source, user)["files"]
        for rel in sorted(entries):
            blob = (slot / DATA / rel).read_bytes()
            _atomic_write(target_slot / DATA / rel, blob)
        meta = {"format": 1, "title_id": target.title_id, "region": target.region,
                "variant": target.variant, "files": entries, "backups": [], "verified": ""}
        self._save_meta(target, user, meta)
        record = self._write_manifest(target, title_id=target.title_id)
        return MigrateReport(action="copied", fingerprint=target.fingerprint(),
                            title_ids=list(record["title_ids"]), backup=backup_id)
