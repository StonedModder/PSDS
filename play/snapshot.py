"""Guest-state snapshots: exact resume, durable or in memory (E01-E03).

A snapshot is the guest's complete state at a frame boundary - its memory
image plus its service state (the HID page ring, timers, whatever services
hold) - so a game can be resumed exactly where it stopped.  Experimental
and distinct from ordinary saves (23-Play E01): it never touches
``/data/PSDS/saves``, and a checkpoint is never treated as the only copy of
progress.

File format (little-endian)::

    0x00  8   magic b"PSDSNAP\\x01"
    0x08  4   u32 header length
    0x0C  4   u32 payload length
    0x10  H   header: JSON (format, frame, fingerprint, abi, memory length,
              service offsets/lengths, sha256 of the payload)
    ...   P   payload: memory image followed by the service blobs

Every load verifies magic, lengths, the payload sha256 and the snapshot's
fingerprint and ABI version against the game it is loaded into: a corrupt
or truncated file (the interrupted write of E03) is rejected without
changing anything, and a snapshot from different content or a different
runtime version is rejected as a mismatch (E02).  Writes are atomic
(temp file + rename), so an interrupted save leaves the previous snapshot
intact.
"""

from __future__ import annotations

import hashlib
import json
import os
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Protocol

MAGIC = b"PSDSNAP\x01"
ABI = 1  # snapshot layout version; bump on any format change


class SnapshotError(Exception):
    pass


class SnapshotCorrupt(SnapshotError):
    pass


class SnapshotMismatch(SnapshotError):
    pass


@dataclass(frozen=True)
class GuestState:
    """A guest's whole state at a frame boundary."""

    frame: int
    memory: bytes
    services: dict[str, bytes]

    def digest(self) -> str:
        h = hashlib.sha256()
        h.update(struct.pack("<Q", self.frame))
        h.update(self.memory)
        for name in sorted(self.services):
            h.update(name.encode())
            h.update(self.services[name])
        return h.hexdigest()


class StatefulGuest(Protocol):
    """What persistence needs from a guest."""

    def dump_state(self) -> GuestState: ...

    def restore_state(self, state: GuestState) -> None: ...


def encode(state: GuestState, *, fingerprint: str, abi: int = ABI) -> bytes:
    """Serialise a snapshot with its identity and integrity header."""
    services = {name: state.services[name] for name in sorted(state.services)}
    header = {
        "format": 1,
        "abi": abi,
        "frame": state.frame,
        "fingerprint": fingerprint,
        "memory_len": len(state.memory),
        "services": {},
        "payload_sha256": "",
    }
    payload = bytearray(state.memory)
    for name, blob in services.items():
        header["services"][name] = {"offset": len(payload), "length": len(blob)}
        payload += blob
    header["payload_sha256"] = hashlib.sha256(payload).hexdigest()
    raw_header = json.dumps(header, sort_keys=True).encode()
    return MAGIC + struct.pack("<II", len(raw_header), len(payload)) + raw_header + bytes(payload)


def decode(blob: bytes, *, fingerprint: str, abi: int = ABI) -> GuestState:
    """Parse and verify a snapshot; reject corruption and mismatches."""
    if len(blob) < 16 or blob[:8] != MAGIC:
        raise SnapshotCorrupt("not a PSDS snapshot")
    header_len, payload_len = struct.unpack_from("<II", blob, 8)
    start, end = 16, 16 + header_len
    if header_len == 0 or end + payload_len != len(blob):
        raise SnapshotCorrupt("truncated snapshot")
    try:
        header = json.loads(blob[start:end].decode())
    except (ValueError, UnicodeDecodeError) as exc:
        raise SnapshotCorrupt("unreadable snapshot header") from exc
    if header.get("format") != 1 or header.get("abi") != abi:
        raise SnapshotMismatch(f"snapshot ABI {header.get('abi')!r} != {abi}")
    if header.get("fingerprint") != fingerprint:
        raise SnapshotMismatch("snapshot belongs to different game content")
    payload = blob[end:end + payload_len]
    if hashlib.sha256(payload).hexdigest() != header.get("payload_sha256"):
        raise SnapshotCorrupt("snapshot payload checksum mismatch")
    memory_len = header.get("memory_len")
    if not isinstance(memory_len, int) or memory_len > len(payload):
        raise SnapshotCorrupt("bad memory length")
    services: dict[str, bytes] = {}
    for name, span in header.get("services", {}).items():
        offset, length = span.get("offset"), span.get("length")
        if not isinstance(offset, int) or not isinstance(length, int) \
                or offset < memory_len or offset + length > len(payload):
            raise SnapshotCorrupt(f"bad service span: {name}")
        services[name] = payload[offset:offset + length]
    return GuestState(frame=header["frame"], memory=payload[:memory_len], services=services)


class SnapshotStore:
    """Where snapshots live: a directory (durable) or plain memory.

    Keys are safe names; each write is atomic so a crash mid-save keeps the
    previous snapshot.
    """

    def __init__(self, directory: Path | None = None) -> None:
        if directory is not None:
            self.directory = Path(directory)
            self.directory.mkdir(parents=True, exist_ok=True)
        else:
            self.directory = None
        self._memory: dict[str, bytes] = {}

    def _check(self, key: str) -> str:
        if not key or "/" in key or "\\" in key or "\0" in key or len(key) > 64:
            raise SnapshotError(f"unsafe snapshot key: {key!r}")
        return key

    def save(self, key: str, state: GuestState, *, fingerprint: str) -> None:
        key = self._check(key)
        blob = encode(state, fingerprint=fingerprint)
        self._memory[key] = blob
        if self.directory is not None:
            path = self.directory / f"{key}.snap"
            tmp = path.with_name(path.name + ".tmp")
            tmp.write_bytes(blob)
            os.replace(tmp, path)

    def load(self, key: str, *, fingerprint: str, abi: int = ABI) -> GuestState:
        key = self._check(key)
        blob: bytes | None
        if self.directory is not None:
            # Durable store: the file is the truth - a corrupt one must surface.
            path = self.directory / f"{key}.snap"
            blob = path.read_bytes() if path.is_file() else None
        else:
            blob = self._memory.get(key)
        if blob is None:
            raise SnapshotCorrupt(f"no snapshot: {key}")
        return decode(blob, fingerprint=fingerprint, abi=abi)

    def discard(self, key: str) -> None:
        key = self._check(key)
        self._memory.pop(key, None)
        if self.directory is not None:
            path = self.directory / f"{key}.snap"
            if path.is_file():
                path.unlink()
