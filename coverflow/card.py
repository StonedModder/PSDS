"""Card layers, drawn with Pillow only.

The stack follows the reference print order transcribed in
``docs/COVERFLOW-SPEC.md`` §8 (3DS front face), bottom to top:

``shell``      the moulded face, shell colour ``#cacac6`` (§3.1)
``recess``     the 0.6 mm ``labelGap`` well the sticker sits in (§3.4, §7.2)
``label``      the sticker plate plus its 0.1 mm die-cut hairline (§8 L4/L8)
``art``        artwork, inset 5 mm below the label top (§8 L3)
``header``     the 5 mm header band and the title (§8 L4-L5)
``publisher``  the 3.4 mm publisher strip and its icon (§8 L6)
``code``       the right-aligned ``WEB-…-E-USA`` code (§8 L7)
``seal``       the embossed seal, relief only, no ink (§8)
``edge``       the moulded side: thickness · |sin angle| wide, on the side
               facing the arc centre (§3.1, §4)
``sheen``      the clearcoat highlight, confined to the sticker (§6.2)

The reference draws all of this into one canvas. Keeping the passes addressable
is what makes the renderer testable, and it maps one-to-one onto the draw calls
the native port makes.

Artwork here is generated from the title alone: a real build replaces ``art``
with the SMDH icon or banner from a game dump (SPEC §11.1). Nothing is copied
from the reference — the facts are its geometry and band order, the drawing and
the type are ours (SPEC §13).
"""

import math

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont, ImageOps

from coverflow.geometry import (
    ART_H,
    ART_W,
    ART_X,
    ART_Y,
    CARD_H,
    CARD_W,
    CARD_BEVEL,
    DIE_CUT,
    HEADER_H,
    KINDS,
    LABEL_CHAMFER_BOTTOM_LEFT,
    LABEL_GAP,
    LABEL_H,
    LABEL_RADIUS,
    LABEL_W,
    LABEL_X,
    LABEL_Y,
    PUBLISHER_H,
    SEAL_DRAFT,
    SEAL_H,
    SEAL_W,
    SEAL_Y,
    DEFAULT_KIND,
    edge_side,
    mm,
    visible_thickness,
)

LAYER_ORDER = ("shell", "recess", "label", "art", "header", "publisher",
               "code", "seal", "edge", "sheen")

# Print inks, transcribed from SPEC §8.
INK = (27, 27, 30)
INK_SOFT = (109, 108, 104)
PAPER = (246, 244, 238)
ACCENT = (211, 36, 28)
PUBLISHER_INK = (18, 18, 20)
PUBLISHER_PAPER = (246, 244, 238)

# Titles for preview frames: fixed, so a frame is reproducible from its name.
TITLES = (
    "Azalea Drive",
    "Hard Vacuum",
    "Neon Kite",
    "Salt Signal",
    "Iron Meridian",
    "Paper Comet",
    "Low Orbit",
    "Cobalt Garden",
    "Rust Harbour",
    "Quiet Static",
    "Glass Delta",
    "Ember Coast",
    "Night Ferry",
    "Copper Vale",
    "Slow Thunder",
    "Wired Sky",
)

PUBLISHERS = ("NOUS", "HALCYON", "MERIDIAN", "ATLAS", "KITE", "VALE", "COBALT", "ORBIT")


def default_title(index: int) -> str:
    """Stable title for ``index``; wraps so any count works."""
    return TITLES[index % len(TITLES)]


def publisher_for(index: int) -> str:
    return PUBLISHERS[index % len(PUBLISHERS)]


def code_for(index: int) -> str:
    """Product code in the reference's ``WEB-XXX-E-USA`` shape (SPEC §8.1)."""
    stem = "".join(char for char in default_title(index) if char.isalnum())[:3].upper()
    return f"WEB-{stem.ljust(3, 'X')}-E-USA"


def _canvas(ss: int, *, width: float = CARD_W, height: float = CARD_H, mode: str = "RGBA"):
    """A transparent layer at ``ss`` times card size."""
    return Image.new(mode, (max(1, round(width * ss)), max(1, round(height * ss))), (0, 0, 0, 0))


def _scaled(value: float, ss: int) -> float:
    return value * ss


def _font(ss: int, millimetres: float):
    pixels = max(6, round(mm(millimetres) * ss))
    try:
        return ImageFont.load_default(size=pixels)
    except TypeError:  # Pillow < 10.1 has no sized default face.
        return ImageFont.load_default()


def _shade(colour, factor: float):
    return tuple(max(0, min(255, round(channel * factor))) for channel in colour)


