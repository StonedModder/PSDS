"""Compositing: backdrop, the floor decals, then the cards.

The order here is the contract the native port implements:

1. the backdrop, which includes the pool of light the shadows sit in;
2. the floor decals — two soft ellipses per card (SPEC 6.3), rasterised into
   one contact layer and one ambient layer, each blurred once, then combined
   "darkest wins" so overlapping cards cannot stack up to a dirty smear
   (SPEC 12.4 leaves that blend rule to us);
3. every visible card, furthest first, each a perspective-warped texture at its
   own alpha, with the selected card last.

Rendering happens at ``SSAA`` times the output size and is downsampled once at
the end: cheap supersampling anti-aliasing for the rotated edges.
"""

from dataclasses import replace

from PIL import Image, ImageChops, ImageDraw, ImageFilter

from coverflow.card import background_layer, compose_card
from coverflow.geometry import (
    CARD_H,
    CARD_W,
    SCREEN_H,
    SCREEN_W,
    Quad,
    shadow_plane_y,
    warp_plan,
)
from coverflow.layout import layout, shadow_ellipses

# Supersampling factor for preview frames.
SSAA = 2


def backdrop(width: int = SCREEN_W, height: int = SCREEN_H, *,
             ss: int = SSAA) -> Image.Image:
    """The empty scene: what a render with no items must equal exactly."""
    if width < 1 or height < 1 or ss < 1:
        raise ValueError("invalid frame size")
    base = background_layer((width * ss, height * ss))
    return base.resize((width, height), Image.Resampling.LANCZOS).convert("RGB")


def _scaled(quad: Quad, ss: int) -> Quad:
    """The same quad in supersampled pixel space."""
    return replace(quad, points=tuple((x * ss, y * ss) for x, y in quad.points),
                   depth=quad.depth * ss,
                   centre=(quad.centre[0] * ss, quad.centre[1] * ss))


def _place(layer: Image.Image, image: Image.Image, x: int, y: int) -> None:
    """Alpha-composite ``image`` at a possibly negative/overflowing offset."""
    left = max(0, -x)
    top = max(0, -y)
    right = min(image.width, layer.width - x)
    bottom = min(image.height, layer.height - y)
    if right <= left or bottom <= top:
        return
    layer.alpha_composite(image.crop((left, top, right, bottom)), (x + left, y + top))


def shadow_pass(cards, size: tuple[int, int], ss: int) -> Image.Image:
    """Both decal layers for every visible card, blurred and combined."""
    if not cards:
        return Image.new("RGBA", size, (0, 0, 0, 0))
    plane = shadow_plane_y() * ss
    planes = []
    softness = []
    for index in range(len(shadow_ellipses(cards[0]))):
        planes.append(Image.new("L", size, 0))
        softness.append(0.0)

    for card in cards:
        for index, ellipse in enumerate(shadow_ellipses(card)):
            draw = ImageDraw.Draw(planes[index])
            centre_x = ellipse.centre[0] * ss
            rx, ry = ellipse.rx * ss, ellipse.ry * ss
            # The decal plane is shared by every card: they stand on one floor.
            top = plane - ry
            if top > size[1]:
                continue
            draw.ellipse((centre_x - rx, top, centre_x + rx, top + 2 * ry),
                         fill=round(255 * min(ellipse.strength, 1.0)))
            softness[index] = max(softness[index], ellipse.softness * ss)

    combined = None
    for plane_layer, radius in zip(planes, softness):
        plane_layer = plane_layer.filter(ImageFilter.GaussianBlur(radius))
        combined = plane_layer if combined is None else ImageChops.lighter(combined, plane_layer)
    shadow = Image.new("RGBA", size, (0, 0, 0, 0))
    shadow.putalpha(combined)
    return shadow


def render_scene(titles, pos: float, *, width: int = SCREEN_W,
                 height: int = SCREEN_H, ss: int = SSAA,
                 wrap: bool = True) -> Image.Image:
    """Render one frame for a continuous carousel position ``pos``."""
    if ss < 1:
        raise ValueError("ss must be at least 1")
    size = (width * ss, height * ss)
    base = background_layer(size)
    cards = [card for card in layout(len(titles), pos, wrap=wrap) if card.visible]
    if cards:
        base.alpha_composite(shadow_pass(cards, size, ss))
        layer = Image.new("RGBA", size, (0, 0, 0, 0))
        for card in cards:  # Painter's order: furthest first, selection last.
            quad = _scaled(card.quad, ss)
            box, coeffs = warp_plan(quad, width=CARD_W * ss, height=CARD_H * ss)
            x0, y0, x1, y1 = box
            if x1 <= x0 or y1 <= y0 or x1 <= 0 or y1 <= 0 or x0 >= size[0] or y0 >= size[1]:
                continue
            texture = compose_card(card.index, titles[card.index], angle=card.angle, ss=ss)
            warped = texture.transform((x1 - x0, y1 - y0), Image.Transform.PERSPECTIVE,
                                       coeffs, Image.Resampling.BICUBIC)
            if card.alpha < 1.0:
                warped.putalpha(warped.getchannel("A").point(
                    lambda value: round(value * card.alpha)))
            _place(layer, warped, x0, y0)
        base.alpha_composite(layer)
    return base.resize((width, height), Image.Resampling.LANCZOS).convert("RGB")
