"""The PSDS interface, composed end to end: background, chrome, menus, status.

This is the visual spec for the native shell. Nothing here comes from the
template's demo scene: the background, the wordmark, the tab bar, the settings
panel and the status chip are all PSDS's own, and the cartridges in the middle
are the real 3D solid from coverflow.mesh.

Frames are rendered as three states so a port can see every surface:

    idle      the library, nothing selected
    selected  a cartridge chosen, its title shown
    settings  the settings panel over a dimmed library

The GamePad chip reads the real pad when one is reachable (see pad/transport_wup)
and falls back to an honest "not connected" when it is not.
"""

from __future__ import annotations

import math
import time
from dataclasses import dataclass, field

from PIL import Image, ImageDraw, ImageFilter, ImageFont

from coverflow import mesh

W, H = 1280, 720

# The palette: deep blue-black room, warm light, one accent.
ROOM_TOP = (16, 18, 26)
ROOM_FLOOR = (8, 9, 14)
ACCENT = (255, 176, 64)      # warm amber, the PSDS accent
TEXT = (232, 236, 244)
TEXT_DIM = (140, 148, 162)
WORDMARK = "PSDS"
TAGLINE = "PlayStation Dual Screen"

TABS = ("LIBRARY", "SETTINGS", "ABOUT")


@dataclass
class PadStatus:
    connected: bool = False
    battery: int = -1
    charging: bool = False
    name: str = "WUP-010"


@dataclass
class GameState:
    title: str = ""
    publisher: str = ""
    index: int = 0
    total: int = 0


def _font(size: int):
    for path in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                 "/usr/share/fonts/dejavu/DejaVuSans.ttf"):
        try:
            return ImageFont.truetype(path, size)
        except OSError:
            continue
    return ImageFont.load_default()


def draw_background(image: Image.Image, t: float) -> None:
    """The room: a dark studio floor with light that drifts slowly."""
    draw = ImageDraw.Draw(image)
    horizon = int(H * 0.62)

    # The wall fades from the top colour to the floor colour at the horizon.
    for y in range(0, horizon):
        k = y / max(1, horizon)
        draw.line([(0, y), (W, y)], fill=(
            int(ROOM_TOP[0] * (1 - k) + ROOM_FLOOR[0] * k),
            int(ROOM_TOP[1] * (1 - k) + ROOM_FLOOR[1] * k),
            int(ROOM_TOP[2] * (1 - k) + ROOM_FLOOR[2] * k)))
    for y in range(horizon, H):
        k = (y - horizon) / max(1, H - horizon)
        draw.line([(0, y), (W, y)], fill=(
            int(ROOM_FLOOR[0] * (1 - 0.4 * k)),
            int(ROOM_FLOOR[1] * (1 - 0.4 * k)),
            int(ROOM_FLOOR[2] * (1 - 0.3 * k))))

    # Two light pools, drifting: one behind the row, one warm rim low right.
    glow = Image.new("RGB", (W, H), (0, 0, 0))
    gdraw = ImageDraw.Draw(glow)
    cx = W * 0.5 + math.sin(t * 0.12) * W * 0.04
    gdraw.ellipse([cx - W * 0.34, H * 0.18, cx + W * 0.34, H * 0.78], fill=(46, 50, 66))
    rx = W * 0.82 + math.sin(t * 0.09 + 1.7) * W * 0.03
    gdraw.ellipse([rx - W * 0.18, H * 0.42, rx + W * 0.18, H * 0.9], fill=(52, 38, 20))
    glow = glow.filter(ImageFilter.GaussianBlur(120))
    image.paste(Image.blend(image, glow, 0.0), (0, 0))
    base = Image.new("RGB", (W, H), (0, 0, 0))
    from PIL import ImageChops
    image.paste(ImageChops.add(image, glow), (0, 0))

    # Vignette: the corners fall away, the middle stays readable.
    vignette = Image.new("L", (W, H), 0)
    vdraw = ImageDraw.Draw(vignette)
    vdraw.ellipse([-W * 0.28, -H * 0.28, W * 1.28, H * 1.28], fill=255)
    vignette = vignette.filter(ImageFilter.GaussianBlur(160))
    dark = Image.new("RGB", (W, H), (6, 7, 11))
    image.paste(dark, (0, 0), Image.eval(vignette, lambda p: 255 - p))

    # A fine floor reflection line where the row sits.
    draw = ImageDraw.Draw(image)
    draw.line([(W * 0.12, horizon), (W * 0.88, horizon)], fill=(58, 62, 78), width=1)


