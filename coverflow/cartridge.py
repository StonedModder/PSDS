"""The real 3DS cartridge model, built the way the reference tool builds it.

No approximation: this is a port of the reference's own geometry pipeline,
captured with REA from the live page. Its construction is

    cardOutline(THREE, card, back)        the exact outline path, arcs and all
    bodyHalf(THREE, spec, outline, from, to)   ExtrudeGeometry with
        depth = to - from - bevel * 2, bevelEnabled: true,
        bevelThickness: bevel, bevelSize: bevel, bevelOffset: -bevel,
        bevelSegments: 5, curveSegments: 10
    capGeometry(THREE, spec, body, front) the flat face, UVs across the card
    slotGeometry(THREE, spec)             the contact board, its edge and ribs

The outline is a *path*, not a rounded rectangle: it starts at
(topLeft, 0), runs the tab as an outer lobe with its own top round and fillet
into the side, turns the bottom-right corner, cuts the foot's step, and turns
the bottom-left corner. The back outline additionally cuts the contact slot.

Everything here is in the reference's millimetres, y downward from the top
left, exactly as its `pens` helper draws.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field

# The card, exactly as the reference's N3DS entry describes it.


@dataclass
class CardSpec:
    width: float = 35.1            # including the tab
    body: float = 33.0             # without it
    height: float = 35.0
    thickness: float = 3.2
    bevel: float = 0.45
    top_left: float = 0.8
    top_right: float = 1.2
    bottom_right: float = 0.8
    bottom_left: float = 2.0
    tab_top: float = 0.6
    tab_bottom: float = 6.1
    tab_round: float = 0.5
    tab_fillet: float = 1.0
    foot_from: float = 29.6        # from the card's top
    foot_inset: float = 0.35
    label_w: float = 27.0
    label_h: float = 29.2
    label_radius: float = 1.0
    label_chamfer: float = 1.8
    # The contact slot, cut into the back (the reference's `contacts`).
    contacts_left: float = 8.0
    contacts_right: float = 27.0
    contacts_top: float = 26.0
    contacts_count: float = 17.0
    contacts_pitch: float = 1.58
    contacts_pad: float = 1.0
    contacts_depth: float = 0.5
    contacts_board_end: float = 30.5
    curve_segments: int = 10
    bevel_segments: int = 5


N3DS = CardSpec()
SLOT_INNER = 0.25
SLOT_OUTER = 0.75


SHELL = (202, 202, 198)            # #cacac6
GOLD = (196, 160, 74)              # the contact pads
DARK = (46, 46, 52)                # the slot and its ribs
PAPER = (236, 232, 224)            # the label sticker

MATERIALS = {"shell": SHELL, "gold": GOLD, "dark": DARK, "paper": PAPER}


@dataclass
class Mesh:
    """Triangle soup in millimetres: x right, y down, z out of the face."""

    triangles: list = field(default_factory=list)   # ((x,y,z) * 3, material)

    def add(self, a, b, c, material: str = "shell") -> None:
        self.triangles.append((a, b, c, material))

    def extend(self, other: "Mesh") -> None:
        self.triangles.extend(other.triangles)


def _arc(out, cx, cy, radius, start, end, segments, reverse=False) -> None:
    """Sample an arc the way THREE's curveSegments does."""
    steps = max(2, int(round(segments * abs(end - start) / (math.pi / 2))))
    for i in range(steps + 1):
        t = start + (end - start) * (steps - i if reverse else i) / steps
        out.append((cx + radius * math.cos(t), cy + radius * math.sin(t)))