def _fit(draw, text: str, font, max_width: float) -> str:
    """Truncate with an ellipsis until the string fits, as the reference does."""
    if draw.textlength(text, font=font) <= max_width:
        return text
    trimmed = text
    while trimmed and draw.textlength(trimmed + "…", font=font) > max_width:
        trimmed = trimmed[:-1]
    return (trimmed.rstrip() + "…") if trimmed else "…"


def plate_mask(ss: int, *, grow: float = 0.0) -> Image.Image:
    """Mask of the label plate path: rounded rect with a cut bottom-left corner."""
    layer = Image.new("L", (max(1, round(CARD_W * ss)), max(1, round(CARD_H * ss))), 0)
    draw = ImageDraw.Draw(layer)
    x0 = _scaled(LABEL_X - grow, ss)
    y0 = _scaled(LABEL_Y - grow, ss)
    x1 = _scaled(LABEL_X + LABEL_W + grow, ss)
    y1 = _scaled(LABEL_Y + LABEL_H + grow, ss)
    radius = _scaled(LABEL_RADIUS + grow, ss)
    draw.rounded_rectangle((x0, y0, x1, y1), radius=radius, fill=255)
    chamfer = _scaled(LABEL_CHAMFER_BOTTOM_LEFT + grow, ss)
    draw.polygon(((x0 - 1, y1 - chamfer - 1), (x0 - 1, y1 + 1), (x0 + chamfer + 1, y1 + 1)),
                 fill=0)
    return layer


def shell_layer(*, ss: int = 1, kind: str = DEFAULT_KIND) -> Image.Image:
    """The moulded front face: shell colour with a bevel round the perimeter."""
    shell = KINDS[kind].shell
    layer = Image.new("RGBA", (round(CARD_W * ss), round(CARD_H * ss)), (*shell, 255))
    draw = ImageDraw.Draw(layer)
    width, height = layer.size
    bevel = max(1, round(CARD_BEVEL * ss))
    for step in range(bevel):
        shade = 1.0 + 0.030 * (1.0 - step / bevel)
        edge = _shade(shell, shade)
        draw.rectangle((step, step, width - 1 - step, height - 1 - step),
                       outline=(*edge, 255), width=1)
    # The self-shadow the depth map would give the bevel: darker at the bottom.
    shadow = _shade(shell, 0.86)
    for step in range(bevel):
        draw.line((0, height - 1 - step, width, height - 1 - step), fill=(*shadow, 255))
    return layer


def recess_layer(*, ss: int = 1, kind: str = DEFAULT_KIND) -> Image.Image:
    """The label well: ``labelGap`` of shell pushed 0.15 mm back (SPEC §7.2)."""
    layer = _canvas(ss)
    well = Image.new("RGBA", layer.size, (*_shade(KINDS[kind].shell, 0.72), 255))
    layer.paste(well, (0, 0), plate_mask(ss, grow=LABEL_GAP))
    return layer


def label_layer(*, ss: int = 1, kind: str = DEFAULT_KIND) -> Image.Image:
    """The sticker plate and its die-cut hairline."""
    layer = _canvas(ss)
    mask = plate_mask(ss)
    sticker = Image.new("RGBA", layer.size, (*_shade(KINDS[kind].shell, 1.04), 255))
    layer.paste(sticker, (0, 0), mask)
    if DIE_CUT:
        draw = ImageDraw.Draw(layer)
        x0, y0 = _scaled(LABEL_X, ss), _scaled(LABEL_Y, ss)
        x1, y1 = x0 + _scaled(LABEL_W, ss), y0 + _scaled(LABEL_H, ss)
        draw.rounded_rectangle((x0, y0, x1, y1), radius=_scaled(LABEL_RADIUS, ss),
                               outline=(255, 255, 255, 77),
                               width=max(1, round(_scaled(DIE_CUT, ss))))
    return layer


