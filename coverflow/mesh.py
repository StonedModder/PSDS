"""A real 3D Nintendo 3DS cartridge, rendered from an analytic solid.

The reference tool builds its card as a THREE Shape extruded with rounded
edges (`ExtrudeGeometry`, bevel 0.45, five bevel segments) in two halves. This
module models the same object as a solid of revolution-free signed distance:
the 2D cartridge outline (tab notch, foot step, the four asymmetric corner
radii) extruded to 3.2 mm with edge rounding, which is the same shape without
faceting. Rays are cast per pixel in the card's own millimetre space, so
rotation, perspective and shading are real, and the label recess carries each
game's art.

Geometry constants come from the REA capture of the reference tool's source
(`N3DS` in the page's own script):

    shell   #cacac6        width 35.1 mm (body 33 mm)
    tab     bottom 6.1, round 0.5, fillet 1.0
    label   27 x 29.2 mm, radius 1.0, chamfer 1.8
    foot    from 29.6 mm, inset 0.35
    corners TL 0.8  TR 1.2  BR 0.8  BL 2.0
    thickness 3.2 mm, edge rounding 0.45 mm

Scale: 4.8 px per millimetre, the same as the coverflow geometry.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field

PX_PER_MM = 4.8

# Millimetre constants, from the reference's own card definition.
WIDTH = 35.1
BODY = 33.0
HEIGHT = 35.0
THICKNESS = 3.2
ROUNDING = 0.75
SHELL = (202, 202, 198)          # #cacac6

TAB_BOTTOM = 6.1                 # how far the notch runs down from the top
TAB_ROUND = 0.5
TAB_FILLET = 1.0

LABEL_W = 27.0
LABEL_H = 29.2
LABEL_RADIUS = 1.0
LABEL_CHAMFER = 1.8

FOOT_FROM = 29.6                 # the step near the bottom, measured from the top
FOOT_INSET = 0.35

CORNER_TL, CORNER_TR, CORNER_BR, CORNER_BL = 0.8, 1.2, 0.8, 2.0


@dataclass
class Camera:
    """The coverflow's camera: perspective at the reference's focal length.

    `focal` is in pixels per millimetre at the card plane, so a 35.1 mm
    cartridge spans the reference's 168 px.
    """

    focal: float = 900.0 * 4.8
    distance: float = 900.0
    width: int = 1280
    height: int = 720


@dataclass
class Card:
    """One cartridge in the row: where it stands, and what its label shows."""

    x: float = 0.0                # millimetres, along the row
    y: float = 0.0
    turn: float = 0.0             # radians about the vertical axis
    lift: float = 0.0             # millimetres of idle bob
    art: list = field(default_factory=list)   # flat RGB rows, LABEL_W*PX by LABEL_H*PX
    art_w: int = 0
    art_h: int = 0
    selected: bool = False                     # the chosen cart catches a warm rim


def _rounded_box(px: float, py: float, cx: float, cy: float, hx: float, hy: float,
                  radii) -> float:
    """Distance to a rectangle with a different round per corner, in millimetres.

    radii is (top-left, top-right, bottom-right, bottom-left).
    """
    # Pick the corner this point belongs to, then use its radius.
    right = px >= cx
    top = py >= cy
    radius = (radii[0] if not right and top else radii[1] if right and top else
              radii[2] if right and not top else radii[3])
    dx = abs(px - cx) - (hx - radius)
    dy = abs(py - cy) - (hy - radius)
    outside = math.hypot(max(dx, 0.0), max(dy, 0.0))
    return outside + min(max(dx, dy), 0.0) - radius


def outline_sdf(px: float, py: float) -> float:
    """Distance to the 3DS cartridge outline.

    The reference's card is 35.1 mm wide *including* its tab: the body is
    33 mm and the tab protrudes on the top-left edge, running 6.1 mm down.
    The bottom of the card steps in by 0.35 mm (the foot). Origin at the
    centre, x right, y up.
    """
    half_body = BODY / 2.0
    half_height = HEIGHT / 2.0

    body = _rounded_box(px, py, 0.0, 0.0, half_body, half_height,
                        (CORNER_TL, CORNER_TR, CORNER_BR, CORNER_BL))

    # The tab: a rounded lobe sticking out past the body's left edge.
    tab_width = WIDTH - BODY
    tab = _rounded_box(px, py, -half_body - tab_width / 2.0,
                       half_height - TAB_BOTTOM / 2.0,
                       tab_width / 2.0 + TAB_FILLET, TAB_BOTTOM / 2.0,
                       (TAB_ROUND, TAB_ROUND, TAB_ROUND, TAB_ROUND))
    outline = min(body, tab)      # union: the tab is part of the card

    # The foot: the bottom step, a little narrower than the body.
    foot_height = HEIGHT - FOOT_FROM
    foot = _rounded_box(px, py, 0.0, -half_height + foot_height / 2.0,
                        half_body - FOOT_INSET, foot_height / 2.0,
                        (0.35, 0.35, 0.35, 0.35))
    outline = min(outline, foot)
    return outline


def label_sdf(x: float, y: float, z: float) -> float:
    """The label recess: a shallow inset panel on the front face, chamfered."""
    panel = _rounded_box(x, y, 0.0, 0.0, LABEL_W / 2.0, LABEL_H / 2.0,
                          (LABEL_RADIUS, LABEL_RADIUS, LABEL_RADIUS, LABEL_RADIUS))
    depth = (THICKNESS / 2.0 - 0.12) - z        # positive where the recess cuts
    return max(panel - LABEL_CHAMFER * 0.25, depth)


def solid_sdf(x: float, y: float, z: float) -> float:
    """Distance to the solid: the outline extruded to THICKNESS, edges rounded."""
    d = outline_sdf(x, y)
    d = max(d, -label_sdf(x, y, z))             # cut the label recess in
    dz = abs(z) - (THICKNESS / 2.0 - ROUNDING)
    ox, oy, oz = max(d, 0.0), 0.0, max(dz, 0.0)
    outside = math.hypot(d if d > 0 else 0.0, dz if dz > 0 else 0.0)
    inside = min(max(d, dz), 0.0)
    return outside + inside - ROUNDING


def label_at(x: float, y: float) -> bool:
    """Whether a point on the front face falls inside the label recess."""
    return abs(x) <= LABEL_W / 2.0 - LABEL_RADIUS and abs(y) <= LABEL_H / 2.0 - LABEL_RADIUS


def _normal(x: float, y: float, z: float, step: float = 0.02) -> tuple[float, float, float]:
    nx = solid_sdf(x + step, y, z) - solid_sdf(x - step, y, z)
    ny = solid_sdf(x, y + step, z) - solid_sdf(x, y - step, z)
    nz = solid_sdf(x, y, z + step) - solid_sdf(x, y, z - step)
    length = math.hypot(nx, ny, nz) or 1.0
    return nx / length, ny / length, nz / length


def render(cards: list, camera: Camera, art_scale: float = 1.0) -> list:
    """Ray-cast the cartridges. Returns flat RGB rows, width*3 per row."""
    width, height = camera.width, camera.height
    rows = [bytearray(width * 3) for _ in range(height)]
    depth = [1e9] * (width * height)        # cards occlude by distance, not order

    # The room: dark, with a soft light pool where the row sits.
    for y in range(height):
        for x in range(width):
            glow = math.hypot((x - width / 2) / (width * 0.7), (y - height * 0.52) / (height * 0.8))
            base = int(max(0.0, 26.0 - glow * 26.0))
            rows[y][x * 3 + 0] = base
            rows[y][x * 3 + 1] = base
            rows[y][x * 3 + 2] = min(255, base + 6)

    # Light from above and slightly in front, like the reference's studio.
    light = (0.35, 0.62, 0.70)

    for card in cards:
        cos_t, sin_t = math.cos(card.turn), math.sin(card.turn)
        # The card's bounding sphere, to skip empty pixels.
        radius = math.hypot(WIDTH, HEIGHT) / 2.0
        cx_screen = width / 2.0 + camera.focal * (card.x / (camera.distance - card.y))
        cy_screen = height * 0.52 - camera.focal * (card.lift / (camera.distance - card.y))
        reach = camera.focal * radius / (camera.distance - card.y) * 1.25

        x0, x1 = max(0, int(cx_screen - reach)), min(width, int(cx_screen + reach) + 1)
        y0, y1 = max(0, int(cy_screen - reach)), min(height, int(cy_screen + reach) + 1)

        for sy in range(y0, y1):
            row = rows[sy]
            for sx in range(x0, x1):
                # Ray through this pixel, in world millimetres.
                dir_x = (sx - width / 2.0) / camera.focal
                dir_y = (height * 0.52 - sy) / camera.focal
                dir_z = -1.0                       # the camera looks toward the row

                # March in card-local space: rotate the ray by -turn.
                ox, oy, oz = 0.0, 0.0, camera.distance
                rx = cos_t * (ox - card.x) + sin_t * (oz - 0.0)
                rz = -sin_t * (ox - card.x) + cos_t * (oz - 0.0)
                dx = cos_t * dir_x + sin_t * dir_z
                dz = -sin_t * dir_x + cos_t * dir_z
                px, py, pz = rx, oy - card.lift, rz
                py += 0.0

                hit = -1.0
                travelled = 0.0
                for _ in range(64):
                    distance = solid_sdf(px, py, pz)
                    if distance < 0.02:
                        hit = travelled
                        break
                    travelled += distance
                    px += dx * distance
                    py += dir_y * distance
                    pz += dz * distance
                    if travelled > camera.distance * 1.6:
                        break
                if hit < 0.0:
                    continue

                nx, ny, nz = _normal(px, py, pz)
                diffuse = max(0.0, nx * light[0] + ny * light[1] + nz * light[2])
                rim = (1.0 - abs(nz)) ** 2
                spec = max(0.0, nx * light[0] + ny * light[1] + nz * light[2]) ** 18
                # Ambient occlusion: the label recess and the underside sit darker.
                ao = 0.82 if (on_label := (abs(px) < LABEL_W / 2.0 and abs(py) < LABEL_H / 2.0)) else 1.0

                # Moulded plastic: the face carries a soft vertical gradient and
                # the bevels catch a brighter band, like a moulded shell.
                face_gradient = 1.06 - 0.16 * (py + HEIGHT / 2.0) / HEIGHT
                edge_lift = max(0.0, 1.0 - abs(nz)) * 0.55
                on_face = nz > 0.85 and pz > THICKNESS / 2.0 - 0.2
                if on_face and label_at(px, py) and card.art:
                    # The label recess: the game's own art, clipped to the inset.
                    u = (px + LABEL_W / 2.0) / LABEL_W
                    v = 1.0 - (py + LABEL_H / 2.0) / LABEL_H
                    ax = min(card.art_w - 1, max(0, int(u * card.art_w)))
                    ay = min(card.art_h - 1, max(0, int(v * card.art_h)))
                    red, green, blue = card.art[ay][ax * 3: ax * 3 + 3]
                    shade = 0.35 + 0.75 * diffuse
                    red, green, blue = int(red * shade), int(green * shade), int(blue * shade)
                else:
                    shade = ((0.30 + 0.72 * diffuse) * face_gradient + edge_lift) * ao
                    warm = (255, 176, 64)
                    boost = (0.85 * rim) if card.selected else 0.0   # selection rim glow
                    red = int(SHELL[0] * shade + 70 * spec + 26 * rim + warm[0] * boost)
                    green = int(SHELL[1] * shade + 70 * spec + 26 * rim + warm[1] * boost)
                    blue = int(SHELL[2] * shade + 70 * spec + 26 * rim + warm[2] * boost)

                at = sx * 3
                slot = sy * width + sx
                if hit >= depth[slot]:
                    continue
                depth[slot] = hit
                row[at + 0] = max(0, min(255, red))
                row[at + 1] = max(0, min(255, green))
                row[at + 2] = max(0, min(255, blue))
    return [bytes(row) for row in rows]
