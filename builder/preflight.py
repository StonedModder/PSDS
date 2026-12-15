"""Read-only structural preflight for one locally supplied 3DS image.

This is a bounded header/consistency check, not authentication and not a
playability claim: it never extracts, decrypts, executes or publishes anything,
never needs keys, and reports only ``ok``/``format``/``verified`` plus a short
fixed error string. No filename, path, game ID, digest or file byte is returned.

Layouts follow 3dbrew (NCSD, NCCH, CIA, 3DSX_Format pages), cross-checked against
GodMode9's validators at commit a8cf4fe78c3c03b606fbd3fb4f9258e107348ddf.
"""

from contextlib import contextmanager
import hashlib
import hmac
import os
from pathlib import Path
import re
import stat
import struct


_SUFFIXES = {
    ".3ds": "NCSD",
    ".cci": "NCSD",
    ".cxi": "NCCH",
    ".cia": "CIA",
    ".3dsx": "3DSX",
}
# Real dump names contain spaces, dots and parentheses; separators never do.
_ALIAS = re.compile(r"[A-Za-z0-9][A-Za-z0-9 ._()+&,'!#%@~\[\]-]{0,199}")
_DIGEST = re.compile(rb"[a-fA-F0-9]{64}(?:\r?\n)?")
_UNIT = 0x200  # The 3DS media unit used by NCSD/NCCH offsets and sizes.
_LIMIT = 8 << 30  # Refuse to even hash more than this, so a scan stays bounded.


class _Reject(Exception):
    """Fixed, non-identifying message; nothing derived from the input goes in."""


def _valid(condition):
    if not condition:
        raise _Reject("invalid image")


def _flags(directory=False):
    """Refuse to run anywhere the no-follow/dir-fd guarantees are unavailable."""
    names = ("O_NOFOLLOW", "O_NONBLOCK") + (("O_DIRECTORY",) if directory else ())
    values = [getattr(os, name, None) for name in names]
    if not all(isinstance(value, int) for value in values):
        raise _Reject("unsupported host")
    if os.open not in os.supports_dir_fd or os.stat not in os.supports_dir_fd:
        raise _Reject("unsupported host")
    return os.O_RDONLY | sum(values)


@contextmanager
def _directory(root):
    """Walk to the operator-named directory without following any symlink."""
    flags = _flags(directory=True)
    fd = os.open(root.anchor or ".", flags)
    try:
        for part in root.parts[bool(root.anchor):]:
            child = os.open(part, flags, dir_fd=fd)
            os.close(fd)
            fd = child
        yield fd
    finally:
        os.close(fd)


def _select(directory, alias):
    """Resolve exactly one supported direct child, or reject."""
    found = []
    for suffix, fmt in _SUFFIXES.items():
        try:
            info = os.stat(alias + suffix, dir_fd=directory, follow_symlinks=False)
        except FileNotFoundError:
            continue
        found.append((alias + suffix, fmt, info))
    if len(found) != 1:
        raise _Reject("ambiguous image" if found else "missing image")
    return found[0]


def _unchanged(before, after):
    """Identity, size and timestamp triple: the cheapest stable snapshot."""
    if (not os.path.samestat(before, after) or before.st_size != after.st_size
            or before.st_mtime_ns != after.st_mtime_ns
            or before.st_ctime_ns != after.st_ctime_ns):
        raise _Reject("input changed")


@contextmanager
def _regular(directory, name, info):
    """Open a plain file read-only and prove it is the same file afterwards."""
    if not stat.S_ISREG(info.st_mode):
        raise _Reject("not regular")
    fd = os.open(name, _flags(), dir_fd=directory)
    try:
        _unchanged(info, os.fstat(fd))
        yield fd
        _unchanged(info, os.fstat(fd))
        _unchanged(info, os.stat(name, dir_fd=directory, follow_symlinks=False))
    finally:
        os.close(fd)


def _homebrew(header, size):
    """3DSX: header 0x20, relocation table headers, segments, tables, SMDH, RomFS."""
    magic, length, reloc, version, flags, code, ro, data, bss = struct.unpack_from(
        "<4sHH6I", header)
    _valid(magic == b"3DSX" and length in (32, 44) and reloc == 8)
    _valid(version == flags == 0 and code and bss <= data)
    counts = struct.unpack_from("<6I", header, length)  # Three relocation tables.
    end = length + 24 + code + ro + data - bss + 4 * sum(counts)
    if length == 32:
        _valid(end == size)
        return
    icon, amount, rom = struct.unpack_from("<III", header, 32)
    _valid(icon == end)
    padded = (icon + amount + 3) & ~3
    if rom:
        _valid(rom == padded and rom < size)
    else:
        _valid(amount and padded == size)


def _regions(header, offsets, first, limit, required):
    """Check media-unit regions: inside the image, ascending, non-overlapping."""
    last = first
    for offset in offsets:
        start, length = struct.unpack_from("<II", header, offset)
        if not length:
            _valid(not start and offset != required)
            continue
        _valid(last <= start and start + length <= limit)
        last = start + length


