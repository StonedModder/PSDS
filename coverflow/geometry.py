"""Arc placement and perspective projection for the PSDS coverflow.

Coordinate system, in world units where 1 unit is one screen pixel at the
selected card's plane:

* ``x`` grows to the right, ``y`` grows downwards, ``z`` grows away from the
  viewer. The camera sits at ``z = -CAM_DIST`` looking down +z, so a card at
  ``z = 0`` is a distance ``CAM_DIST`` from the eye.
* The selected card sits at the origin and faces the viewer *square on*.
* The other cards sit on a circle of radius ``ARC_RADIUS`` centred at
  ``(0, ARC_RADIUS)`` in the x/z plane, spaced ``ANGLE_STEP`` apart in arc
  angle. A card at arc angle ``a`` is therefore at ``(R sin a, R(1 - cos a))``
  and is rotated by exactly ``a``, which is the tangent of the circle: the
  card plane stays tangent to the arc, so neighbours turn away, recede and
  foreshorten together, exactly as a physical carousel does.
* Projection is a true pinhole: ``screen = centre + FOCAL * world / depth``
  with ``depth = CAM_DIST + z``. Nothing here is an approximation of an
  affine skew, so a rotated card projects to a genuine trapezoid.

Everything in this module is a pure function of its arguments. The native
OpenGL port reproduces these formulas; ``tests/coverflow`` is the contract.
"""

from dataclasses import dataclass
import math

# Screen: the 3DS top screen, also the preview frame size.
SCREEN_W = 512
SCREEN_H = 288

# Pinhole camera. FOCAL == CAM_DIST means the selected card keeps 1:1 scale.
FOCAL = 900.0
CAM_DIST = 900.0

# Carousel. Ours, not the reference's (SPEC 12.1): ARC_RADIUS, ANGLE_STEP and
# MAX_VISIBLE_ANGLE stay exactly as specified, and at CARD_W = 168 they give a
# neighbour offset of 270*sin18 = 83.4 px and 1 - 83.4/168 = 50.4 % overlap.
ARC_RADIUS = 270.0
ANGLE_STEP = math.radians(18.0)
# Beyond this the card is edge-on or showing its back, so it is not drawn.
MAX_VISIBLE_ANGLE = math.radians(80.0)

# Scale: 288 px / 60 mm framed height (SPEC 4). Every millimetre below is
# multiplied by this, so card and print measurements stay in the reference's
# own units.
PX_PER_MM = 4.8


def mm(value: float) -> float:
    """Millimetres to world units (== pixels at the selected plane)."""
    return value * PX_PER_MM


@dataclass(frozen=True, slots=True)
class CardKind:
    """One cartridge family, in millimetres (SPEC 3.1), exposed in pixels."""

    name: str
    width_mm: float
    height_mm: float
    thickness_mm: float
    bevel_mm: float
    shell: tuple

    @property
    def width(self) -> float:
        return mm(self.width_mm)

    @property
    def height(self) -> float:
        return mm(self.height_mm)

    @property
    def thickness(self) -> float:
        """The moulded side, i.e. how thick the card reads when it turns."""
        return mm(self.thickness_mm)

    @property
    def bevel(self) -> float:
        return mm(self.bevel_mm)


KINDS = {
    "3ds": CardKind("3ds", 35.1, 35.0, 3.2, 0.45, (202, 202, 198)),
    "ds": CardKind("ds", 33.0, 35.0, 3.2, 0.45, (58, 64, 62)),
    "gba": CardKind("gba", 57.0, 34.5, 6.6, 0.40, (85, 87, 90)),
}
DEFAULT_KIND = "3ds"

# The card the arc is sized for (SPEC 11.3: 168 x 168 for the 3DS kind).
CARD_W = 168.0
CARD_H = 168.0
CARD_THICKNESS = KINDS[DEFAULT_KIND].thickness
CARD_BEVEL = KINDS[DEFAULT_KIND].bevel