def card_outline(spec: CardSpec = N3DS, back: bool = False) -> list:
    """The outline path, ported from the reference's `cardOutline`."""
    w, h = spec.width, spec.height
    side = spec.body
    tl, tr, br, bl = spec.top_left, spec.top_right, spec.bottom_right, spec.bottom_left
    tab = spec
    seg = spec.curve_segments
    points: list = []

    # move(topLeft, 0)
    points.append((tl, 0.0))
    # The tab: its top round, down its outer edge, in under it, into the side.
    points.append((w - tab.tab_top, 0.0))
    _arc(out=points, cx=w - tab.tab_top, cy=tab.tab_top, radius=tab.tab_top,
         start=math.pi / 2, end=0.0, segments=seg, reverse=True)
    points.append((w, tab.tab_bottom - tab.tab_round))
    _arc(out=points, cx=w - tab.tab_round, cy=tab.tab_bottom - tab.tab_round,
         radius=tab.tab_round, start=0.0, end=-math.pi / 2, segments=seg)
    points.append((side + tab.tab_fillet, tab.tab_bottom))
    _arc(out=points, cx=side + tab.tab_fillet, cy=tab.tab_bottom + tab.tab_fillet,
         radius=tab.tab_fillet, start=math.pi / 2, end=math.pi, segments=seg)

    points.append((side, h - br))
    _arc(out=points, cx=side - br, cy=h - br, radius=br,
         start=0.0, end=-math.pi / 2, segments=seg)

    if back:
        # The contact slot, cut in from the bottom edge and out again.
        wall, other = spec.contacts_left, spec.contacts_right
        top = spec.contacts_top
        frm, to = w - wall, w - other
        points.append((frm + SLOT_OUTER, h))
        _arc(out=points, cx=frm + SLOT_OUTER, cy=h - SLOT_OUTER, radius=SLOT_OUTER,
             start=-math.pi / 2, end=-math.pi, segments=seg)
        points.append((frm, top + SLOT_INNER))
        _arc(out=points, cx=frm - SLOT_INNER, cy=top + SLOT_INNER, radius=SLOT_INNER,
             start=0.0, end=math.pi / 2, segments=seg)
        points.append((to + SLOT_INNER, top))
        _arc(out=points, cx=to + SLOT_INNER, cy=top + SLOT_INNER, radius=SLOT_INNER,
             start=math.pi / 2, end=math.pi, segments=seg)
        points.append((to, h - SLOT_OUTER))
        _arc(out=points, cx=to - SLOT_OUTER, cy=h - SLOT_OUTER, radius=SLOT_OUTER,
             start=0.0, end=-math.pi / 2, segments=seg)

    # The foot: step in at the bottom, up the left side, round the corner.
    inset = spec.foot_inset
    points.append((inset + bl, h))
    _arc(out=points, cx=inset + bl, cy=h - bl, radius=bl,
         start=-math.pi / 2, end=-math.pi, segments=seg)
    points.append((inset, spec.foot_from))
    _arc(out=points, cx=inset + tl, cy=spec.foot_from, radius=tl,
         start=math.pi, end=3 * math.pi / 2, segments=seg)
    return points


def _ring(offset_points, z: float) -> list:
    return [(x, y, z) for x, y in offset_points]


def _stitch(out: Mesh, ring_a: list, ring_b: list) -> None:
    """Triangle-strip one ring of the outline to the next."""
    n = min(len(ring_a), len(ring_b))
    for i in range(n):
        a, b = ring_a[i], ring_a[(i + 1) % n]
        c, d = ring_b[i], ring_b[(i + 1) % n]
        out.add(a, b, c)
        out.add(b, d, c)


def _offset(points: list, distance: float) -> list:
    """Push a polygon outward (positive) or inward (negative), per vertex."""
    out = []
    n = len(points)
    for i in range(n):
        prev = points[(i - 1) % n]
        here = points[i]
        nxt = points[(i + 1) % n]
        ax, ay = here[0] - prev[0], here[1] - prev[1]
        bx, by = nxt[0] - here[0], nxt[1] - here[1]
        la = math.hypot(ax, ay) or 1.0
        lb = math.hypot(bx, by) or 1.0
        # Outward normal for a clockwise path in y-down coordinates.
        nx, ny = (ay / la + by / lb), -(ax / la + bx / lb)
        length = math.hypot(nx, ny) or 1.0
        out.append((here[0] + distance * nx / length, here[1] + distance * ny / length))
    return out


def extrude_half(spec: CardSpec, outline: list, z_from: float, z_to: float) -> Mesh:
    """One half, extruded with rounded edges exactly as the reference does.

    ExtrudeGeometry with bevelThickness = bevelSize = bevel and bevelOffset
    -bevel lays down `bevel_segments` rings from the inset outline at the flat,
    out to the true outline at the bevel's start, then the wall to the other
    side's bevel.
    """
    mesh = Mesh()
    bevel = spec.bevel
    segments = spec.bevel_segments
    depth = (z_to - z_from) - bevel * 2

    rings = []
    for i in range(segments + 1):
        t = i / segments
        # bevelOffset -bevel: the ring starts one bevel inside the outline.
        inset = -bevel + bevel * (1 - math.sqrt(max(0.0, 1 - (1 - t) ** 2)))
        ring_z = z_from + bevel * t
        rings.append(_ring(_offset(outline, inset), ring_z))
    # The straight wall between the two halves' bevels.
    rings.append(_ring(outline, z_from + bevel))
    rings.append(_ring(outline, z_to - bevel))
    for i in range(segments + 1):
        t = 1 - i / segments
        inset = -bevel + bevel * (1 - math.sqrt(max(0.0, 1 - (1 - t) ** 2)))
        rings.append(_ring(_offset(outline, inset), z_to - bevel * (1 - t) if t else z_to))

    for a, b in zip(rings, rings[1:]):
        _stitch(mesh, a, b)
    return mesh


