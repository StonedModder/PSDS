"""Tests for the SMDH reader and the cart art drawn from it."""

import io
import struct
import unittest

from builder.preflight import _Reject  # noqa: F401  (import keeps module import order stable)
from builder import smdh

SHORT = "Alpha Sapphire"
LONG = "Pokemon Alpha Sapphire"
PUBLISHER = "Nintendo"


def build_smdh(*, english=True, icon_colour=(255, 0, 0), magic=b"SMDH", size=smdh.SIZE):
    """A synthetic SMDH block: two named languages and a flat coloured icon."""
    blob = bytearray(size)
    blob[0:4] = magic
    struct.pack_into("<H", blob, 0x04, 0)
    struct.pack_into("<H", blob, 0x06, 0)

    def put(index, short, long_name, publisher):
        at = smdh.TITLES_AT + index * smdh.TITLE_BLOCK
        for offset, text, width in ((0x00, short, 0x80), (0x80, long_name, 0x100),
                                   (0x180, publisher, 0x80)):
            encoded = text.encode("utf-16-le")[: width - 2]
            blob[at + offset: at + offset + len(encoded)] = encoded

    if english:
        put(1, SHORT, LONG, PUBLISHER)
    put(2, "Alpha Saphir", "Pokemon Alpha Saphir", "Nintendo")

    r, g, b = icon_colour
    word = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    for i in range(smdh.ICON_SIZE * smdh.ICON_SIZE):
        struct.pack_into("<H", blob, smdh.ICON_LARGE_AT + i * 2, word)
    return bytes(blob)


class ReadTests(unittest.TestCase):
    def test_reads_titles_and_icon(self):
        found = smdh.read_smdh(build_smdh())
        self.assertEqual(found.titles["en"].short, SHORT)
        self.assertEqual(found.titles["en"].long, LONG)
        self.assertEqual(found.titles["en"].publisher, PUBLISHER)
        self.assertEqual(found.titles["fr"].short, "Alpha Saphir")
        self.assertEqual(found.icon.width, 48)
        self.assertEqual(len(found.icon.rows), 48)
        self.assertEqual(found.icon.rows[0][0], (255, 0, 0))

    def test_title_prefers_english_then_falls_back(self):
        found = smdh.read_smdh(build_smdh())
        self.assertEqual(found.title("en").short, SHORT)
        self.assertEqual(found.title("de").short, SHORT)  # empty -> first filled
        no_english = smdh.read_smdh(build_smdh(english=False))
        self.assertEqual(no_english.title("de").short, "Alpha Saphir")

    def test_rejects_bad_input(self):
        with self.assertRaises(smdh.SmdhError):
            smdh.read_smdh(b"")
        blank = smdh.read_smdh(b"SMDH" + bytes(smdh.SIZE - 4))
        self.assertEqual(blank.title().short, "")  # a valid block may carry no titles
        with self.assertRaises(smdh.SmdhError):
            smdh.read_smdh(build_smdh(magic=b"SMDX"))

    def test_dominant_colour_ignores_black(self):
        found = smdh.read_smdh(build_smdh(icon_colour=(0, 0, 255)))
        self.assertEqual(found.icon.dominant(), (0, 0, 255))


class ArtTests(unittest.TestCase):
    def test_art_is_a_png_of_the_requested_size(self):
        from PIL import Image

        found = smdh.read_smdh(build_smdh())
        for size in (256, 384):
            data = smdh.art(found, size)
            self.assertTrue(data.startswith(b"\x89PNG"))
            image = Image.open(io.BytesIO(data))
            self.assertEqual(image.size, (size, size))

    def test_art_uses_the_icon_colour(self):
        from PIL import Image

        found = smdh.read_smdh(build_smdh(icon_colour=(0, 200, 0)))
        image = Image.open(io.BytesIO(smdh.art(found, 256))).convert("RGB")
        # the band along the bottom carries the dominant tone
        band = image.getpixel((image.width // 2, image.height - 20))
        self.assertGreater(band[1], band[0])
        self.assertGreater(band[1], band[2])

    def test_describe_has_no_paths_or_digest(self):
        found = smdh.read_smdh(build_smdh())
        entry = smdh.describe(found)
        self.assertEqual(entry["title"], SHORT)
        self.assertEqual(entry["subtitle"], PUBLISHER)
        self.assertRegex(str(entry["tone"]), r"^#[0-9a-f]{6}$")
        self.assertEqual(set(entry), {"title", "subtitle", "tone"})


if __name__ == "__main__":
    unittest.main()
