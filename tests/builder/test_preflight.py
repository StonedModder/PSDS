import hashlib
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

from builder.preflight import inspect_game


def homebrew(code=4, ro=0, data=8, bss=8, counts=(0,) * 6):
    segments = max(0, code + ro + data - bss + 4 * sum(counts))
    return (struct.pack("<4sHH6I", b"3DSX", 32, 8, 0, 0, code, ro, data, bss) +
            struct.pack("<6I", *counts) + bytes(segments))


class PreflightTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.alias = "Private_1-test"
        self.image = self.root / (self.alias + ".3dsx")

    def success(self, fmt, verify=False):
        result = inspect_game(self.root, self.alias, verify=verify)
        self.assertEqual(json.loads(json.dumps(result)),
                         {"ok": True, "format": fmt, "verified": verify})

    def test_basic_homebrew(self):
        self.image.write_bytes(homebrew())
        self.success("3DSX")

    def reject(self, error=None, **options):
        result = inspect_game(**{"root": self.root, "alias": self.alias, **options})
        if error:
            self.assertEqual(result.get("error"), error)
        self.assertIs(result["ok"], False)
        self.assertIs(result["verified"], False)
        self.assertRegex(result["error"], r"^[a-z ]{1,48}$")
        self.assertLessEqual(result.keys(), {"ok", "verified", "error", "format"})
        self.assertNotIn(self.alias, json.dumps(result))
        self.assertNotIn(str(self.root), json.dumps(result))

    def test_real_dump_name_is_accepted(self):
        self.reject(error="missing image",
                    alias="Pokemon Alpha Sapphire (USA) (En,Ja,Fr,De,Es,It,Ko) (Rev 2)")

    def test_only_simple_alias(self):
        self.image.write_bytes(homebrew())
        for alias in ("./" + self.alias, str(self.image.with_suffix("")), "x\\y",
                      "", "..", ".", "a/b", "-a", "a" * 201, "a\0", "α", b"a", None, 1):
            with self.subTest(alias=alias):
                self.reject(alias=alias)

    def test_direct_unique_regular_file_only(self):
        self.reject()
        sub = self.root / "sub"
        sub.mkdir()
        nested = sub / self.image.name
        nested.write_bytes(homebrew())
        self.reject()
        self.image.symlink_to(nested)
        self.reject()
        self.image.unlink()
        self.image.mkdir()
        self.reject(error="not regular")
        self.image.rmdir()
        os.mkfifo(self.image)
        self.reject(error="not regular")
        self.image.unlink()
        self.image.write_bytes(homebrew())
        link = self.root / "link"
        link.symlink_to(self.root)
        self.reject(root=link)
        self.reject(root=link / "sub")
        other = self.image.with_suffix(".cia")
        other.symlink_to(self.root / "absent")
        self.reject()
        other.unlink()
        other.touch()
        self.reject(error="ambiguous image")

    def test_3dsx_bounds(self):
        good = homebrew()
        self.image.write_bytes(good)
        self.success("3DSX")
        extended = (good[:4] + struct.pack("<H", 44) + good[6:32] +
                    struct.pack("<III", 72, 4, 76) + good[32:] + bytes(8))
        self.image.write_bytes(extended)
        self.success("3DSX")
        romfs_only = (good[:4] + struct.pack("<H", 44) + good[6:32] +
                      struct.pack("<III", 72, 0, 72) + good[32:] + bytes(8))
        self.image.write_bytes(romfs_only)
        self.success("3DSX")
        self.image.write_bytes(romfs_only[:-8])
        self.reject()
        misplaced = (good[:4] + struct.pack("<H", 44) + good[6:32] +
                     struct.pack("<III", 68, 4, 0) + bytes(24) + bytes(4))
        self.image.write_bytes(misplaced)
        self.reject()
        for data in (b"", good[:32], good[:-1], good + b"x", extended[:-4],
                     b"xxxx" + good[4:], good[:28] + bytes([9]) + good[29:],
                     good[:6] + struct.pack("<H", 4) + good[8:],
                     homebrew(code=0, data=0, bss=0),
                     homebrew(code=4, data=8, bss=36)):
            with self.subTest(size=len(data), data=data[:32]):
                self.image.write_bytes(data)
                self.reject()
        for offset, value in ((32, 68), (36, 0), (40, 0)):
            bad = bytearray(extended)
            struct.pack_into("<I", bad, offset, value)
            self.image.write_bytes(bad)
            self.reject()

    def test_appended_bytes_rejected(self):
        self.image.write_bytes(homebrew())
        with self.image.open("r+b") as stream:
            stream.truncate((8 << 30) + 1)
        self.reject()

    def test_cxi_requires_executable_form_and_bounded_regions(self):
        path = self.image.with_suffix(".cxi")
        image = bytearray(6 * 512)
        struct.pack_into("<4sI", image, 0x100, b"NCCH", 6)
        struct.pack_into("<I", image, 0x180, 0x400)
        image[0x18D] = 2
        struct.pack_into("<II", image, 0x1A0, 5, 1)
        path.write_bytes(image)
        self.success("NCCH")
        for offset, value in ((0x100, 0), (0x104, 5), (0x180, 0), (0x180, 0x500),
                              (0x18D, 1), (0x1A0, 2), (0x1A4, 2), (0x1A4, 0),
                              (0x1B0, 6), (0x1B4, 1)):
            bad = image.copy()
            bad[offset:offset + 4] = value.to_bytes(4, "little")
            path.write_bytes(bad)
            self.reject()
        path.write_bytes(image[:-1])
        self.reject()
        path.write_bytes(homebrew())
        self.reject()

    def test_cxi_exefs_hash_region_within_declared_size(self):
        path = self.image.with_suffix(".cxi")
        image = bytearray(8 * 512)
        struct.pack_into("<4sI", image, 0x100, b"NCCH", 8)
        struct.pack_into("<I", image, 0x180, 0x400)
        image[0x18D] = 2
        struct.pack_into("<II", image, 0x190, 5, 1)
        struct.pack_into("<II", image, 0x1A0, 6, 2)
        struct.pack_into("<I", image, 0x1A8, 2)
        path.write_bytes(image)
        self.success("NCCH")
        struct.pack_into("<I", image, 0x1A8, 3)
        path.write_bytes(image)
        self.reject()

    def test_ncsd_partition_bounds_and_media_type(self):
        image = bytearray(40 * 512)
        struct.pack_into("<4sIQ", image, 0x100, b"NCSD", 40, 123)
        struct.pack_into("<4I", image, 0x120, 32, 6, 38, 2)
        for suffix in (".3ds", ".cci"):
            path = self.image.with_suffix(suffix)
            path.write_bytes(image)
            self.success("NCSD")
            for offset, value in ((0x100, 0), (0x104, 41), (0x108, 0), (0x110, 1),
                                  (0x120, 1), (0x124, 0), (0x128, 37), (0x12C, 3)):
                bad = image.copy()
                bad[offset] = value
                path.write_bytes(bad)
                self.reject()
            path.write_bytes(image[:-1])
            self.reject()
            path.unlink()

    def test_cia_section_alignment_index_and_length(self):
        path = self.image.with_suffix(".cia")
        image = bytearray(0x2040 + 0xA00 + 0x380 + 0xB40 + 65)
        struct.pack_into("<IHH4IQ", image, 0, 0x2020, 0, 0, 0xA00, 0x350, 0xB34, 0, 65)
        image[32] = 128
        path.write_bytes(image)
        self.success("CIA")
        for offset in (0, 8, 12, 16, 20, 24, 32):
            bad = image.copy()
            bad[offset] ^= 128
            path.write_bytes(bad)
            self.reject()
        path.write_bytes(image[:-1])
        self.reject()
        struct.pack_into("<I", image, 20, 0x3AC0)
        path.write_bytes(image + bytes(63 + 0x3AC0))
        self.success("CIA")
        aligned = bytearray(0x3941)
        struct.pack_into("<IHH4IQ", aligned, 0, 0x2040, 0, 0, 0xA00, 0x350, 0xB34,
                         0, 65)
        aligned[32] = 128
        path.write_bytes(aligned)
        self.reject()

    def test_cia_header_fields_pinned_when_total_size_matches(self):
        path = self.image.with_suffix(".cia")
        cases = ((0x980, 0x350, 0xB34, 0, 65), (0xA00, 0x310, 0xB34, 0, 65),
                 (0xA00, 0x350, 0xB04, 0, 65), (0xA00, 0x350, 0xB34, 0x40, 1))
        for cert, ticket, tmd, meta, content in cases:
            start = sum((n + 63) & ~63 for n in (0x2020, cert, ticket, tmd))
            image = bytearray(start + content + ((meta + 63) & ~63 if meta else 0))
            struct.pack_into("<IHH4IQ", image, 0, 0x2020, 0, 0, cert, ticket, tmd,
                             meta, content)
            image[32] = 128
            path.write_bytes(image)
            with self.subTest(cert=cert, ticket=ticket, tmd=tmd, meta=meta):
                self.reject()

    def test_oversized_file_rejected(self):
        good = homebrew()
        self.image.write_bytes(good)
        extended = (good[:4] + struct.pack("<H", 44) + good[6:32] +
                    struct.pack("<III", 72, 4, 76) + good[32:] + bytes(8))
        self.image.write_bytes(extended)
        with self.image.open("r+b") as stream:
            stream.truncate((8 << 30) + 1)
        self.reject()

    def test_short_read_is_an_invalid_image(self):
        self.image.write_bytes(homebrew())
        for data in (b"", homebrew()[:10]):
            with self.subTest(data=data), patch("os.pread", return_value=data):
                result = inspect_game(self.root, self.alias)
                self.assertEqual(result["error"], "invalid image")

    def test_unsupported_dir_fd_support(self):
        self.image.write_bytes(homebrew())
        with patch("os.supports_dir_fd", set()):
            self.reject(error="unsupported host")

    def test_private_sidecar_only_when_requested(self):
        self.image.write_bytes(homebrew())
        side = self.image.with_suffix(".3dsx.sha256")
        digest = hashlib.sha256(homebrew()).hexdigest().encode()
        self.reject(verify=True)
        side.symlink_to(self.image)
        self.reject(verify=True)
        self.success("3DSX")
        side.unlink()
        for bad in (b"0" * 64, b"z" * 64, digest + b"  name", digest * 2, digest[:-1]):
            side.write_bytes(bad)
            self.reject(verify=True)
        for good in (digest, digest.upper() + b"\n", digest + b"\r\n"):
            side.write_bytes(good)
            self.success("3DSX", verify=True)

    def test_streamed_comparison_includes_tail(self):
        image = bytearray(homebrew())
        image.extend(bytes(2 << 20))
        struct.pack_into("<I", image, 16, 4 + (2 << 20))
        self.image.write_bytes(image)
        side = self.image.with_suffix(".3dsx.sha256")
        side.write_text(hashlib.sha256(image).hexdigest(), encoding="ascii")
        self.success("3DSX", verify=True)
        image[-1] ^= 1
        self.image.write_bytes(image)
        self.reject(verify=True)

    def test_reject_changes_during_inspection(self):
        original = os.pread
        replacement = self.root / "replacement"
        replacement.write_bytes(homebrew())

        def changed(*args):
            data = original(*args)
            change()
            return data

        for change in (lambda: self.image.write_bytes(homebrew()[:-1] + b"x"),
                       lambda: replacement.replace(self.image),
                       lambda: self.image.with_suffix(".cia").touch()):
            self.image.write_bytes(homebrew())
            with self.subTest(change=change), patch("os.pread", changed):
                self.reject()

    def test_reject_sidecar_replaced_during_hash(self):
        self.image.write_bytes(homebrew())
        side = self.image.with_suffix(".3dsx.sha256")
        side.write_text(hashlib.sha256(homebrew()).hexdigest(), encoding="ascii")
        original = os.read

        def changed(*args):
            data = original(*args)
            if data == homebrew():
                side.unlink()
            return data

        with patch("os.read", changed):
            self.reject(verify=True)

    def test_wrong_argument_types_fail_closed(self):
        self.image.write_bytes(homebrew())
        self.reject(root=None)
        self.reject(verify=0)

    def test_format_available_if_checksum_missing(self):
        self.image.write_bytes(homebrew())
        self.assertEqual(inspect_game(self.root, self.alias, verify=True),
                         {"ok": False, "verified": False, "format": "3DSX",
                          "error": "missing checksum"})

    def test_directory_replacement(self):
        folder = self.root / "folder"
        folder.mkdir()
        (folder / self.image.name).write_bytes(homebrew())
        original = os.pread

        def swap(*args):
            folder.rename(self.root / "moved")
            folder.mkdir()
            return original(*args)

        with patch("os.pread", swap):
            self.reject(root=folder)

    def test_read_only_header_budget(self):
        self.image.write_bytes(homebrew() + bytes(10000))
        with patch("os.pread", wraps=os.pread) as read:
            self.reject()
            self.assertLessEqual(read.call_args.args[1], 68)

    def test_unsupported_host_fails_closed(self):
        self.image.write_bytes(homebrew())
        with patch("os.O_NOFOLLOW", None):
            self.reject(error="unsupported host")

    def test_out_of_order_partitions(self):
        image = bytearray(40 * 512)
        struct.pack_into("<4sIQ", image, 0x100, b"NCSD", 40, 123)
        struct.pack_into("<4I", image, 0x120, 38, 2, 32, 6)
        self.image.with_suffix(".3ds").write_bytes(image)
        self.reject()

    def test_never_writes_or_leaks(self):
        self.image.write_bytes(homebrew())
        side = self.image.with_suffix(".3dsx.sha256")
        side.write_text(hashlib.sha256(homebrew()).hexdigest(), encoding="ascii")
        before = (self.image.stat().st_mtime_ns, self.image.read_bytes(),
                  side.read_bytes(), sorted(os.listdir(self.root)))
        result = inspect_game(self.root, self.alias, verify=True)
        after = (self.image.stat().st_mtime_ns, self.image.read_bytes(),
                 side.read_bytes(), sorted(os.listdir(self.root)))
        self.assertEqual(before, after)
        self.assertEqual(set(result), {"ok", "format", "verified"})
        self.assertNotIn(hashlib.sha256(homebrew()).hexdigest(), json.dumps(result))
        self.assertNotIn(self.image.name, json.dumps(result))

    def test_sidecar_alone_does_not_supply_an_image(self):
        self.image.with_suffix(".3dsx.sha256").write_text("0" * 64, encoding="ascii")
        self.reject(verify=True, error="missing image")

    def test_maximum_alias_length_is_accepted(self):
        self.alias = "a" * 64
        self.image = self.root / (self.alias + ".3dsx")
        self.image.write_bytes(homebrew())
        self.success("3DSX")

    def test_ambiguous_valid_images_are_named_as_such(self):
        self.image.write_bytes(homebrew())
        other = self.image.with_suffix(".cci")
        image = bytearray(40 * 512)
        struct.pack_into("<4sIQ", image, 0x100, b"NCSD", 40, 123)
        struct.pack_into("<4I", image, 0x120, 32, 6, 38, 2)
        other.write_bytes(image)
        self.reject(error="ambiguous image")
        other.unlink()
        self.success("3DSX")

    def test_case_sensitive_suffix_is_ignored(self):
        self.image.with_suffix(".3DS").write_bytes(homebrew())
        self.reject(error="missing image")

    def test_cross_format_content_rejected(self):
        self.image.with_suffix(".cia").write_bytes(homebrew())
        self.reject()
        self.image.with_suffix(".cia").unlink()
        self.image.with_suffix(".3dsx").write_bytes(bytes(68))
        self.reject()

    def test_tiny_files_are_invalid_not_broken(self):
        for suffix, data in ((".cia", b"\0"), (".3dsx", b"3DSX"), (".cxi", bytes(8)),
                             (".3ds", bytes(300))):
            self.image.with_suffix(suffix).write_bytes(data)
            with self.subTest(suffix=suffix):
                self.reject(error="invalid image")
            self.image.with_suffix(suffix).unlink()