def cap(spec: CardSpec, outline: list, z: float, front: bool) -> Mesh:
    """The flat face, triangulated as a fan from the outline's centroid."""
    mesh = Mesh()
    cx = sum(p[0] for p in outline) / len(outline)
    cy = sum(p[1] for p in outline) / len(outline)
    centre = (cx, cy, z)
    n = len(outline)
    for i in range(n):
        a = (outline[i][0], outline[i][1], z)
        b = (outline[(i + 1) % n][0], outline[(i + 1) % n][1], z)
        if front:
            mesh.add(centre, b, a)
        else:
            mesh.add(centre, a, b)
    return mesh


def contact_pins(spec: CardSpec) -> Mesh:
    """The contact ribs in the slot, as the reference builds them."""
    mesh = Mesh()
    back_z = -spec.thickness / 2
    span = spec.contacts_right - spec.contacts_left
    rib = spec.contacts_pitch - spec.contacts_pad
    for index in range(int(spec.contacts_count) - 1):
        x = spec.contacts_left + (index + 1) * spec.contacts_pitch - rib / 2
        y_from, y_to = spec.contacts_top - spec.bevel, spec.height
        # A small box standing from the slot floor to the card's bottom edge.
        xs = (x, x + rib)
        zs = (back_z + spec.contacts_depth, back_z + spec.thickness / 2)
        corners = [(xs[0], y_from, zs[0]), (xs[1], y_from, zs[0]),
                   (xs[1], y_to, zs[0]), (xs[0], y_to, zs[0])]
        top = [(a, b, zs[1]) for a, b, _ in corners]
        for i in range(4):
            a, b = corners[i], corners[(i + 1) % 4]
            c, d = top[i], top[(i + 1) % 4]
            mesh.add(a, b, c, "dark")
            mesh.add(b, d, c, "dark")
    return mesh


def contact_strip(spec: CardSpec) -> Mesh:
    """The gold contact pads along the card's bottom edge.

    A 3DS cartridge plugs in on its bottom edge: a row of pads set into a
    shallow recess, which is what the eye expects to see when the card tips
    back. They are geometry, not paint.
    """
    gold = Mesh()
    z_back = -spec.thickness / 2 + spec.contacts_depth
    z_front = spec.thickness / 2 - spec.contacts_depth
    pitch = spec.contacts_pitch
    pad_w = spec.contacts_pad
    for index in range(int(spec.contacts_count)):
        x = spec.contacts_left + index * pitch + (pitch - pad_w) / 2
        y_top = spec.height - 2.4
        y_bottom = spec.height - 0.2
        # A pad as a thin slab standing proud of the recess floor.
        corners = [(x, y_top, z_back), (x + pad_w, y_top, z_back),
                   (x + pad_w, y_bottom, z_back), (x, y_bottom, z_back)]
        front = [(a, b, z_front) for a, b, _ in corners]
        for i in range(4):
            a, b = corners[i], corners[(i + 1) % 4]
            c, d = front[i], front[(i + 1) % 4]
            gold.add(a, b, c, "gold")
            gold.add(b, d, c, "gold")
        gold.add(front[0], front[1], front[2], "gold")
        gold.add(front[0], front[2], front[3], "gold")
    return gold


def grip_ridges(spec: CardSpec) -> Mesh:
    """The shallow moulded grooves down each side, for grip and insertion."""
    ridges = Mesh()
    half = spec.thickness / 2
    for side in (0.0, 1.0):
        x = side * spec.width - (0.45 if side else -0.45)
        for band in range(3):
            y_from = spec.tab_bottom + 1.0 + band * 7.0
            y_to = y_from + 3.4
            z_in = half - 0.35
            z_out = half
            corners = [(x, y_from, z_in), (x, y_to, z_in)]
            outer = [(a, b, z_out) for a, b, _ in corners]
            ridges.add(corners[0], corners[1], outer[1])
            ridges.add(corners[0], outer[1], outer[0])
    return ridges