def draw_wordmark(image: Image.Image, t: float) -> None:
    draw = ImageDraw.Draw(image)
    font = _font(30)
    small = _font(13)
    x, y = 56, 40
    # The mark: the word, with the accent underline breathing slowly.
    draw.text((x, y), WORDMARK, font=font, fill=TEXT)
    width = draw.textlength(WORDMARK, font=font)
    pulse = 0.55 + 0.45 * (0.5 + 0.5 * math.sin(t * 1.1))
    draw.rectangle([x, y + 40, x + width, y + 44],
                   fill=(int(ACCENT[0] * pulse), int(ACCENT[1] * pulse), int(ACCENT[2] * pulse)))
    draw.text((x, y + 52), TAGLINE, font=small, fill=TEXT_DIM)


def draw_tabs(image: Image.Image, active: int) -> None:
    draw = ImageDraw.Draw(image)
    font = _font(15)
    x = W - 56
    for i, name in enumerate(reversed(TABS)):
        width = draw.textlength(name, font=font)
        x -= width
        on = (len(TABS) - 1 - i) == active
        draw.text((x, 46), name, font=font, fill=TEXT if on else TEXT_DIM)
        if on:
            draw.rectangle([x, 70, x + width, 72], fill=ACCENT)
        x -= 42


def draw_status(image: Image.Image, pad: PadStatus) -> None:
    """The GamePad chip: is it here, and how much battery is left."""
    draw = ImageDraw.Draw(image)
    font = _font(14)
    x, y = 56, H - 74

    # The chip sits on a soft rounded plate.
    plate = Image.new("RGBA", (250, 46), (0, 0, 0, 0))
    pdraw = ImageDraw.Draw(plate)
    pdraw.rounded_rectangle([0, 0, 249, 45], radius=12, fill=(24, 27, 36, 190))
    pdraw.rounded_rectangle([0, 0, 249, 45], radius=12, outline=(70, 76, 94, 220), width=1)
    image.paste(plate, (x - 12, y - 10), plate)

    if pad.connected:
        dot = (96, 220, 130)
        label = f"{pad.name}  connected"
    else:
        dot = (120, 126, 140)
        label = "GamePad  not connected"
    draw.ellipse([x, y + 4, x + 10, y + 14], fill=dot)
    draw.text((x + 18, y), label, font=font, fill=TEXT if pad.connected else TEXT_DIM)

    if pad.connected and pad.battery >= 0:
        # A battery glyph filled to the pad's real charge.
        bx = x + 176
        draw.rectangle([bx, y + 2, bx + 46, y + 16], outline=TEXT_DIM, width=1)
        draw.rectangle([bx + 47, y + 6, bx + 50, y + 12], fill=TEXT_DIM)
        fill = int(42 * pad.battery / 100)
        colour = (120, 220, 130) if pad.battery > 30 else (230, 170, 60)
        draw.rectangle([bx + 3, y + 5, bx + 3 + fill, y + 13], fill=colour)
        draw.text((bx + 58, y), f"{pad.battery}%", font=font, fill=TEXT_DIM)


def draw_hints(image: Image.Image) -> None:
    draw = ImageDraw.Draw(image)
    font = _font(13)
    text = "LEFT/RIGHT  SELECT    X  OPEN    OPTIONS  SETTINGS"
    width = draw.textlength(text, font=font)
    draw.text((W - 56 - width, H - 62), text, font=font, fill=TEXT_DIM)