def art_layer(index: int, title: str | None = None, *, ss: int = 1) -> Image.Image:
    """Artwork inside the label, clipped to the plate (SPEC §8 layer 3)."""
    title = default_title(index) if title is None else title
    layer = _canvas(ss)
    art = Image.new("RGBA", layer.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(art)
    top, bottom = PALETTE[index % len(PALETTE)]
    x0, y0 = _scaled(ART_X, ss), _scaled(ART_Y, ss)
    x1, y1 = x0 + _scaled(ART_W, ss), y0 + _scaled(ART_H, ss)

    steps = 40
    for step in range(steps):
        fraction = step / (steps - 1)
        draw.rectangle((x0, y0 + (y1 - y0) * fraction, x1, y0 + (y1 - y0) * (fraction + 1 / steps) + 1),
                       fill=(*_lerp(top, bottom, fraction), 255))
    # A diagonal wedge and two discs: enough shape to read as artwork rather
    # than a swatch, deterministic in the index.
    shift = (index % 5) * (x1 - x0) / 9.0
    draw.polygon(((x0 + shift, y0), (x0 + shift + (x1 - x0) / 3.0, y0),
                  (x0 + shift + (x1 - x0) / 3.0 - (y1 - y0) / 3.0, y1),
                  (x0 + shift - (y1 - y0) / 3.0, y1)), fill=(*_shade(bottom, 1.15), 120))
    radius = (y1 - y0) * (0.18 + 0.04 * (index % 3))
    centre_x = x0 + (x1 - x0) * (0.30 + 0.12 * (index % 4))
    centre_y = y0 + (y1 - y0) * 0.46
    draw.ellipse((centre_x - radius, centre_y - radius, centre_x + radius, centre_y + radius),
                 outline=(255, 255, 255, 150), width=max(1, round(_scaled(mm(0.3), ss))))
    # The gradient bands overdraw by a pixel to avoid seams; the art rect keeps
    # that out of the publisher strip, and the plate keeps it out of the shell.
    bounds = Image.new("L", layer.size, 0)
    ImageDraw.Draw(bounds).rectangle((x0, y0, x1, y1), fill=255)
    layer.paste(art, (0, 0), ImageChops.multiply(bounds, plate_mask(ss)))
    return layer


PALETTE = (
    ((28, 44, 88), (108, 176, 255)),
    ((66, 22, 44), (255, 122, 148)),
    ((18, 58, 46), (110, 232, 178)),
    ((74, 48, 12), (255, 196, 92)),
    ((40, 24, 70), (186, 138, 255)),
    ((16, 52, 66), (96, 214, 226)),
    ((62, 18, 18), (255, 128, 96)),
    ((26, 34, 44), (176, 196, 216)),
)


def _lerp(a, b, t):
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


def header_layer(title: str | None = None, index: int = 0, *, ss: int = 1) -> Image.Image:
    """The header band with the title, its accent letter in one colour (§8.1).

    Our titles are not hostnames, so the accent letter is the initial of the
    final word — the reference's "one red letter" read, without pretending the
    string is a domain.
    """
    title = default_title(index) if title is None else title
    layer = _canvas(ss)
    draw = ImageDraw.Draw(layer)
    x0, y0 = _scaled(LABEL_X, ss), _scaled(LABEL_Y, ss)
    x1 = x0 + _scaled(LABEL_W, ss)
    band = Image.new("RGBA", layer.size, (*PAPER, 255))
    band_mask = Image.new("L", layer.size, 0)
    ImageDraw.Draw(band_mask).rectangle((x0, y0, x1, y0 + _scaled(HEADER_H, ss)), fill=255)
    band_mask = ImageChops.multiply(band_mask, plate_mask(ss))
    layer.paste(band, (0, 0), band_mask)

    font = _font(ss, 2.4)
    text = _fit(draw, title, font, _scaled(LABEL_W - mm(4.0), ss))
    baseline = y0 + _scaled(HEADER_H * 0.5, ss) + mm(0.9) * ss
    # Exactly one letter carries the accent, as on the reference label.
    accent_at = text.rfind(" ") + 1
    chunks = ((text, INK),) if accent_at <= 0 else (
        (text[:accent_at], INK), (text[accent_at], ACCENT), (text[accent_at + 1:], INK))
    width = sum(draw.textlength(chunk, font=font) for chunk, _ in chunks)
    x = x0 + _scaled(LABEL_W / 2.0, ss) - width / 2.0
    for chunk, colour in chunks:
        if not chunk:
            continue
        draw.text((x, baseline), chunk, font=font, fill=(*colour, 255), anchor="ls")
        x += draw.textlength(chunk, font=font)
    return layer


def publisher_layer(index: int, *, ss: int = 1) -> Image.Image:
    """The publisher strip: paper white, a 1.7 mm icon, then the name."""
    layer = _canvas(ss)
    draw = ImageDraw.Draw(layer)
    strip_y = _scaled(LABEL_Y + LABEL_H - PUBLISHER_H, ss)
    x0 = _scaled(LABEL_X + mm(2.5), ss)
    x1 = _scaled(LABEL_X + LABEL_W - mm(1.5), ss) - _scaled(mm(10.8), ss)
    mask = Image.new("L", layer.size, 0)
    ImageDraw.Draw(mask).rectangle((x0, strip_y, x1, strip_y + _scaled(PUBLISHER_H, ss)), fill=255)
    layer.paste(Image.new("RGBA", layer.size, (*PUBLISHER_PAPER, 255)), (0, 0), mask)

    icon = _scaled(mm(1.7), ss)
    draw.rectangle((x0 + _scaled(mm(0.6), ss), strip_y + _scaled(mm(0.6), ss),
                    x0 + _scaled(mm(0.6), ss) + icon, strip_y + _scaled(mm(0.6), ss) + icon),
                   fill=(*ACCENT, 255))
    font = _font(ss, 1.5)
    name = _fit(draw, publisher_for(index), font, x1 - x0 - icon - _scaled(mm(2.4), ss))
    draw.text((x0 + icon + _scaled(mm(1.6), ss), strip_y + _scaled(PUBLISHER_H * 0.5, ss)),
              name, font=font, fill=(*PUBLISHER_INK, 255), anchor="lm")
    return layer


def code_layer(index: int, *, ss: int = 1) -> Image.Image:
    """The product code, right-aligned in the strip (§8 layer 7)."""
    layer = _canvas(ss)
    draw = ImageDraw.Draw(layer)
    font = _font(ss, 1.35)
    right = _scaled(LABEL_X + LABEL_W - mm(1.5), ss)
    baseline = _scaled(LABEL_Y + LABEL_H - PUBLISHER_H * 0.5, ss) + mm(0.6) * ss
    draw.text((right, baseline), code_for(index), font=font, fill=(*INK_SOFT, 255), anchor="rs")
    return layer


def seal_layer(*, ss: int = 1) -> Image.Image:
    """The embossed seal: relief only, so it is drawn as a lit/dark edge pair."""
    layer = _canvas(ss)
    draw = ImageDraw.Draw(layer)
    width_card, _ = layer.size
    height = _scaled(SEAL_H, ss)
    depth = _scaled(SEAL_DRAFT, ss)
    x0 = (width_card - _scaled(SEAL_W, ss)) / 2.0
    x1 = x0 + _scaled(SEAL_W, ss)
    y0 = _scaled(SEAL_Y, ss)
    draw.polygon(((x0 + depth, y0), (x1 - depth, y0), (x1, y0 + height), (x0, y0 + height)),
                 fill=(255, 255, 255, 26))
    draw.line((x0 + depth, y0, x1 - depth, y0), fill=(255, 255, 255, 96))
    draw.line((x0, y0 + height, x1, y0 + height), fill=(0, 0, 0, 80))
    return layer


def edge_layer(angle: float, *, ss: int = 1, kind: str = DEFAULT_KIND) -> Image.Image:
    """The moulded side, as wide as ``thickness · |sin angle|``.

    Zero width when the card faces the viewer, and on the side facing the arc
    centre: the left of a right-hand card, the right of a left-hand card.
    """
    layer = _canvas(ss)
    width = visible_thickness(angle, thickness=KINDS[kind].thickness)
    if round(width * ss) < 1:
        return layer
    span = round(width * ss)
    shell = KINDS[kind].shell
    side = edge_side(angle)
    height = layer.size[1]
    x0 = 0 if side == "left" else layer.size[0] - span
    draw = ImageDraw.Draw(layer)
    draw.rectangle((x0, 0, x0 + span, height), fill=(*_shade(shell, 0.52), 255))
    # Bevel on both long edges of the side face, plus a seam groove.
    inner = x0 + span - max(1, round(ss)) if side == "left" else x0
    draw.line((inner, 0, inner, height), fill=(*_shade(shell, 1.25), 255),
              width=max(1, round(ss)))
    outer = x0 if side == "left" else x0 + span - max(1, round(ss))
    draw.line((outer, 0, outer, height), fill=(*_shade(shell, 0.32), 255),
              width=max(1, round(ss)))
    mid = _shade(shell, 0.68)
    draw.line((x0 + span // 2, 0, x0 + span // 2, height), fill=(*mid, 255),
              width=max(1, round(ss / 2)))
    return layer


def turn_sin(angle: float) -> float:
    """``sin`` of the first quadrant, so |angle| > 90 degrees saturates.

    Using ``|angle|`` keeps the specular response mirror-symmetric: a card
    turned left and one turned right catch the same highlight.
    """
    return math.sin(min(abs(angle), math.pi / 2))


def specular_sheen_layer(angle: float, *, ss: int = 1) -> Image.Image:
    """Clearcoat highlight on the sticker, strengthening as the card turns."""
    turned = turn_sin(angle)
    strength = min(0.10 + 0.45 * turned, 0.52)
    centre = 0.5 + 0.18 * turned
    layer = _canvas(ss)
    draw = ImageDraw.Draw(layer)
    width, height = layer.size
    for column in range(width):
        u = (column + 0.5) / width
        falloff = max(0.0, 1.0 - abs(u - centre) / 0.40)
        alpha = round(255 * strength * falloff * falloff)
        if alpha:
            draw.line((column, 0, column, height), fill=(255, 255, 255, alpha))
    layer = layer.filter(ImageFilter.GaussianBlur(max(0.5, 2.0 * ss)))
    alpha = layer.getchannel("A")
    layer.putalpha(ImageChops.multiply(alpha, plate_mask(ss)))
    return layer


def drop_shadow_layer(*, ss: int = 1) -> Image.Image:
    """Soft contact shadow texture for one card, centred under it.

    The scene places and blurs this per the two-ellipse law of SPEC 6.3; this
    is the unblurred footprint, kept here because it is a texture, not geometry.
    """
    layer = Image.new("L", (round(CARD_W * ss), round(CARD_H * ss)), 0)
    draw = ImageDraw.Draw(layer)
    draw.ellipse((0, 0, layer.size[0], layer.size[1]), fill=255)
    return layer


def background_layer(size: tuple[int, int] | None = None, *, ss: int = 1) -> Image.Image:
    """Backdrop: a deep gradient, a pool of light and a corner vignette."""
    if size is None:
        size = (round(CARD_W), round(CARD_H))
    width, height = size
    layer = Image.new("RGBA", (width, height), (6, 7, 10, 255))
    draw = ImageDraw.Draw(layer)
    top = (16, 20, 30)
    bottom = (4, 5, 8)
    bands = max(2, height // 2)
    for step in range(bands):
        t = step / (bands - 1)
        draw.rectangle((0, round(t * height), width, round((t + 1 / bands) * height) + 1),
                       fill=(*_lerp(top, bottom, t), 255))

    # Pool of light behind the row: without it a black shadow cannot read.
    mask = ImageOps.invert(Image.radial_gradient("L"))
    glow_w, glow_h = max(2, round(width * 1.45)), max(2, round(height * 1.25))
    mask = mask.resize((glow_w, glow_h), Image.Resampling.BICUBIC)
    mask = mask.point(lambda value: round(value * 0.88))
    layer.paste(Image.new("RGBA", (glow_w, glow_h), (66, 82, 114, 255)),
                (round((width - glow_w) / 2), round(height * 0.60 - glow_h / 2)), mask)

    vignette = Image.new("L", (width, height), 0)
    shade = ImageDraw.Draw(vignette)
    span = max(1, min(width, height) // 2)
    for step in range(span):
        alpha = round(190 * (1.0 - step / span) ** 2)
        shade.rectangle((step, step, width - 1 - step, height - 1 - step),
                        outline=alpha, width=1)
    layer.alpha_composite(Image.merge("RGBA", (
        Image.new("L", (width, height), 0), Image.new("L", (width, height), 0),
        Image.new("L", (width, height), 0), vignette)))
    return layer


def layer_stack(index: int, title: str | None = None, *, angle: float = 0.0,
                ss: int = 1, kind: str = DEFAULT_KIND) -> dict:
    """The card's layers, bottom to top, in ``LAYER_ORDER``."""
    title = default_title(index) if title is None else title
    return {
        "shell": shell_layer(ss=ss, kind=kind),
        "recess": recess_layer(ss=ss, kind=kind),
        "label": label_layer(ss=ss, kind=kind),
        "art": art_layer(index, title, ss=ss),
        "header": header_layer(title, index, ss=ss),
        "publisher": publisher_layer(index, ss=ss),
        "code": code_layer(index, ss=ss),
        "seal": seal_layer(ss=ss),
        "edge": edge_layer(angle, ss=ss, kind=kind),
        "sheen": specular_sheen_layer(angle, ss=ss),
    }


def compose_card(index: int, title: str | None = None, *, angle: float = 0.0,
                 ss: int = 1, kind: str = DEFAULT_KIND) -> Image.Image:
    """Flatten one card to a single RGBA texture ready for projection."""
    card = Image.new("RGBA", (round(CARD_W * ss), round(CARD_H * ss)), (0, 0, 0, 0))
    for layer in layer_stack(index, title, angle=angle, ss=ss, kind=kind).values():
        card.alpha_composite(layer)
    return card
