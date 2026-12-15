"""Host-testable reference coverflow renderer (Pillow only).

This package is the specification the native OpenGL coverflow must match. It
splits into three testable pieces and one output stage:

``geometry``   arc placement, pinhole projection, quad warping maths;
``animation``  selection state and deterministic eased snapping;
``layout``     which cards are on the arc, their order and their alpha;
``card``       the layer stack that makes a card look like a cartridge;
``scene``      compositing a frame;
``preview``    writing the 512x288 reference PNGs.

The geometry constants are in ``coverflow.geometry`` and are reported by
``python -m coverflow.preview`` output; the tests in ``tests/coverflow`` are the
contract, not this docstring.
"""

from coverflow.animation import NavState, advance, press, select, settle, step
from coverflow.card import compose_card, default_title
from coverflow.geometry import (
    ANGLE_STEP,
    ARC_RADIUS,
    CAM_DIST,
    CARD_H,
    CARD_W,
    FOCAL,
    MAX_VISIBLE_ANGLE,
    SCREEN_H,
    SCREEN_W,
)
from coverflow.layout import PlacedCard, layout
from coverflow.preview import preview_name, render_preview, write_previews
from coverflow.scene import render_scene

__all__ = [
    "ANGLE_STEP", "ARC_RADIUS", "CAM_DIST", "CARD_H", "CARD_W", "FOCAL",
    "MAX_VISIBLE_ANGLE", "SCREEN_H", "SCREEN_W",
    "NavState", "PlacedCard", "advance", "compose_card", "default_title",
    "layout", "press", "preview_name", "render_preview", "render_scene",
    "select", "settle", "step", "write_previews",
]
