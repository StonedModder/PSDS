"""Read a game's SMDH icon and titles, and draw cover art from it.

The SMDH block lives in a game's ExeFS (``ExeFS:/icon``) and is also what CIA
metadata carries. After a game has been processed, this is the authoritative
source for the cart's own art and name, so the coverflow draws what the game
ships rather than anything fetched or invented.

Layout (3dbrew, "SMDH"), all little endian, total 0x36c0 bytes:

   0x00  magic "SMDH"
   0x04  version u16
   0x06  reserved u16
   0x08  16 title blocks, 0x200 each: short 0x80, long 0x100, publisher 0x80
         (UTF-16LE, NUL padded), 1 = Japanese, 2 = English, ...
   0x2008  application settings, 0x30
   0x2038  reserved, 8
   0x2040  24x24 icon, 0x480, RGB565
   0x24c0  48x48 icon, 0x1200, RGB565

Only the 48x48 icon is used: it is the one the home menu shows, and it is the
only picture of the cart a game actually carries.
"""

from __future__ import annotations

import io
import struct
from dataclasses import dataclass
from typing import Final

MAGIC: Final = b"SMDH"
SIZE: Final = 0x36C0
TITLES_AT: Final = 0x08
TITLE_BLOCK: Final = 0x200
ICON_SMALL_AT: Final = 0x2040
ICON_SMALL_SIZE: Final = 0x480
ICON_LARGE_AT: Final = 0x24C0
ICON_LARGE_SIZE: Final = 0x1200
ICON_SIZE: Final = 48

# Index into the sixteen title blocks: 1 = Japanese, 2 = English, ...
LANGUAGES: Final = (
    "ja", "en", "fr", "de", "it", "es", "zh-Hans", "ko",
    "nl", "pt", "ru", "zh-Hant", "x13", "x14", "x15", "x16",
)


class SmdhError(ValueError):
    """The bytes are not an SMDH block this module can read."""


@dataclass(frozen=True)
class Titles:
    """One language's three strings, empty when the game did not set them."""

    short: str
    long: str
    publisher: str