# Label plate, 3DS front face (SPEC 3.4), in world units.
LABEL_X = mm(2.8)
LABEL_Y = mm(2.0)
LABEL_W = mm(27.0)
LABEL_H = mm(29.2)
LABEL_RADIUS = mm(1.0)
LABEL_CHAMFER_BOTTOM_LEFT = mm(1.8)
LABEL_GAP = mm(0.6)
# Print bands (SPEC 8): header strip, publisher strip, artwork inset.
HEADER_H = mm(5.0)
PUBLISHER_H = mm(3.4)
ART_X = LABEL_X
ART_Y = LABEL_Y + HEADER_H
ART_W = LABEL_W
ART_H = LABEL_H - HEADER_H - PUBLISHER_H
# Embossed seal, drawn as relief with no ink (SPEC 8): y, w, h, depth, draft.
SEAL_Y = mm(31.7)
SEAL_W = mm(9.6)
SEAL_H = mm(1.8)
SEAL_DEPTH = mm(0.35)
SEAL_DRAFT = mm(0.45)
# Die-cut hairline around the label plate (SPEC 8, layer 8).
DIE_CUT = mm(0.1)

# Shadow decal plane: the reference's floor sits FLOOR_REACH + FLOOR_GAP below
# the card centre (SPEC 4), which for a 288 px frame is 63 px below the card
# base and therefore outside the picture. PSDS keeps the two-ellipse law of
# SPEC 6.3 but lifts the decal plane to SHADOW_PLANE_OFFSET below the base so
# the contact ellipse stays in frame.
SHADOW_PLANE_OFFSET = 10.0

Point2 = tuple[float, float]
Point3 = tuple[float, float, float]


@dataclass(frozen=True, slots=True)
class Pose:
    """A card's place on the arc: centre in world x/z plus its y rotation."""

    x: float
    z: float
    angle: float


@dataclass(frozen=True, slots=True)
class Quad:
    """A card projected to screen space, corners clockwise from top-left."""

    points: tuple[Point2, Point2, Point2, Point2]
    depth: float
    angle: float
    # Projection of the card's *centre*, which under perspective is not the
    # mean of the four corners. Layout and tests anchor on this point.
    centre: Point2 = (0.0, 0.0)

    def __iter__(self):
        return iter(self.points)

    def __len__(self):
        return 4

    def __getitem__(self, index):
        return self.points[index]

    @property
    def centroid(self) -> Point2:
        """Where the card's centre landed on screen."""
        return self.centre

    @property
    def corner_mean(self) -> Point2:
        return (sum(p[0] for p in self.points) / 4.0,
                sum(p[1] for p in self.points) / 4.0)

    @property
    def width_span(self) -> float:
        xs = [p[0] for p in self.points]
        return max(xs) - min(xs)

    @property
    def height_span(self) -> float:
        ys = [p[1] for p in self.points]
        return max(ys) - min(ys)


def arc_pose(offset: float, *, radius: float = ARC_RADIUS,
             angle_step: float = ANGLE_STEP) -> Pose:
    """Place the card ``offset`` slots from the selection on the arc."""
    angle = offset * angle_step
    return Pose(radius * math.sin(angle), radius * (1.0 - math.cos(angle)), angle)


def project(x: float, y: float, z: float, *, focal: float = FOCAL,
            cam_dist: float = CAM_DIST, cx: float = SCREEN_W / 2.0,
            cy: float = SCREEN_H / 2.0) -> Point3:
    """Pinhole projection: returns ``(screen_x, screen_y, depth)``."""
    depth = cam_dist + z
    scale = focal / depth
    return (cx + x * scale, cy + y * scale, depth)


def pose_point(pose: Pose, x: float, y: float) -> Point3:
    """Lift a card-local ``(x, y)`` into world space through the arc rotation.

    The rotation is about +y with the card's local x axis becoming
    ``(cos a, 0, sin a)``: at positive angle the card's right edge swings away
    from the viewer, which is what keeps the plane tangent to the arc.
    """
    cos_a = math.cos(pose.angle)
    sin_a = math.sin(pose.angle)
    return (pose.x + x * cos_a, y, pose.z + x * sin_a)


def card_corners(width: float = CARD_W, height: float = CARD_H) -> tuple:
    """Card-local corners, centred on the card, clockwise from top-left."""
    half_w = width / 2.0
    half_h = height / 2.0
    return ((-half_w, -half_h), (half_w, -half_h), (half_w, half_h), (-half_w, half_h))


def texture_corners(width: float = CARD_W, height: float = CARD_H) -> tuple:
    """Corners in *texture* space: the image rectangle, origin at top-left.

    Projection uses centred card coordinates; sampling a bitmap uses its own
    pixel space. Keeping the two apart is what stops a warp from reading the
    top-left quarter of the texture and calling it a cover.
    """
    return ((0.0, 0.0), (width, 0.0), (width, height), (0.0, height))