def _cxi(header, size):
    """NCCH: header 0x200, extended header, then plain/logo/ExeFS/RomFS regions."""
    magic, units = struct.unpack_from("<4sI", header, 0x100)
    _valid(magic == b"NCCH" and units and units * _UNIT == size)
    _valid(header[0x18D] & 2)  # Content form type: 2 or 3 means executable.
    extended = struct.unpack_from("<I", header, 0x180)[0]
    _valid(extended in (0x400, 0x800))
    _regions(header, (0x190, 0x198, 0x1A0, 0x1B0), 1 + extended // _UNIT,
             units, 0x1A0)
    for offset in (0x1A4, 0x1B4):  # ExeFS and RomFS hash region sizes.
        length, hashed = struct.unpack_from("<II", header, offset)
        _valid(hashed <= length)


def _cart(header, size):
    """NCSD: header plus up to eight NCCH partitions, each offset/length in units."""
    magic, units, media = struct.unpack_from("<4sIQ", header, 0x100)
    _valid(magic == b"NCSD" and units * _UNIT == size and media)
    _valid(header[0x110:0x118] == bytes(8))  # NAND layouts are not game images.
    _regions(header, range(0x120, 0x160, 8), 32, units, 0x120)


def _archive(header, size):
    """CIA: 0x2020 header, then 64-byte aligned certificate, ticket, TMD, content."""
    length, cert, ticket, tmd, meta, content = struct.unpack_from(
        "<I4x4IQ", header)
    # Type/version are not constrained: 3dbrew documents no valid set for them.
    _valid(length == 0x2020)
    _valid(cert == 0xA00 and ticket == 0x350 and meta in (0, 0x3AC0) and content)
    chunks, remainder = divmod(tmd - 0xB04, 0x30)
    present = sum(byte.bit_count() for byte in header[32:length])
    _valid(not remainder and 0 < present <= chunks <= 1024)
    start = sum((n + 63) & ~63 for n in (length, cert, ticket, tmd))
    end = start + content
    if meta:
        end = ((end + 63) & ~63) + meta
    _valid(end == size)


def _inspect(fd, fmt, size):
    """Read just enough of the header for the format, never the whole image."""
    _valid(0 < size <= _LIMIT)
    budget = {"3DSX": 68, "NCSD": _UNIT, "NCCH": _UNIT, "CIA": 0x2020}[fmt]
    header = os.pread(fd, min(size, budget), 0)
    _valid(len(header) == min(size, budget))
    try:
        if fmt == "NCSD":
            _cart(header, size)
        elif fmt == "NCCH":
            _cxi(header, size)
        elif fmt == "3DSX":
            _homebrew(header, size)
        else:
            _archive(header, size)
    except struct.error:
        raise _Reject("invalid image") from None


def _verify(directory, name, fd, size):
    """Compare a streamed SHA-256 with the private <image>.sha256 sidecar."""
    side = name + ".sha256"
    try:
        info = os.stat(side, dir_fd=directory, follow_symlinks=False)
    except FileNotFoundError:
        raise _Reject("missing checksum") from None
    with _regular(directory, side, info) as checksum:
        if not 64 <= info.st_size <= 66:
            raise _Reject("invalid checksum")
        expected = os.read(checksum, 67)
        if len(expected) != info.st_size or not _DIGEST.fullmatch(expected):
            raise _Reject("invalid checksum")
        digest = hashlib.sha256()
        remaining = size
        while remaining:
            block = os.read(fd, min(1 << 20, remaining))
            if not block:
                raise _Reject("input changed")
            digest.update(block)
            remaining -= len(block)
        if not hmac.compare_digest(digest.hexdigest().encode("ascii"),
                                   expected[:64].lower()):
            raise _Reject("checksum mismatch")


def inspect_game(root: Path, alias: str, *, verify: bool = False) -> dict:
    """Inspect ``<root>/<alias><suffix>``; see the module docstring for limits.

    ``verify`` additionally requires the private ``<alias><suffix>.sha256``
    sidecar (64 hex digits, optional newline). The digest itself is never
    returned; ``verified`` is true only when that comparison matched.
    """
    failure = {"ok": False, "verified": False}
    try:
        if not isinstance(root, Path) or not isinstance(verify, bool):
            raise _Reject("invalid request")
        if not isinstance(alias, str) or not _ALIAS.fullmatch(alias):
            raise _Reject("invalid alias")
        with _directory(root) as directory:
            name, fmt, info = _select(directory, alias)
            with _regular(directory, name, info) as fd:
                _inspect(fd, fmt, info.st_size)
                failure["format"] = fmt
                if verify:
                    _verify(directory, name, fd, info.st_size)
                with _directory(root) as current:
                    if not os.path.samestat(os.fstat(directory),
                                            os.fstat(current)):
                        raise _Reject("input changed")
                _unchanged(info, _select(directory, alias)[2])
                return {"ok": True, "format": fmt, "verified": bool(verify)}
    except _Reject as exc:
        return {**failure, "error": str(exc)}
    except (OSError, ValueError, struct.error):
        return {**failure, "error": "input unavailable"}
