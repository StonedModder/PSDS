"""Layout: turn a continuous selection position into placed, paint-ordered cards.

``layout`` is pure: the same ``(count, pos)`` always yields the same tuple, in
painter's order (furthest card first, selected card last), which is the draw
order both Pillow and the OpenGL port use. Cards that have turned past
``MAX_VISIBLE_ANGLE`` are still reported — with ``visible=False`` — so the
caller can assert on them without re-deriving the arc.
"""

from dataclasses import dataclass
import math

from coverflow.geometry import (
    ANGLE_STEP,
    CAM_DIST,
    CARD_H,
    CARD_W,
    FOCAL,
    MAX_VISIBLE_ANGLE,
    PX_PER_MM,
    SCREEN_H,
    SCREEN_W,
    SHADOW_PLANE_OFFSET,
    Quad,
    arc_pose,
    mm,
    project_card,
    shadow_plane_y,
    visible,
)

# How much the side cards dim by the time they reach the visibility cut-off.
DIMMING = 0.55
# Never fully transparent while a card is still on screen.
MIN_ALPHA = 0.45


@dataclass(frozen=True, slots=True)
class PlacedCard:
    """One card at its current slot, with everything a renderer needs."""

    index: int
    slot: float
    quad: Quad
    angle: float
    depth: float
    alpha: float
    visible: bool


# Shadow law, transcribed from SPEC 6.3: two coplanar ellipse decals per card,
# each with its own grow / stretch / round / softness / strength. The reference
# re-derives them from the eight projected corners every frame; the arc keeps
# the card square to its tangent, so the projected width span is the only
# input that matters and the law collapses to what is below.
SHADOW_LAYERS = (
    # grow, stretch, round, softness, strength at zero gap, gap softening
    {"grow": mm(0.5), "stretch": 1.12, "round": 0.15, "softness": mm(2.4),
     "strength": 0.66, "gap_soft": mm(0.24), "gap_strength": 22.0},
    {"grow": mm(4.0), "stretch": 1.20, "round": 0.34, "softness": mm(9.0),
     "strength": 0.13, "gap_soft": mm(0.40), "gap_strength": None},
)


@dataclass(frozen=True, slots=True)
class ShadowEllipse:
    """One floor decal: a soft ellipse under a card."""

    centre: tuple
    rx: float
    ry: float
    softness: float
    strength: float


def shadow_ellipses(card: PlacedCard, *, plane_y: float | None = None,
                    gap: float = SHADOW_PLANE_OFFSET) -> tuple:
    """The contact and ambient decals for one card.

    ``gap`` is the vertical distance from the card base to the decal plane: the
    shadow softens as it grows (``softness + gap·k``) and the contact layer
    fades (``0.66 / (1 + gap/22)``), exactly as the reference does when a card
    lifts off the floor.
    """
    if plane_y is None:
        plane_y = shadow_plane_y()
    gap_mm = max(gap, 0.0) / PX_PER_MM
    ellipses = []
    for layer in SHADOW_LAYERS:
        half = card.quad.width_span / 2.0 * layer["stretch"] + layer["grow"]
        strength = layer["strength"]
        if layer["gap_strength"]:
            strength = strength / (1.0 + gap_mm / layer["gap_strength"])
        ellipses.append(ShadowEllipse(
            centre=(card.quad.centroid[0], plane_y),
            rx=half,
            ry=half * layer["round"],
            softness=layer["softness"] + gap_mm * layer["gap_soft"],
            strength=strength * card.alpha,
        ))
    return tuple(ellipses)


def slot_for(index: int, pos: float, count: int, wrap: bool = True) -> float:
    """Signed distance in slots from the current position to ``index``.

    Without wrapping this is simply ``index - pos``. With wrapping the nearest
    equivalent is used, so the last item sits one slot to the left of the
    first and the carousel never shows a hole.
    """
    if count <= 1:
        return 0.0
    offset = index - pos
    if not wrap:
        return offset
    half = count / 2.0
    return (offset + half) % count - half


def alpha_for(angle: float, *, max_angle: float = MAX_VISIBLE_ANGLE) -> float:
    """Dim smoothly with rotation, never below ``MIN_ALPHA``."""
    ratio = min(abs(angle) / max_angle, 1.0) if max_angle else 0.0
    return 1.0 - (1.0 - MIN_ALPHA) * ratio


def layout(count: int, pos: float, *, wrap: bool = True,
           radius: float = None, angle_step: float = ANGLE_STEP,
           focal: float = FOCAL, cam_dist: float = CAM_DIST,
           cx: float = SCREEN_W / 2.0, cy: float = SCREEN_H / 2.0,
           width: float = CARD_W, height: float = CARD_H) -> tuple:
    """Place every card for a continuous position ``pos``.

    Returns a tuple of ``PlacedCard`` in painter's order: ``depth`` descending,
    ties broken by ascending ``index`` so the order never depends on hash
    seeds or float noise. ``count == 0`` yields an empty tuple.
    """
    if count < 0:
        raise ValueError("count must be non-negative")
    if count == 0:
        return ()

    kwargs = {"focal": focal, "cam_dist": cam_dist, "cx": cx, "cy": cy,
              "width": width, "height": height}
    pose_kwargs = {"angle_step": angle_step}
    if radius is not None:
        pose_kwargs["radius"] = radius

    placed = []
    for index in range(count):
        slot = slot_for(index, pos, count, wrap)
        pose = arc_pose(slot, **pose_kwargs)
        quad = project_card(pose, **kwargs)
        placed.append(PlacedCard(
            index=index,
            slot=slot,
            quad=quad,
            angle=pose.angle,
            depth=quad.depth,
            alpha=alpha_for(pose.angle),
            visible=visible(pose.angle),
        ))

    placed.sort(key=lambda card: (-card.depth, card.index))
    return tuple(placed)


def is_settled_pos(pos: float, target: float, epsilon: float = 1e-6) -> bool:
    """Convenience for callers that only have a position and a target."""
    return math.isclose(pos, target, abs_tol=epsilon)
