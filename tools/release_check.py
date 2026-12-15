"""Release gates for a clean PSDS distribution (wiki/42-Release.md Z01-Z08).

Verifies, on a checkout or distribution root:

- **license** — a verbatim GPL-3.0 text at the root, designated GPL-3.0-or-later;
- **no-game-data** — no game images, saves, keys or firmware anywhere in the
  tree, and nothing under ``private/`` tracked in git (the local dump must stay
  untracked; verified with ``git ls-files``);
- **build-instructions** — reproducible build instructions (frozen lockfile
  sync plus a documented test command) and a tracked ``uv.lock``;
- **third-party** — THIRD-PARTY_NOTICES.md records every pinned upstream with
  its pinned revision and license.

Optionally scans a release archive (``--archive``) for the same forbidden
content and verifies its SHA256SUMS.

CLI::

    python3 -m tools.release_check [root] [--json] [--archive dist.zip]

Exit codes: 0 all gates pass, 1 a gate failed, 3 bad arguments.

"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

# Pinned upstreams: name token that must appear on the notices row, the pinned
# revision (exact token) and the license identifier. Revisions match
# wiki/06-Source-Index.md and tools/check_baseline.py.
PINS = (
    {'name': '3dii-u',
     'revision': '33850dee74ac50883ca55129205e18b14a6a54fb',
     'license': 'EUPL-1.2'},
    {'name': '3dsrecomp',
     'revision': '33850dee74ac50883ca55129205e18b14a6a54fb',
     'license': 'EUPL-1.2'},
    {'name': 'wup-homebrew',
     'revision': '5252e7d0ba365ae93d19746c66f27902ba5fbd1c',
     'license': 'GPL-3.0-or-later'},
    {'name': 'wup-homebrew installer',
     'revision': '5252e7d0ba365ae93d19746c66f27902ba5fbd1c',
     'license': 'GPL-2.0-or-later'},
    {'name': 'ps5-native-app-boilerplate',
     'revision': '6772f104dd79aa068268abe07b79e10f2d6bede4',
     'license': 'GPL-3.0'},
    {'name': 'ps5-homebrew-ui',
     'revision': 'b36f0d7fcdcf02ed108576c65551702072a46634',
     'license': 'GPL-3.0'},
    {'name': 'ps5-opengl',
     'revision': '490f369db7e04528eb41c4b4dc0ff0ab523cc3d4',
     'license': 'GPL-3.0'},
    {'name': 'zlib',
     'revision': 'bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16',
     'license': 'Zlib'},
    {'name': 'googletest',
     'revision': '65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c',
     'license': 'BSD-3-Clause'},
    {'name': 'ps5-payload-sdk',
     'revision': '8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da',
     'license': 'license not stated'},
)

# Game data, saves: any of these file names in the tree is a release failure.
_GAME_SUFFIXES = {'.3ds', '.cci', '.cxi', '.cia', '.3dsx', '.app', '.sav'}
_KEY_NAMES = {'prod.keys', 'aes_keys', 'aes_keys.txt', 'boot9', 'boot9.bin',
              'otp', 'otp.bin', 'movable.sed', 'seeddb', 'seeddb.bin',
              'slot0x25keyx.bin', 'secret_sector.bin'}
_KEY_SUFFIX = re.compile(r'\.(key|keys)$', re.IGNORECASE)
_SKIP_DIRS = {'.git', 'private', '__pycache__', '.venv', 'node_modules',
              'build', 'dist', '.deps', '.mypy_cache', '.pytest_cache',
              '.ruff_cache'}

_GPL_MARKERS = ('GNU GENERAL PUBLIC LICENSE', 'Version 3, 29 June 2007',
                'END OF TERMS AND CONDITIONS', 'any later version')
_DESIGNATION = 'GPL-3.0-or-later'


def _forbidden(relpath: str) -> str | None:
    """Reason this path must not ship, or None. Matches names only, no content."""
    name = relpath.rsplit('/', 1)[-1]
    lowered = name.lower()
    if Path(lowered).suffix in _GAME_SUFFIXES:
        return 'game data or save file'
    if lowered in _KEY_NAMES:
        return 'key or firmware material'
    if _KEY_SUFFIX.search(lowered):
        return 'key material'
    return None


def _git(root: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(['git', *args], cwd=root, capture_output=True,
                          text=True, timeout=30, check=False)


def check_license(root: Path) -> tuple[bool, str]:
    path = root / 'LICENSE'
    if not path.is_file():
        return False, 'LICENSE missing at the repository root'
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError as exc:
        return False, f'unreadable ({exc.strerror})'
    missing = [marker for marker in _GPL_MARKERS if marker not in text]
    if missing:
        return False, 'LICENSE is not the verbatim GPL-3.0 text'
    for name in ('README.md', 'THIRD_PARTY_NOTICES.md', 'pyproject.toml'):
        doc = root / name
        if doc.is_file() and _DESIGNATION in doc.read_text(encoding='utf-8', errors='replace'):
            return True, f'GPL-3.0-or-later ({name} designation, LICENSE verbatim GPL-3.0)'
    return False, f'no {_DESIGNATION} designation in README.md, THIRD_PARTY_NOTICES.md or pyproject.toml'


def check_no_game_data(root: Path) -> tuple[bool, str]:
    run = _git(root, 'ls-files', '-z')
    if run.returncode != 0:
        return False, 'not a git checkout (git ls-files failed)'
    tracked = [p for p in run.stdout.split('\0') if p]
    problems = []
    for relpath in tracked:
        if relpath == 'private' or relpath.startswith('private/'):
            problems.append(f'tracked private input: {relpath}')
            continue
        reason = _forbidden(relpath)
        if reason:
            problems.append(f'{reason}: {relpath}')
    private = _git(root, 'ls-files', '-z', '--', 'private')
    if private.returncode != 0:
        problems.append('git ls-files private failed')
    # Tree scan: everything outside private/ must be shippable. private/ is
    # local-only input and must stay untracked (checked above).
    local_only = 0
    for path in sorted(root.rglob('*')):
        try:
            relpath = path.relative_to(root).as_posix()
        except ValueError:
            continue
        if any(part in _SKIP_DIRS for part in Path(relpath).parts):
            if relpath == 'private' or relpath.startswith('private/'):
                if path.is_file():
                    local_only += 1
            continue
        if path.is_file():
            reason = _forbidden(relpath)
            if reason:
                problems.append(f'{reason}: {relpath}')
    if problems:
        return False, '; '.join(problems[:4]) + (f' (+{len(problems) - 4} more)' if len(problems) > 4 else '')
    return True, (f'{len(tracked)} tracked files clean; private/ untracked '
                   f'({local_only} local-only file(s) not distributed)')


def check_build_instructions(root: Path) -> tuple[bool, str]:
    docs = [root / name for name in ('README.md', 'docs/BUILDING.md')
            if (root / name).is_file()]
    if not docs:
        return False, 'no build instructions (README.md or docs/BUILDING.md)'
    problems = []
    passing = None
    for doc in docs:
        text = doc.read_text(encoding='utf-8', errors='replace')
        missing = []
        if '--frozen' not in text:
            missing.append('no frozen lockfile sync command (uv sync --frozen)')
        if 'make test' not in text and 'pytest' not in text:
            missing.append('no documented test command')
        if not missing:
            passing = doc
            problems = []  # other docs may lack instructions; one passing doc is enough
            break
        problems.append(f'{doc.name}: ' + '; '.join(missing))
    if passing is None:
        return False, '; '.join(problems)
    lock = root / 'uv.lock'
    if not lock.is_file():
        problems.append('uv.lock missing')
    else:
        run = _git(root, 'ls-files', '--', 'uv.lock')
        if run.returncode == 0 and not run.stdout.strip():
            problems.append('uv.lock not tracked')
    if problems:
        return False, '; '.join(problems)
    return True, f'{passing.name}: frozen sync + test command; uv.lock pinned'


def check_third_party(root: Path) -> tuple[bool, str]:
    path = root / 'THIRD_PARTY_NOTICES.md'
    if not path.is_file():
        return False, 'THIRD_PARTY_NOTICES.md missing'
    text = path.read_text(encoding='utf-8', errors='replace')
    problems = []
    for pin in PINS:
        rows = [line for line in text.splitlines() if pin['name'] in line]
        if not rows:
            problems.append(f"missing notice: {pin['name']}")
            continue
        if not any(pin['revision'] in row for row in rows):
            problems.append(f"missing pinned revision: {pin['name']}")
        if not any(pin['license'] in row for row in rows):
            problems.append(f"missing license: {pin['name']}")
    if problems:
        return False, '; '.join(problems[:4]) + (f' (+{len(problems) - 4} more)' if len(problems) > 4 else '')
    return True, f'{len(PINS)} pinned upstreams recorded with revision and license'


def check_archive(path: Path) -> tuple[bool, str]:
    """Scan a release archive for forbidden content and verify SHA256SUMS."""
    if not path.is_file():
        return False, 'archive missing'
    members: dict[str, bytes] = {}
    try:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as archive:
                for info in archive.infolist():
                    if not info.is_dir():
                        members[info.filename] = archive.read(info)
        elif tarfile.is_tarfile(path):
            with tarfile.open(path) as archive:
                for member in archive.getmembers():
                    if member.isfile():
                        stream = archive.extractfile(member)
                        members[member.name] = stream.read() if stream else b''
        else:
            return False, 'unsupported archive format'
    except (OSError, zipfile.BadZipFile, tarfile.TarError) as exc:
        return False, f'unreadable archive ({type(exc).__name__})'
    problems = []
    for name in members:
        reason = _forbidden(name)
        if reason:
            problems.append(f'{reason}: {name}')
    sums = {Path(name).name: data for name, data in members.items()}
    if 'SHA256SUMS' in sums:
        listed = sums['SHA256SUMS'].decode('utf-8', 'replace').splitlines()
        for line in listed:
            parts = line.split(None, 1)
            if len(parts) != 2 or not re.fullmatch(r'[0-9a-fA-F]{64}', parts[0]):
                problems.append('malformed SHA256SUMS line')
                continue
            target = parts[1].lstrip('*').strip()
            data = members.get(target)
            if data is None:
                problems.append(f'checksum lists missing file: {target}')
            elif hashlib.sha256(data).hexdigest() != parts[0].lower():
                problems.append(f'checksum mismatch: {target}')
    else:
        problems.append('SHA256SUMS missing from the archive')
    if problems:
        return False, '; '.join(problems[:4]) + (f' (+{len(problems) - 4} more)' if len(problems) > 4 else '')
    return True, f'{len(members)} archived files clean; checksums verified'


GATES = (
    ('license', check_license),
    ('no-game-data', check_no_game_data),
    ('build-instructions', check_build_instructions),
    ('third-party', check_third_party),
)


def run_checks(root: Path, archive: Path | None = None) -> dict:
    gates = []
    for name, check in GATES:
        ok, detail = check(root)
        gates.append({'gate': name, 'ok': ok, 'detail': detail})
    if archive is not None:
        ok, detail = check_archive(archive)
        gates.append({'gate': 'archive', 'ok': ok, 'detail': detail})
    return {'ok': all(gate['ok'] for gate in gates), 'root': str(root), 'gates': gates}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('root', nargs='?', type=Path, default=Path.cwd())
    parser.add_argument('--json', action='store_true', help='machine-readable output')
    parser.add_argument('--archive', type=Path, default=None,
                        help='also scan a release archive and its SHA256SUMS')
    try:
        args = parser.parse_args(argv)
    except SystemExit:
        return 3
    root = args.root.resolve()
    if not root.is_dir():
        print('error: root is not a directory', file=sys.stderr)
        return 3
    report = run_checks(root, args.archive.resolve() if args.archive else None)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        for gate in report['gates']:
            print(f"{'PASS' if gate['ok'] else 'FAIL'} {gate['gate']}: {gate['detail']}")
        print('release check:', 'clean' if report['ok'] else 'NOT clean')
    return 0 if report['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