def project_card(pose: Pose, *, width: float = CARD_W, height: float = CARD_H,
                 focal: float = FOCAL, cam_dist: float = CAM_DIST,
                 cx: float = SCREEN_W / 2.0, cy: float = SCREEN_H / 2.0) -> Quad:
    """Project a whole card: four screen corners plus centre depth and angle."""
    points = []
    depth = 0.0
    for x, y in card_corners(width, height):
        world = pose_point(pose, x, y)
        sx, sy, depth = project(*world, focal=focal, cam_dist=cam_dist, cx=cx, cy=cy)
        points.append((sx, sy))
    middle = project(pose.x, 0.0, pose.z, focal=focal, cam_dist=cam_dist, cx=cx, cy=cy)
    return Quad(tuple(points), middle[2], pose.angle, (middle[0], middle[1]))


def visible(angle: float, *, max_angle: float = MAX_VISIBLE_ANGLE) -> bool:
    """True while the card still shows its face to the viewer."""
    return abs(angle) <= max_angle


def visible_thickness(angle: float, *, thickness: float = CARD_THICKNESS) -> float:
    """How wide the moulded side reads, in world units, at this rotation.

    A card square to the viewer shows no side at all; the side face is seen
    edge-on only once the card turns, and its projected width is
    ``thickness * |sin angle|``. The native port gets this for free by
    extruding the card; the reference renderer fakes it as a spine strip.
    """
    return thickness * abs(math.sin(angle))


def edge_side(angle: float) -> str:
    """Which side of the projected card shows its thickness.

    Positive angle means the card is right of the selection and its right edge
    has swung away, so the side facing the arc centre — the card's left — is
    what the viewer sees.
    """
    return "left" if angle >= 0.0 else "right"


def shadow_plane_y(cy: float = SCREEN_H / 2.0, *, height: float = CARD_H,
                   offset: float = SHADOW_PLANE_OFFSET) -> float:
    """Screen y of the decal plane: just under the card base."""
    return cy + height / 2.0 + offset


def bbox(points) -> tuple[int, int, int, int]:
    """Integer bounding box ``(x0, y0, x1, y1)`` covering every point."""
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    return (math.floor(min(xs)), math.floor(min(ys)),
            math.ceil(max(xs)), math.ceil(max(ys)))


def homography(dst, src) -> tuple:
    """Coefficients mapping four ``dst`` points onto four ``src`` points.

    Solving for the eight unknowns of ``x' = (a x + b y + c) / (g x + h y + 1)``
    (and the same for y) gives the exact plane-to-plane projective transform,
    which is what Pillow's ``Image.Transform.PERSPECTIVE`` expects and what a
    GPU gets for free from a 3x3 matrix in clip space.
    """
    rows = []
    for (dx, dy), (sx, sy) in zip(dst, src):
        rows.append([dx, dy, 1.0, 0.0, 0.0, 0.0, -dx * sx, -dy * sx, sx])
        rows.append([0.0, 0.0, 0.0, dx, dy, 1.0, -dx * sy, -dy * sy, sy])
    for col in range(8):
        pivot = max(range(col, 8), key=lambda row: abs(rows[row][col]))
        if abs(rows[pivot][col]) < 1e-12:
            raise ValueError("degenerate quad")
        rows[col], rows[pivot] = rows[pivot], rows[col]
        inverse = 1.0 / rows[col][col]
        for k in range(col, 9):
            rows[col][k] *= inverse
        for row in range(8):
            if row == col:
                continue
            factor = rows[row][col]
            if factor:
                for k in range(col, 9):
                    rows[row][k] -= factor * rows[col][k]
    return tuple(rows[index][8] for index in range(8))


def warp_plan(quad: Quad, *, width: float = CARD_W,
              height: float = CARD_H) -> tuple:
    """Crop box and projective coefficients to draw one card into the frame.

    Returns ``((x0, y0, x1, y1), coeffs)``: render a card texture of
    ``(width, height)`` into an image of size ``(x1 - x0, y1 - y0)`` at
    ``(x0, y0)`` with ``coeffs``, and the quad lands where the arc put it.
    """
    x0, y0, x1, y1 = bbox(quad.points)
    if x1 <= x0 or y1 <= y0:
        return (x0, y0, x1, y1), (1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0)
    local = tuple((x - x0, y - y0) for x, y in quad.points)
    return (x0, y0, x1, y1), homography(local, texture_corners(width, height))