@dataclass(frozen=True)
class Icon:
    """A 48x48 icon as rows of RGB triples."""

    width: int
    height: int
    rows: tuple[tuple[tuple[int, int, int], ...], ...]

    def dominant(self) -> tuple[int, int, int]:
        """The band's colour: the mean of the pixels that are not near-black."""
        total = [0, 0, 0]
        count = 0
        for row in self.rows:
            for r, g, b in row:
                if r + g + b < 40:
                    continue
                total[0] += r
                total[1] += g
                total[2] += b
                count += 1
        if not count:
            return (32, 32, 40)
        return (total[0] // count, total[1] // count, total[2] // count)


@dataclass(frozen=True)
class Smdh:
    titles: dict[str, Titles]
    icon: Icon

    def title(self, language: str = "en") -> Titles:
        """The requested language, else the first one the game filled in."""
        found = self.titles.get(language)
        if found and (found.short or found.long):
            return found
        for name in ("en", *LANGUAGES):
            other = self.titles.get(name)
            if other and (other.short or other.long):
                return other
        return Titles("", "", "")


def _text(raw: bytes) -> str:
    """One UTF-16LE field, cut at the first NUL and stripped."""
    units: list[str] = []
    for i in range(0, len(raw) - 1, 2):
        unit = raw[i] | (raw[i + 1] << 8)
        if unit == 0:
            break
        units.append(chr(unit))
    return "".join(units).strip()


def _rgb565(raw: bytes, width: int, height: int) -> Icon:
    rows: list[tuple[tuple[int, int, int], ...]] = []
    need = width * height * 2
    if len(raw) < need:
        raise SmdhError("icon short")
    for y in range(height):
        row: list[tuple[int, int, int]] = []
        for x in range(width):
            at = (y * width + x) * 2
            value = raw[at] | (raw[at + 1] << 8)
            row.append((
                ((value >> 11) & 0x1F) * 255 // 31,
                ((value >> 5) & 0x3F) * 255 // 63,
                (value & 0x1F) * 255 // 31,
            ))
        rows.append(tuple(row))
    return Icon(width, height, tuple(rows))


def read_smdh(blob: bytes) -> Smdh:
    """Parse one SMDH block. Raises SmdhError on anything unexpected."""
    if len(blob) < SIZE:
        raise SmdhError("short")
    if blob[:4] != MAGIC:
        raise SmdhError("magic")

    titles: dict[str, Titles] = {}
    for index, language in enumerate(LANGUAGES):
        at = TITLES_AT + index * TITLE_BLOCK
        block = blob[at:at + TITLE_BLOCK]
        titles[language] = Titles(
            _text(block[0x00:0x80]),
            _text(block[0x80:0x180]),
            _text(block[0x180:0x200]),
        )

    icon = _rgb565(blob[ICON_LARGE_AT:ICON_LARGE_AT + ICON_LARGE_SIZE], ICON_SIZE, ICON_SIZE)
    return Smdh(titles, icon)


def _png(image) -> bytes:  # noqa: ANN001 - Pillow Image
    out = io.BytesIO()
    image.save(out, format="PNG", optimize=True)
    return out.getvalue()


def art(smdh: Smdh, size: int = 384) -> bytes:
    """Draw a card face from the icon: a shell band, the icon, a soft edge.

    No text is drawn here. Names belong to the interface that has the user's
    language and its own typography; a picture of the cart is all this adds.
    """
    from PIL import Image, ImageDraw, ImageFilter

    band = smdh.icon.dominant()
    canvas = Image.new("RGB", (size, size), (14, 15, 20))
    draw = ImageDraw.Draw(canvas)

    margin = round(size * 0.06)
    radius = round(size * 0.06)
    body = (margin, margin, size - margin, size - margin)

    # The shell: dark, with a hint of the cart's own colour, shading downwards
    # so the face reads as an object rather than a swatch.
    shell = tuple(int(c * 0.22) + 16 for c in band)
    draw.rounded_rectangle(body, radius=radius, fill=shell)
    shade = Image.new("L", (size, size), 0)
    ImageDraw.Draw(shade).rectangle((0, margin, size, size - margin), fill=255)
    top = Image.new("RGB", (size, size), tuple(min(255, c + 26) for c in shell))
    canvas.paste(top, (0, 0), shade.resize((size, size)).filter(ImageFilter.GaussianBlur(size / 24)))

    # The icon, mounted in a recess so it never bleeds into the band.
    band_height = round(size * 0.15)
    icon = Image.new("RGB", (ICON_SIZE, ICON_SIZE))
    icon.putdata([px for row in smdh.icon.rows for px in row])
    inner = round(size - 2 * margin - size * 0.24)
    mounted = icon.resize((inner, inner), Image.Resampling.NEAREST)
    at = (size - inner) // 2
    pad = max(2, size // 96)
    draw.rounded_rectangle((at - pad, at - pad, at + inner + pad, at + inner + pad),
                           radius=pad * 2, fill=(10, 11, 15))
    canvas.paste(mounted, (at, at))

    # A hairline under the icon, then the band that carries the cart's colour.
    separator = size - margin - band_height - pad
    draw.rectangle((margin + pad, separator, size - margin - pad, separator + pad),
                   fill=(10, 11, 15))
    draw.rectangle((margin, size - margin - band_height, size - margin, size - margin),
                   fill=tuple(int(c * 0.9) for c in band))

    # A thin lit edge along the top, so the shell catches light.
    glow = Image.new("L", (size, size), 0)
    ImageDraw.Draw(glow).rounded_rectangle(
        body, radius=radius, outline=70, width=max(1, size // 128),
    )
    canvas.paste(Image.new("RGB", (size, size), (255, 255, 255)), (0, 0),
                 glow.filter(ImageFilter.GaussianBlur(max(1, size // 160))))
    return _png(canvas)


def describe(smdh: Smdh, language: str = "en") -> dict[str, object]:
    """The catalog entry a coverflow needs, with nothing about the source file."""
    found = smdh.title(language)
    return {
        "title": found.short or found.long or "",
        "subtitle": found.publisher,
        "tone": "#%02x%02x%02x" % smdh.icon.dominant(),
    }

def _main(argv: list[str] | None = None) -> int:
    """Write one cart's art for the coverflow, and print its catalog entry.

    The input is an SMDH block taken from a game's ExeFS once the game has been
    processed. Nothing about where that file lives is printed back.
    """
    import argparse
    import json
    import sys
    from pathlib import Path

    parser = argparse.ArgumentParser(prog="smdh", add_help=True)
    parser.add_argument("input")
    parser.add_argument("art_dir")
    parser.add_argument("game_id")
    parser.add_argument("--size", type=int, default=384)
    args = parser.parse_args(argv)

    game_id = args.game_id
    if not game_id or not game_id.replace("-", "").replace("_", "").isalnum() or len(game_id) > 64:
        print(json.dumps({"ok": False, "error": "invalid id"}))
        return 2

    try:
        blob = Path(args.input).read_bytes()
        found = read_smdh(blob)
    except OSError:
        print(json.dumps({"ok": False, "error": "input unavailable"}))
        return 2
    except SmdhError:
        print(json.dumps({"ok": False, "error": "not an icon block"}))
        return 2

    out = Path(args.art_dir)
    try:
        out.mkdir(parents=True, exist_ok=True)
        (out / f"{game_id}.png").write_bytes(art(found, args.size))
    except OSError:
        print(json.dumps({"ok": False, "error": "art not written"}))
        return 2

    entry = describe(found)
    entry.update({"ok": True, "id": game_id})
    print(json.dumps(entry))
    return 0


if __name__ == "__main__":
    raise SystemExit(_main())
