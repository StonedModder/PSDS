"""Projection and arc geometry: the contract the native OpenGL port must match.

Every assertion here is about numbers, not pixels: screen positions, depths,
rotation bounds and the homography that maps a card onto its projected quad.
"""

import math

import pytest

from coverflow.geometry import (
    ANGLE_STEP,
    ARC_RADIUS,
    ART_H,
    ART_W,
    ART_X,
    ART_Y,
    CAM_DIST,
    CARD_BEVEL,
    CARD_H,
    CARD_THICKNESS,
    CARD_W,
    FOCAL,
    HEADER_H,
    KINDS,
    LABEL_H,
    LABEL_W,
    LABEL_X,
    LABEL_Y,
    MAX_VISIBLE_ANGLE,
    PUBLISHER_H,
    PX_PER_MM,
    SCREEN_H,
    SCREEN_W,
    arc_pose,
    card_corners,
    edge_side,
    homography,
    mm,
    pose_point,
    project,
    project_card,
    shadow_plane_y,
    texture_corners,
    visible,
    visible_thickness,
    warp_plan,
)


CX, CY = SCREEN_W / 2, SCREEN_H / 2


def test_screen_and_camera_constants_are_the_documented_ones():
    assert (SCREEN_W, SCREEN_H) == (512, 288)
    assert FOCAL == CAM_DIST == 900.0
    assert ARC_RADIUS == 270.0
    assert ANGLE_STEP == pytest.approx(math.radians(18.0))
    assert MAX_VISIBLE_ANGLE == pytest.approx(math.radians(80.0))


def test_card_is_sized_from_the_spec_not_invented():
    # SPEC 4: 288 px over a 60 mm framed height, so the 3DS card is 168 px.
    assert PX_PER_MM == 4.8
    assert mm(1.0) == 4.8
    assert (CARD_W, CARD_H) == (168.0, 168.0)
    assert CARD_THICKNESS == pytest.approx(15.4, abs=0.05)
    assert CARD_BEVEL == pytest.approx(2.2, abs=0.05)


def test_card_kinds_match_the_spec_table():
    assert KINDS["3ds"].width == pytest.approx(168.5, abs=0.1)
    assert KINDS["3ds"].height == pytest.approx(168.0, abs=0.1)
    assert KINDS["ds"].width == pytest.approx(158.4, abs=0.1)
    assert KINDS["gba"].width == pytest.approx(273.6, abs=0.1)
    assert KINDS["gba"].height == pytest.approx(165.6, abs=0.1)
    assert KINDS["gba"].thickness == pytest.approx(31.7, abs=0.1)


def test_label_plate_and_bands_match_the_spec():
    assert (LABEL_X, LABEL_Y) == pytest.approx((mm(2.8), mm(2.0)))
    assert LABEL_W == pytest.approx(mm(27.0))
    assert LABEL_H == pytest.approx(mm(29.2))
    assert ART_X == pytest.approx(LABEL_X)
    assert ART_Y == pytest.approx(LABEL_Y + HEADER_H)
    assert ART_W == pytest.approx(LABEL_W)
    assert ART_H == pytest.approx(mm(20.8))
    assert ART_Y + ART_H + PUBLISHER_H == pytest.approx(LABEL_Y + LABEL_H)
    assert LABEL_X + LABEL_W < CARD_W and LABEL_Y + LABEL_H < CARD_H


def test_arc_neighbour_offset_gives_the_spec_overlap():
    pose = arc_pose(1.0)
    assert pose.x == pytest.approx(83.4, abs=0.1)   # 270 sin 18
    assert pose.z == pytest.approx(13.3, abs=0.1)   # 270 (1 - cos 18)
    assert 1.0 - pose.x / CARD_W == pytest.approx(0.504, abs=0.01)


def test_visible_thickness_scales_with_rotation():
    assert visible_thickness(0.0) == 0.0
    assert visible_thickness(ANGLE_STEP) == pytest.approx(
        CARD_THICKNESS * math.sin(ANGLE_STEP))
    assert visible_thickness(math.radians(90.0)) == pytest.approx(CARD_THICKNESS)
    widths = [visible_thickness(angle) for angle in (0.0, ANGLE_STEP, MAX_VISIBLE_ANGLE)]
    assert widths == sorted(widths)
    assert visible_thickness(-0.3) == pytest.approx(visible_thickness(0.3))


def test_edge_side_faces_the_arc_centre():
    assert edge_side(ANGLE_STEP) == "left"
    assert edge_side(-ANGLE_STEP) == "right"


def test_shadow_plane_sits_under_the_card_base_and_inside_the_frame():
    assert shadow_plane_y() == pytest.approx(CY + CARD_H / 2 + 10.0)
    assert 0 < shadow_plane_y() < SCREEN_H


def test_origin_projects_to_screen_centre_at_camera_distance():
    sx, sy, depth = project(0.0, 0.0, 0.0)
    assert (sx, sy) == (CX, CY)
    assert depth == CAM_DIST