def draw_title(image: Image.Image, game: GameState) -> None:
    if not game.title:
        return
    draw = ImageDraw.Draw(image)
    font = _font(44)
    small = _font(15)
    width = draw.textlength(game.title, font=font)
    x = (W - width) / 2
    y = H * 0.685
    # A short accent rule above the title ties it to the wordmark's language.
    draw.rectangle([W / 2 - 26, y - 22, W / 2 + 26, y - 18], fill=ACCENT)
    draw.text((x, y), game.title, font=font, fill=TEXT)
    if game.publisher:
        pw = draw.textlength(game.publisher, font=small)
        draw.text(((W - pw) / 2, y + 46), game.publisher, font=small, fill=TEXT_DIM)
    if game.total:
        count = f"{game.index + 1} / {game.total}"
        cw = draw.textlength(count, font=small)
        draw.text(((W - cw) / 2, y + 74), count, font=small, fill=TEXT_DIM)


def draw_settings(image: Image.Image, t: float) -> None:
    """The settings panel, drawn over a dimmed library."""
    draw = ImageDraw.Draw(image)
    overlay = Image.new("RGBA", (W, H), (6, 8, 14, 150))
    image.paste(overlay, (0, 0), overlay)

    panel_w, panel_h = 560, 420
    px, py = (W - panel_w) / 2, (H - panel_h) / 2
    plate = Image.new("RGBA", (panel_w, panel_h), (0, 0, 0, 0))
    pdraw = ImageDraw.Draw(plate)
    pdraw.rounded_rectangle([0, 0, panel_w - 1, panel_h - 1], radius=18, fill=(22, 25, 34, 235))
    pdraw.rounded_rectangle([0, 0, panel_w - 1, panel_h - 1], radius=18, outline=(70, 76, 94, 255), width=1)
    image.paste(plate, (int(px), int(py)), plate)

    draw = ImageDraw.Draw(image)
    font = _font(20)
    row_font = _font(15)
    draw.text((px + 32, py + 28), "SETTINGS", font=font, fill=TEXT)

    rows = (("Screen", "1920 x 1080  ·  60 Hz"),
            ("Second screen", "Wii U GamePad"),
            ("Audio", "Stereo  ·  48 kHz"),
            ("Storage", "/data/PSDS"),
            ("About", "PSDS  ·  build 2026-12"))
    for i, (name, value) in enumerate(rows):
        y = py + 84 + i * 62
        if i == 0:      # the focused row, with the accent bar
            bar = Image.new("RGBA", (panel_w - 64, 48), (0, 0, 0, 0))
            bdraw = ImageDraw.Draw(bar)
            bdraw.rounded_rectangle([0, 0, panel_w - 65, 47], radius=10, fill=(46, 52, 70, 255))
            image.paste(bar, (int(px + 32), int(y - 12)), bar)
            draw = ImageDraw.Draw(image)
            draw.rectangle([px + 32, y - 12, px + 36, y + 36], fill=ACCENT)
        draw.text((px + 52, y - 2), name, font=row_font, fill=TEXT)
        value_width = draw.textlength(value, font=row_font)
        draw.text((px + panel_w - 52 - value_width, y - 2), value, font=row_font, fill=TEXT_DIM)


def compose(state: str, cards, game: GameState, pad: PadStatus, t: float = 0.0) -> Image.Image:
    """One full screen: background, chrome, cartridges, then the state's layer."""
    image = Image.new("RGB", (W, H))
    draw_background(image, t)

    # The cartridges sit in the room.
    rows = mesh.render(cards, mesh.Camera(width=W, height=H))
    cart = Image.frombytes("RGB", (W, H), b"".join(rows))
    image.paste(cart, (0, 0))

    draw_wordmark(image, t)
    draw_tabs(image, 1 if state == "settings" else 0)
    draw_status(image, pad)
    draw_hints(image)
    draw_title(image, game)

    if state == "settings":
        draw_settings(image, t)
    return image