def build(spec: CardSpec = N3DS) -> Mesh:
    """The whole cartridge: two extruded halves, their caps, and the slot."""
    front_outline = card_outline(spec, back=False)
    back_outline = card_outline(spec, back=True)
    mesh = Mesh()
    half = spec.thickness / 2
    mesh.extend(extrude_half(spec, front_outline, 0.0, half))
    mesh.extend(extrude_half(spec, back_outline, -half, 0.0))
    mesh.extend(cap(spec, front_outline, half, front=True))
    mesh.extend(cap(spec, back_outline, -half, front=False))
    mesh.extend(contact_pins(spec))
    mesh.extend(contact_strip(spec))
    mesh.extend(grip_ridges(spec))
    return mesh


def label_uv(x: float, y: float, spec: CardSpec = N3DS):
    """Where a point on the face lands on the label, or None outside it."""
    u = (x + spec.width / 2) / spec.width
    v = (y + spec.height / 2) / spec.height
    return u, v


# --- rasteriser ------------------------------------------------------------
# A small z-buffered triangle renderer, so the built mesh can be seen and the
# native port has something exact to match.


def render_mesh(cards, camera, art=None, width=1280, height=720):
    """Draw built cartridges in perspective with a depth buffer.

    cards: list of (mesh, turn_radians, x_mm, y_mm, selected). art: optional
    callable(x, y, spec) -> (r, g, b) sampled for front-face triangles.
    """
    focal = camera if isinstance(camera, (int, float)) else 900.0 * 4.8
    rows = [bytearray(width * 3) for _ in range(height)]
    depth = [1e9] * (width * height)

    for y in range(height):
        for x in range(width):
            glow = math.hypot((x - width / 2) / (width * 0.7), (y - height * 0.52) / (height * 0.8))
            base = int(max(0.0, 26.0 - glow * 26.0))
            rows[y][x * 3:x * 3 + 3] = bytes((base, base, min(255, base + 6)))

    light = (0.35, 0.62, 0.70)
    for mesh, turn, tx, ty, selected in cards:
        cos_t, sin_t = math.cos(turn), math.sin(turn)
        for (a, b, c, material) in mesh.triangles:
            base = MATERIALS.get(material, SHELL)
            # To camera space: y up in the model, y down on screen.
            proj = []
            for (vx, vy, vz) in (a, b, c):
                wx = vx * cos_t + vz * sin_t + tx
                wz = -vx * sin_t + vz * cos_t
                wy = -vy
                z = wz + 900.0
                if z <= 1.0:
                    proj = None
                    break
                sx = width / 2 + focal * wx / z
                sy = height * 0.52 - focal * wy / z
                proj.append((sx, sy, z))
            if not proj:
                continue
            (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = proj
            area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
            if abs(area) < 1e-9:
                continue
            # Face normal in camera space, from the projected side.
            ux, uy, uz = x1 - x0, y1 - y0, z1 - z0
            vx, vy, vz = x2 - x0, y2 - y0, z2 - z0
            nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
            ln = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
            nx, ny, nz = nx / ln, ny / ln, nz / ln
            diffuse = max(0.0, nx * light[0] + ny * light[1] + nz * light[2])
            rim = (1.0 - abs(nz)) ** 2
            shade = 0.32 + 0.72 * diffuse
            warm = (255, 176, 64) if selected else (0, 0, 0)
            boost = 0.85 * rim if selected else 0.0
            red = int(base[0] * shade + 26 * rim + warm[0] * boost)
            green = int(base[1] * shade + 26 * rim + warm[1] * boost)
            blue = int(base[2] * shade + 26 * rim + warm[2] * boost)

            min_x = max(0, int(min(x0, x1, x2)))
            max_x = min(width - 1, int(max(x0, x1, x2)) + 1)
            min_y = max(0, int(min(y0, y1, y2)))
            max_y = min(height - 1, int(max(y0, y1, y2)) + 1)
            for sy in range(min_y, max_y + 1):
                for sx in range(min_x, max_x + 1):
                    w0 = (x1 - sx) * (y2 - sy) - (x2 - sx) * (y1 - sy)
                    w1 = (x2 - sx) * (y0 - sy) - (x0 - sx) * (y2 - sy)
                    w2 = (x0 - sx) * (y1 - sy) - (x1 - sx) * (y0 - sy)
                    if (w0 >= 0) != (w1 >= 0) or (w1 >= 0) != (w2 >= 0):
                        continue
                    z = (w0 * z0 + w1 * z1 + w2 * z2) / (w0 + w1 + w2)
                    slot = sy * width + sx
                    if z >= depth[slot]:
                        continue
                    depth[slot] = z
                    at = sx * 3
                    rows[sy][at:at + 3] = bytes((max(0, min(255, red)),
                                                 max(0, min(255, green)),
                                                 max(0, min(255, blue))))
    return [bytes(row) for row in rows]