def test_perspective_divides_by_depth():
    # Same x, twice the depth: exactly half the offset from centre.
    near = project(100.0, 50.0, 0.0)
    far = project(100.0, 50.0, CAM_DIST)
    assert near[0] - CX == pytest.approx(100.0)
    assert near[1] - CY == pytest.approx(50.0)
    assert far[0] - CX == pytest.approx(50.0)
    assert far[1] - CY == pytest.approx(25.0)
    assert far[2] == 2 * near[2]


def test_arc_pose_is_a_circle_tangent_at_the_origin():
    centre = arc_pose(0.0)
    assert (centre.x, centre.z, centre.angle) == (0.0, 0.0, 0.0)
    step = arc_pose(1.0)
    assert step.x == pytest.approx(ARC_RADIUS * math.sin(ANGLE_STEP))
    assert step.z == pytest.approx(ARC_RADIUS * (1.0 - math.cos(ANGLE_STEP)))
    assert step.angle == pytest.approx(ANGLE_STEP)
    # Card planes sit on a circle of radius ARC_RADIUS centred at (0, R).
    for offset in (-3.0, -1.0, 0.5, 2.0, 4.0):
        pose = arc_pose(offset)
        assert math.hypot(pose.x, pose.z - ARC_RADIUS) == pytest.approx(ARC_RADIUS)


def test_arc_pose_is_symmetric_about_the_selection():
    for offset in (0.25, 1.0, 2.0, 4.0):
        right, left = arc_pose(offset), arc_pose(-offset)
        assert right.x == pytest.approx(-left.x)
        assert right.z == pytest.approx(left.z)
        assert right.angle == pytest.approx(-left.angle)


def test_pose_point_rotates_the_card_plane_by_the_arc_angle():
    # Local +x at angle a maps to (x*cos a, ., x*sin a): the far edge recedes.
    pose = arc_pose(2.0)
    x, y, z = pose_point(pose, CARD_W / 2, 0.0)
    assert x == pytest.approx(pose.x + CARD_W / 2 * math.cos(pose.angle))
    assert y == pytest.approx(0.0)
    assert z == pytest.approx(pose.z + CARD_W / 2 * math.sin(pose.angle))


def test_card_corners_are_clockwise_from_top_left():
    corners = card_corners()
    assert corners == (
        (-CARD_W / 2, -CARD_H / 2),
        (CARD_W / 2, -CARD_H / 2),
        (CARD_W / 2, CARD_H / 2),
        (-CARD_W / 2, CARD_H / 2),
    )


def test_centre_card_is_an_unrotated_rectangle_facing_the_viewer():
    quad = project_card(arc_pose(0.0))
    assert quad.angle == 0.0
    assert quad.depth == CAM_DIST
    assert quad.points[0] == pytest.approx((CX - CARD_W / 2, CY - CARD_H / 2))
    assert quad.points[2] == pytest.approx((CX + CARD_W / 2, CY + CARD_H / 2))
    # Parallel edges: no rotation, no trapezoid.
    assert quad.points[1][1] == pytest.approx(quad.points[0][1])
    assert quad.points[2][1] == pytest.approx(quad.points[3][1])


def test_neighbour_quads_recede_and_rotate_toward_the_edge():
    centre = project_card(arc_pose(0.0))
    for offset in (1.0, 2.0, 3.0):
        quad = project_card(arc_pose(offset))
        assert quad.depth > centre.depth
        assert abs(quad.angle) == pytest.approx(offset * ANGLE_STEP)
        # Rotated away: the projected width shrinks monotonically.
        assert quad.width_span < centre.width_span
    widths = [project_card(arc_pose(o)).width_span for o in (0.0, 1.0, 2.0, 3.0)]
    assert widths == sorted(widths, reverse=True)


def test_projection_ordering_is_monotonic_in_offset():
    rights = [project_card(arc_pose(o)).centroid[0] for o in (0.0, 1.0, 2.0, 3.0)]
    assert rights == sorted(rights)
    assert len(set(rights)) == len(rights)
    lefts = [project_card(arc_pose(-o)).centroid[0] for o in (0.0, 1.0, 2.0, 3.0)]
    assert lefts == sorted(lefts, reverse=True)


def test_depth_increases_monotonically_with_distance_from_selection():
    depths = [project_card(arc_pose(o)).depth for o in (0.0, 0.5, 1.0, 2.0, 3.0, 4.0)]
    assert depths == sorted(depths)
    assert depths[0] == CAM_DIST


def test_painter_order_follows_depth_not_index():
    quads = {o: project_card(arc_pose(o)) for o in (-2.0, 0.0, 2.0)}
    # The two outer cards are further away than the selected card.
    assert quads[-2.0].depth > quads[0.0].depth
    assert quads[2.0].depth == pytest.approx(quads[-2.0].depth)


def test_rotation_bounds_cull_cards_that_face_away():
    assert visible(0.0)
    assert visible(ANGLE_STEP * 4)
    assert visible(-MAX_VISIBLE_ANGLE)
    assert not visible(MAX_VISIBLE_ANGLE + 1e-6)
    assert not visible(math.radians(90.0))
    assert not visible(math.radians(135.0))
    # No rendered card is ever edge-on or showing its back.
    for offset in range(-6, 7):
        quad = project_card(arc_pose(float(offset)))
        if visible(quad.angle):
            assert abs(quad.angle) <= MAX_VISIBLE_ANGLE
            assert quad.width_span > 0.0


def test_quads_stay_inside_the_screen_for_the_visible_span():
    for offset in (-4.0, -3.0, -2.0, -1.0, 0.0, 1.0, 2.0, 3.0, 4.0):
        quad = project_card(arc_pose(offset))
        for x, _ in quad.points:
            assert -8.0 <= x <= SCREEN_W + 8.0


def test_quad_reports_a_stable_corner_order():
    quad = project_card(arc_pose(2.0))
    tl, tr, br, bl = quad.points
    assert tl[1] < bl[1]
    assert tr[1] < br[1]
    assert tl[0] < tr[0]
    assert bl[0] < br[0]


def test_homography_maps_the_projected_quad_back_onto_the_card():
    for offset in (-3.0, -1.0, 0.0, 0.5, 2.0, 3.5):
        quad = project_card(arc_pose(offset))
        coeffs = homography(quad.points, card_corners())
        assert len(coeffs) == 8
        for (dx, dy), (sx, sy) in zip(quad.points, card_corners()):
            denominator = coeffs[6] * dx + coeffs[7] * dy + 1.0
            out_x = (coeffs[0] * dx + coeffs[1] * dy + coeffs[2]) / denominator
            out_y = (coeffs[3] * dx + coeffs[4] * dy + coeffs[5]) / denominator
            assert out_x == pytest.approx(sx, abs=1e-6)
            assert out_y == pytest.approx(sy, abs=1e-6)


def test_homography_is_exact_for_an_axis_aligned_rectangle():
    src = ((0.0, 0.0), (10.0, 0.0), (10.0, 20.0), (0.0, 20.0))
    dst = ((5.0, 5.0), (15.0, 5.0), (15.0, 25.0), (5.0, 25.0))
    coeffs = homography(dst, src)
    assert coeffs[6] == pytest.approx(0.0)
    assert coeffs[7] == pytest.approx(0.0)
    assert (coeffs[0], coeffs[1], coeffs[2]) == pytest.approx((1.0, 0.0, -5.0))
    assert (coeffs[3], coeffs[4], coeffs[5]) == pytest.approx((0.0, 1.0, -5.0))


def test_texture_corners_are_the_image_rectangle_from_the_top_left():
    assert texture_corners() == ((0.0, 0.0), (CARD_W, 0.0), (CARD_W, CARD_H), (0.0, CARD_H))


def test_warp_plan_covers_the_quad_and_offsets_the_source_correctly():
    quad = project_card(arc_pose(2.0))
    box, coeffs = warp_plan(quad)
    x0, y0, x1, y1 = box
    assert x1 > x0 and y1 > y0
    for x, y in quad.points:
        assert x0 - 1 <= x <= x1 + 1
        assert y0 - 1 <= y <= y1 + 1
    # Applying the plan inside the cropped box reproduces the texture corners.
    for (dx, dy), (sx, sy) in zip(quad.points, texture_corners()):
        local_x, local_y = dx - x0, dy - y0
        denominator = coeffs[6] * local_x + coeffs[7] * local_y + 1.0
        out_x = (coeffs[0] * local_x + coeffs[1] * local_y + coeffs[2]) / denominator
        out_y = (coeffs[3] * local_x + coeffs[4] * local_y + coeffs[5]) / denominator
        assert (out_x, out_y) == pytest.approx((sx, sy), abs=1e-6)


def test_warp_plan_maps_the_quad_centre_onto_the_texture_centre():
    # Regression: sampling texture space centred on the origin drew only the
    # top-left quarter of every cover.
    for offset in (0.0, 1.0, 2.5):
        quad = project_card(arc_pose(offset))
        (x0, y0, _, _), coeffs = warp_plan(quad)
        cx, cy = quad.centroid
        local_x, local_y = cx - x0, cy - y0
        denominator = coeffs[6] * local_x + coeffs[7] * local_y + 1.0
        out = ((coeffs[0] * local_x + coeffs[1] * local_y + coeffs[2]) / denominator,
               (coeffs[3] * local_x + coeffs[4] * local_y + coeffs[5]) / denominator)
        assert out == pytest.approx((CARD_W / 2, CARD_H / 2), abs=1e-6)


def test_projection_is_pure_and_repeatable():
    assert project_card(arc_pose(1.25)) == project_card(arc_pose(1.25))
    assert project(3.0, 4.0, 5.0) == project(3.0, 4.0, 5.0)
