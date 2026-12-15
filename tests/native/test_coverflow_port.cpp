/*
 * PSDS shell - host tests for the native coverflow port.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compile-time contract with the Python reference:
 *
 *     tests/native/test_coverflow_port.cpp
 *     + ps5-baseline/src/native/coverflow.cpp
 *     + ps5-baseline/src/native/shell.cpp
 *
 * Every assertion below mirrors one from tests/coverflow/test_coverflow_*.py:
 * projection, z-ordering, snapping convergence and wrap-around. The geometry
 * constants are checked first so the port cannot silently drift from
 * CARD_W = CARD_H = 168, R = 270, 18 degree step, FOCAL = CAM_DIST = 900 and
 * 4.8 px/mm. Build and run with
 * `make -C tests/native -f Makefile.coverflow`.
 */

#include "coverflow.hpp"
#include "png.h"
#include "shell.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
using namespace ps5::coverflow;

int failures = 0;
int checks = 0;
int tests = 0;
const char *current = "";

void begin(const char *name)
{
    current = name;
    ++tests;
}

void fail(const char *file, int line, const char *expr)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s\n", current, file, line, expr);
}

void fail_value(const char *file, int line, const char *expr, double got, double want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got %.12g want %.12g\n", current, file, line, expr, got,
                want);
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(expr))                                                                               \
            fail(__FILE__, __LINE__, #expr);                                                       \
    } while (false)

#define CHECK_CLOSE(got, want, tolerance)                                                          \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        const double check_got = (got);                                                           \
        const double check_want = (want);                                                          \
        const double check_tolerance = (tolerance);                                                \
        if (!(std::abs(check_got - check_want) <= check_tolerance))                                \
            fail_value(__FILE__, __LINE__, #got " ~= " #want, check_got, check_want);              \
    } while (false)

bool near(double got, double want, double tolerance = 1e-9)
{
    return std::abs(got - want) <= tolerance;
}

// --- constants (test_coverflow_geometry.py: documented values) -----------

void test_constants()
{
    begin("constants-are-the-documented-ones");
    static_assert(kScreenW == 512.0 && kScreenH == 288.0);
    static_assert(kFocal == 900.0 && kCamDist == 900.0);
    static_assert(kArcRadius == 270.0);
    static_assert(kPxPerMm == 4.8);
    static_assert(kCardW == 168.0 && kCardH == 168.0);
    CHECK_CLOSE(kAngleStep, 3.14159265358979323846 / 10.0, 1e-12);
    CHECK_CLOSE(kMaxVisibleAngle, 80.0 * kPi / 180.0, 1e-12);
    CHECK_CLOSE(kTau, 0.08, 0.0);
    CHECK_CLOSE(kSnapEpsilon, 1e-3, 0.0);
    CHECK_CLOSE(kDragSlotsPerPx * 512.0, 4.0, 1e-12);

    begin("card-is-sized-from-the-spec");
    CHECK(near(mm(1.0), 4.8));
    CHECK_CLOSE(kCardThickness, 15.4, 0.05);
    CHECK_CLOSE(kCardBevel, 2.2, 0.05);
    CHECK_CLOSE(mm(kCardWidthMm), 168.5, 0.1);
    CHECK_CLOSE(mm(kCardHeightMm), 168.0, 0.1);
    CHECK_CLOSE(mm(33.0), 158.4, 0.1);
    CHECK_CLOSE(mm(57.0), 273.6, 0.1);
    CHECK_CLOSE(mm(34.5), 165.6, 0.1);
    CHECK_CLOSE(mm(6.6), 31.7, 0.1);

    begin("label-plate-and-bands-match-the-spec");
    CHECK_CLOSE(kLabelX, mm(2.8), 1e-12);
    CHECK_CLOSE(kLabelY, mm(2.0), 1e-12);
    CHECK_CLOSE(kLabelW, mm(27.0), 1e-12);
    CHECK_CLOSE(kLabelH, mm(29.2), 1e-12);
    CHECK_CLOSE(kArtX, kLabelX, 1e-12);
    CHECK_CLOSE(kArtY, kLabelY + kHeaderH, 1e-12);
    CHECK_CLOSE(kArtW, kLabelW, 1e-12);
    CHECK_CLOSE(kArtH, mm(20.8), 1e-12);
    CHECK_CLOSE(kArtY + kArtH + kPublisherH, kLabelY + kLabelH, 1e-12);
    CHECK(kLabelX + kLabelW < kCardW && kLabelY + kLabelH < kCardH);
}

// --- projection and arc geometry ----------------------------------------

void test_arc_and_projection()
{
    begin("arc-neighbour-offset-gives-the-spec-overlap");
    const Pose pose = arc_pose(1.0);
    CHECK_CLOSE(pose.x, 83.4, 0.1);  // 270 sin 18
    CHECK_CLOSE(pose.z, 13.3, 0.1);  // 270 (1 - cos 18)
    CHECK_CLOSE(1.0 - pose.x / kCardW, 0.504, 0.01);

    begin("visible-thickness-scales-with-rotation");
    CHECK(near(visible_thickness(0.0), 0.0));
    CHECK_CLOSE(visible_thickness(kAngleStep), kCardThickness * std::sin(kAngleStep), 1e-12);
    CHECK_CLOSE(visible_thickness(kPi / 2.0), kCardThickness, 1e-12);
    CHECK(visible_thickness(0.0) <= visible_thickness(kAngleStep));
    CHECK(visible_thickness(kAngleStep) <= visible_thickness(kMaxVisibleAngle));
    CHECK_CLOSE(visible_thickness(-0.3), visible_thickness(0.3), 1e-12);

    begin("edge-side-faces-the-arc-centre");
    CHECK(edge_side(kAngleStep) == Side::left);
    CHECK(edge_side(-kAngleStep) == Side::right);

    begin("shadow-plane-sits-under-the-card-base");
    CHECK_CLOSE(shadow_plane_y(), kScreenH / 2.0 + kCardH / 2.0 + 10.0, 1e-12);
    CHECK(shadow_plane_y() > 0.0 && shadow_plane_y() < kScreenH);

    begin("origin-projects-to-screen-centre-at-camera-distance");
    const Point3 origin = project(0.0, 0.0, 0.0);
    CHECK(near(origin.x, kScreenW / 2.0) && near(origin.y, kScreenH / 2.0));
    CHECK(near(origin.depth, kCamDist));

    begin("perspective-divides-by-depth");
    const Point3 near_point = project(100.0, 50.0, 0.0);
    const Point3 far_point = project(100.0, 50.0, kCamDist);
    CHECK_CLOSE(near_point.x - kScreenW / 2.0, 100.0, 1e-12);
    CHECK_CLOSE(near_point.y - kScreenH / 2.0, 50.0, 1e-12);
    CHECK_CLOSE(far_point.x - kScreenW / 2.0, 50.0, 1e-12);
    CHECK_CLOSE(far_point.y - kScreenH / 2.0, 25.0, 1e-12);
    CHECK_CLOSE(far_point.depth, 2.0 * near_point.depth, 1e-12);

    begin("arc-pose-is-a-circle-tangent-at-the-origin");
    const Pose centre = arc_pose(0.0);
    CHECK(near(centre.x, 0.0) && near(centre.z, 0.0) && near(centre.angle, 0.0));
    const Pose step_pose = arc_pose(1.0);
    CHECK_CLOSE(step_pose.x, kArcRadius * std::sin(kAngleStep), 1e-12);
    CHECK_CLOSE(step_pose.z, kArcRadius * (1.0 - std::cos(kAngleStep)), 1e-12);
    CHECK_CLOSE(step_pose.angle, kAngleStep, 1e-12);
    for (double offset : {-3.0, -1.0, 0.5, 2.0, 4.0})
    {
        const Pose sample = arc_pose(offset);
        CHECK_CLOSE(std::hypot(sample.x, sample.z - kArcRadius), kArcRadius, 1e-9);
    }

    begin("arc-pose-is-symmetric-about-the-selection");
    for (double offset : {0.25, 1.0, 2.0, 4.0})
    {
        const Pose right = arc_pose(offset);
        const Pose left = arc_pose(-offset);
        CHECK_CLOSE(right.x, -left.x, 1e-12);
        CHECK_CLOSE(right.z, left.z, 1e-12);
        CHECK_CLOSE(right.angle, -left.angle, 1e-12);
    }

    begin("pose-point-rotates-the-card-plane");
    const Pose turn = arc_pose(2.0);
    const Point3 world = pose_point(turn, kCardW / 2.0, 0.0);
    CHECK_CLOSE(world.x, turn.x + kCardW / 2.0 * std::cos(turn.angle), 1e-12);
    CHECK_CLOSE(world.y, 0.0, 1e-12);
    CHECK_CLOSE(world.depth, turn.z + kCardW / 2.0 * std::sin(turn.angle), 1e-12);

    begin("card-corners-are-clockwise-from-top-left");
    const auto corners = card_corners();
    CHECK(near(corners[0].x, -kCardW / 2) && near(corners[0].y, -kCardH / 2));
    CHECK(near(corners[1].x, kCardW / 2) && near(corners[1].y, -kCardH / 2));
    CHECK(near(corners[2].x, kCardW / 2) && near(corners[2].y, kCardH / 2));
    CHECK(near(corners[3].x, -kCardW / 2) && near(corners[3].y, kCardH / 2));
}

void test_quads()
{
    begin("centre-card-is-an-unrotated-rectangle");
    const Quad quad = project_card(arc_pose(0.0));
    CHECK(near(quad.angle, 0.0) && near(quad.depth, kCamDist));
    CHECK_CLOSE(quad.points[0].x, kScreenW / 2.0 - kCardW / 2.0, 1e-9);
    CHECK_CLOSE(quad.points[0].y, kScreenH / 2.0 - kCardH / 2.0, 1e-9);
    CHECK_CLOSE(quad.points[2].x, kScreenW / 2.0 + kCardW / 2.0, 1e-9);
    CHECK_CLOSE(quad.points[2].y, kScreenH / 2.0 + kCardH / 2.0, 1e-9);
    CHECK_CLOSE(quad.points[1].y, quad.points[0].y, 1e-9);
    CHECK_CLOSE(quad.points[2].y, quad.points[3].y, 1e-9);

    begin("neighbour-quads-recede-and-rotate");
    const Quad centre = project_card(arc_pose(0.0));
    for (double offset : {1.0, 2.0, 3.0})
    {
        const Quad turned = project_card(arc_pose(offset));
        CHECK(turned.depth > centre.depth);
        CHECK_CLOSE(std::abs(turned.angle), offset * kAngleStep, 1e-12);
        CHECK(width_span(turned) < width_span(centre));
    }
    double widths[4];
    for (int index = 0; index < 4; ++index)
        widths[index] = width_span(project_card(arc_pose(static_cast<double>(index))));
    CHECK(widths[0] > widths[1] && widths[1] > widths[2] && widths[2] > widths[3]);

    begin("projection-ordering-is-monotonic-in-offset");
    double rights[4];
    double lefts[4];
    for (int index = 0; index < 4; ++index)
    {
        rights[index] = project_card(arc_pose(static_cast<double>(index))).centre.x;
        lefts[index] = project_card(arc_pose(-static_cast<double>(index))).centre.x;
    }
    for (int index = 1; index < 4; ++index)
    {
        CHECK(rights[index] > rights[index - 1]);
        CHECK(lefts[index] < lefts[index - 1]);
    }

    begin("depth-increases-monotonically-with-distance");
    double previous = 0.0;
    for (double offset : {0.0, 0.5, 1.0, 2.0, 3.0, 4.0})
    {
        const double depth = project_card(arc_pose(offset)).depth;
        CHECK(depth >= previous);
        previous = depth;
    }
    CHECK(near(project_card(arc_pose(0.0)).depth, kCamDist));

    begin("painter-order-follows-depth-not-index");
    const Quad left = project_card(arc_pose(-2.0));
    const Quad middle = project_card(arc_pose(0.0));
    const Quad right = project_card(arc_pose(2.0));
    CHECK(left.depth > middle.depth);
    CHECK_CLOSE(right.depth, left.depth, 1e-9);

    begin("rotation-bounds-cull-cards-that-face-away");
    CHECK(visible(0.0));
    CHECK(visible(kAngleStep * 4.0));
    CHECK(visible(-kMaxVisibleAngle));
    CHECK(!visible(kMaxVisibleAngle + 1e-6));
    CHECK(!visible(kPi / 2.0));
    CHECK(!visible(3.0 * kPi / 4.0));
    for (int offset = -6; offset <= 6; ++offset)
    {
        const Quad sample = project_card(arc_pose(static_cast<double>(offset)));
        if (visible(sample.angle))
        {
            CHECK(std::abs(sample.angle) <= kMaxVisibleAngle);
            CHECK(width_span(sample) > 0.0);
        }
    }

    begin("quads-stay-inside-the-screen");
    for (int offset = -4; offset <= 4; ++offset)
    {
        const Quad sample = project_card(arc_pose(static_cast<double>(offset)));
        for (const Point2 &point : sample.points)
            CHECK(point.x >= -8.0 && point.x <= kScreenW + 8.0);
    }

    begin("quad-reports-a-stable-corner-order");
    const Quad turned = project_card(arc_pose(2.0));
    CHECK(turned.points[0].y < turned.points[3].y);
    CHECK(turned.points[1].y < turned.points[2].y);
    CHECK(turned.points[0].x < turned.points[1].x);
    CHECK(turned.points[3].x < turned.points[2].x);
}

void test_homography()
{
    begin("homography-maps-the-projected-quad-back-onto-the-card");
    for (double offset : {-3.0, -1.0, 0.0, 0.5, 2.0, 3.5})
    {
        const Quad quad = project_card(arc_pose(offset));
        std::array<double, 8> coeffs{};
        CHECK(homography(quad.points, card_corners(), coeffs));
        const auto source = card_corners();
        for (std::size_t index = 0; index < 4; ++index)
        {
            const double dx = quad.points[index].x;
            const double dy = quad.points[index].y;
            const double denominator = coeffs[6] * dx + coeffs[7] * dy + 1.0;
            const double out_x = (coeffs[0] * dx + coeffs[1] * dy + coeffs[2]) / denominator;
            const double out_y = (coeffs[3] * dx + coeffs[4] * dy + coeffs[5]) / denominator;
            CHECK_CLOSE(out_x, source[index].x, 1e-6);
            CHECK_CLOSE(out_y, source[index].y, 1e-6);
        }
    }

    begin("homography-is-exact-for-an-axis-aligned-rectangle");
    const std::array<Point2, 4> src = {Point2{0.0, 0.0}, Point2{10.0, 0.0},
                                      Point2{10.0, 20.0}, Point2{0.0, 20.0}};
    const std::array<Point2, 4> dst = {Point2{5.0, 5.0}, Point2{15.0, 5.0},
                                      Point2{15.0, 25.0}, Point2{5.0, 25.0}};
    std::array<double, 8> coeffs{};
    CHECK(homography(dst, src, coeffs));
    CHECK_CLOSE(coeffs[6], 0.0, 1e-12);
    CHECK_CLOSE(coeffs[7], 0.0, 1e-12);
    CHECK_CLOSE(coeffs[0], 1.0, 1e-12);
    CHECK_CLOSE(coeffs[1], 0.0, 1e-12);
    CHECK_CLOSE(coeffs[2], -5.0, 1e-12);
    CHECK_CLOSE(coeffs[3], 0.0, 1e-12);
    CHECK_CLOSE(coeffs[4], 1.0, 1e-12);
    CHECK_CLOSE(coeffs[5], -5.0, 1e-12);

    begin("degenerate-quads-are-rejected");
    const std::array<Point2, 4> flat = {Point2{0.0, 0.0}, Point2{1.0, 0.0},
                                       Point2{2.0, 0.0}, Point2{3.0, 0.0}};
    std::array<double, 8> unused{};
    CHECK(!homography(flat, texture_corners(), unused));

    begin("texture-corners-are-the-image-rectangle");
    const auto texture = texture_corners();
    CHECK(near(texture[0].x, 0.0) && near(texture[0].y, 0.0));
    CHECK(near(texture[1].x, kCardW) && near(texture[1].y, 0.0));
    CHECK(near(texture[2].x, kCardW) && near(texture[2].y, kCardH));
    CHECK(near(texture[3].x, 0.0) && near(texture[3].y, kCardH));

    begin("warp-plan-covers-the-quad");
    const Quad quad = project_card(arc_pose(2.0));
    const WarpPlan plan = warp_plan(quad);
    CHECK(plan.box.x1 > plan.box.x0 && plan.box.y1 > plan.box.y0);
    for (const Point2 &point : quad.points)
    {
        CHECK(point.x >= plan.box.x0 - 1 && point.x <= plan.box.x1 + 1);
        CHECK(point.y >= plan.box.y0 - 1 && point.y <= plan.box.y1 + 1);
    }
    const auto texture2 = texture_corners();
    for (std::size_t index = 0; index < 4; ++index)
    {
        const double local_x = quad.points[index].x - plan.box.x0;
        const double local_y = quad.points[index].y - plan.box.y0;
        const double denominator =
            plan.coeffs[6] * local_x + plan.coeffs[7] * local_y + 1.0;
        CHECK_CLOSE((plan.coeffs[0] * local_x + plan.coeffs[1] * local_y + plan.coeffs[2]) /
                        denominator,
                    texture2[index].x, 1e-6);
        CHECK_CLOSE((plan.coeffs[3] * local_x + plan.coeffs[4] * local_y + plan.coeffs[5]) /
                        denominator,
                    texture2[index].y, 1e-6);
    }

    begin("warp-plan-maps-the-quad-centre-onto-the-texture-centre");
    for (double offset : {0.0, 1.0, 2.5})
    {
        const Quad sample = project_card(arc_pose(offset));
        const WarpPlan plan2 = warp_plan(sample);
        const double local_x = sample.centre.x - plan2.box.x0;
        const double local_y = sample.centre.y - plan2.box.y0;
        const double denominator =
            plan2.coeffs[6] * local_x + plan2.coeffs[7] * local_y + 1.0;
        CHECK_CLOSE((plan2.coeffs[0] * local_x + plan2.coeffs[1] * local_y + plan2.coeffs[2]) /
                        denominator,
                    kCardW / 2.0, 1e-6);
        CHECK_CLOSE((plan2.coeffs[3] * local_x + plan2.coeffs[4] * local_y + plan2.coeffs[5]) /
                        denominator,
                    kCardH / 2.0, 1e-6);
    }

    begin("projection-is-pure-and-repeatable");
    CHECK(project(3.0, 4.0, 5.0).x == project(3.0, 4.0, 5.0).x);
    const Quad a = project_card(arc_pose(1.25));
    const Quad b = project_card(arc_pose(1.25));
    CHECK(a.depth == b.depth && a.angle == b.angle && a.centre.x == b.centre.x);
}

// --- layout (test_coverflow_layout.py) ----------------------------------

std::vector<PlacedCard> run_layout(int count, double pos, bool wrap = true)
{
    std::vector<PlacedCard> cards(static_cast<std::size_t>(count));
    const int written = layout(count, pos, std::span<PlacedCard>{cards}, wrap);
    cards.resize(static_cast<std::size_t>(written));
    return cards;
}

void test_layout()
{
    begin("empty-list-places-nothing");
    CHECK(run_layout(0, 0.0).empty());
    CHECK(run_layout(0, 3.5).empty());

    begin("single-item-is-selected-centred-and-unrotated");
    const auto single = run_layout(1, 0.0);
    CHECK(single.size() == 1);
    CHECK(single[0].index == 0 && near(single[0].slot, 0.0));
    CHECK(near(single[0].angle, 0.0) && near(single[0].depth, kCamDist));
    CHECK(near(single[0].alpha, 1.0) && single[0].visible);
    CHECK_CLOSE(single[0].quad.centre.x, kScreenW / 2.0, 1e-9);
    CHECK_CLOSE(single[0].quad.centre.y, 144.0, 1e-9);

    begin("one-item-ignores-navigation-offsets");
    for (double pos : {0.0, -1.0, 2.5})
    {
        const auto cards = run_layout(1, pos);
        CHECK(cards.size() == 1);
        CHECK(near(cards[0].slot, 0.0));
        CHECK_CLOSE(cards[0].quad.centre.x, kScreenW / 2.0, 1e-9);
    }

    begin("layout-returns-one-entry-per-item");
    for (int count : {1, 2, 5, 9, 15})
        CHECK(run_layout(count, 0.0, false).size() == static_cast<std::size_t>(count));

    begin("slots-are-index-minus-position-without-wrap");
    for (const PlacedCard &card : run_layout(9, 3.25, false))
        CHECK_CLOSE(card.slot, card.index - 3.25, 1e-12);

    begin("selected-card-faces-the-viewer");
    for (double pos : {0.0, 4.0, 7.0})
    {
        int centred = 0;
        for (const PlacedCard &card : run_layout(9, pos))
        {
            if (near(card.slot, 0.0))
            {
                ++centred;
                CHECK(near(card.angle, 0.0) && near(card.depth, kCamDist));
                CHECK(near(card.alpha, 1.0));
            }
        }
        CHECK(centred == 1);
    }

    begin("rotation-bounds-are-never-exceeded");
    for (const PlacedCard &card : run_layout(15, 7.0))
    {
        if (card.visible)
        {
            CHECK(std::abs(card.angle) <= kMaxVisibleAngle + 1e-12);
            CHECK(std::abs(card.slot) <= 4.0);
            CHECK(width_span(card.quad) > 0.0);
        }
        else
        {
            CHECK(std::abs(card.angle) > kMaxVisibleAngle);
            CHECK(std::abs(card.slot) > 4.0);
        }
    }

    begin("rotation-grows-with-distance-from-the-selection");
    double previous_angle = -1.0;
    for (int slot = 0; slot <= 4; ++slot)
    {
        for (const PlacedCard &card : run_layout(9, 4.0, false))
        {
            if (near(card.slot, static_cast<double>(slot)))
            {
                CHECK(std::abs(card.angle) >= previous_angle);
                previous_angle = std::abs(card.angle);
            }
        }
    }
    for (const PlacedCard &card : run_layout(9, 4.0, false))
    {
        if (near(card.slot, 1.0))
            CHECK_CLOSE(card.angle, kAngleStep, 1e-12);
    }

    begin("z-sorting-is-far-to-near-and-the-selection-is-painted-last");
    const auto sorted = run_layout(9, 4.0);
    CHECK(sorted.size() == 9);
    for (std::size_t index = 1; index < sorted.size(); ++index)
        CHECK(sorted[index - 1].depth >= sorted[index].depth);
    CHECK(near(sorted.back().slot, 0.0));
    CHECK_CLOSE(sorted.front().depth, sorted[1].depth, 1e-9);
    CHECK(sorted.front().depth > sorted[sorted.size() / 2].depth);
    CHECK(sorted[sorted.size() / 2].depth > sorted.back().depth);

    begin("z-sorting-is-stable-for-symmetric-pairs");
    for (int magnitude = 1; magnitude <= 4; ++magnitude)
    {
        std::vector<const PlacedCard *> pair;
        const auto cards = run_layout(9, 4.0);
        for (const PlacedCard &card : cards)
        {
            if (near(std::abs(card.slot), static_cast<double>(magnitude)))
                pair.push_back(&card);
        }
        CHECK(pair.size() == 2);
        CHECK_CLOSE(pair[0]->depth, pair[1]->depth, 1e-9);
        CHECK(pair[0]->slot < pair[1]->slot);
        CHECK(pair[0]->index < pair[1]->index);
    }

    begin("fractional-position-orders-a-straddling-pair");
    {
        std::vector<const PlacedCard *> pair;
        const auto cards = run_layout(5, 1.5);
        for (const PlacedCard &card : cards)
        {
            if (near(card.slot, -0.5) || near(card.slot, 0.5))
                pair.push_back(&card);
        }
        CHECK(pair.size() == 2);
        CHECK_CLOSE(pair[0]->depth, pair[1]->depth, 1e-9);
        CHECK(pair[0]->index < pair[1]->index);
    }

    begin("alpha-dims-toward-the-edges-but-never-vanishes");
    double previous_alpha = 2.0;
    for (int slot = 0; slot <= 4; ++slot)
    {
        for (const PlacedCard &card : run_layout(9, 4.0, false))
        {
            if (near(card.slot, static_cast<double>(slot)))
            {
                CHECK(card.alpha <= previous_alpha);
                previous_alpha = card.alpha;
            }
        }
    }
    for (const PlacedCard &card : run_layout(9, 4.0, false))
    {
        if (near(card.slot, 0.0))
            CHECK(near(card.alpha, 1.0));
        if (near(card.slot, 4.0))
            CHECK(card.alpha >= 0.2 && card.alpha < 1.0);
    }

    begin("fractional-positions-move-cards-smoothly");
    {
        const auto a = run_layout(9, 4.0);
        const auto b = run_layout(9, 4.1);
        double centre_a = 0.0;
        double moved_b = 0.0;
        for (const PlacedCard &card : a)
        {
            if (near(card.slot, 0.0))
                centre_a = card.quad.centre.x;
        }
        for (const PlacedCard &card : b)
        {
            if (near(card.slot, -0.1))
                moved_b = card.quad.centre.x;
        }
        CHECK(moved_b < centre_a);
        CHECK(centre_a - moved_b > 0.0 && centre_a - moved_b < 40.0);
    }
}

void test_wrap()
{
    begin("wrap-around-puts-the-last-item-next-to-the-first");
    CHECK_CLOSE(slot_for(0, 4.0, 5, true), 1.0, 1e-12);
    CHECK_CLOSE(slot_for(4, 4.0, 5, true), 0.0, 1e-12);
    CHECK_CLOSE(slot_for(3, 4.0, 5, true), -1.0, 1e-12);
    for (const PlacedCard &card : run_layout(5, 4.0))
    {
        if (card.index == 4)
        {
            CHECK_CLOSE(card.slot, 0.0, 1e-12);
            CHECK_CLOSE(card.quad.centre.x, kScreenW / 2.0, 1e-9);
        }
        if (card.index == 0)
            CHECK_CLOSE(card.slot, 1.0, 1e-12);
    }

    begin("wrap-around-slots-are-unique-and-bounded");
    for (int count : {2, 3, 5, 9, 15})
    {
        for (double pos : {0.0, 0.5, count - 1.0, count / 2.0})
        {
            std::vector<double> slots;
            for (int index = 0; index < count; ++index)
                slots.push_back(slot_for(index, pos, count, true));
            for (std::size_t i = 0; i < slots.size(); ++i)
            {
                CHECK(slots[i] >= -count / 2.0 - 1e-9 && slots[i] <= count / 2.0 + 1e-9);
                for (std::size_t j = 0; j < i; ++j)
                    CHECK(std::round(slots[i] * 1e9) != std::round(slots[j] * 1e9));
            }
        }
    }

    begin("without-wrap-slots-are-unbounded-and-ordered");
    for (int index = 0; index < 9; ++index)
        CHECK_CLOSE(slot_for(index, 0.0, 9, false), static_cast<double>(index), 1e-12);
}

void test_shadows()
{
    begin("shadow-law-gives-two-ellipses-per-card");
    const PlacedCard *middle = nullptr;
    const auto middle_cards = run_layout(9, 4.0);
    for (const PlacedCard &card : middle_cards)
    {
        if (near(card.slot, 0.0))
            middle = &card;
    }
    CHECK(middle != nullptr);
    std::array<ShadowEllipse, 2> ellipses{};
    shadow_ellipses(*middle, shadow_plane_y(), kShadowPlaneOffset, ellipses);
    const ShadowEllipse &contact = ellipses[0];
    const ShadowEllipse &ambient = ellipses[1];
    CHECK(contact.strength > 0.4 && contact.strength < 0.66);
    CHECK_CLOSE(ambient.strength, 0.13, 1e-12);
    CHECK_CLOSE(contact.ry, contact.rx * 0.15, 1e-9);
    CHECK_CLOSE(ambient.ry, ambient.rx * 0.34, 1e-9);
    CHECK(ambient.rx > contact.rx);
    CHECK(contact.rx > width_span(middle->quad) / 2.0);
    CHECK(contact.softness < ambient.softness);
    for (const ShadowEllipse &ellipse : ellipses)
    {
        CHECK_CLOSE(ellipse.centre.y, shadow_plane_y(), 1e-9);
        CHECK_CLOSE(ellipse.centre.x, middle->quad.centre.x, 1e-9);
    }

    begin("shadow-shrinks-and-softens-with-gap");
    std::array<ShadowEllipse, 2> near_gap{};
    std::array<ShadowEllipse, 2> far_gap{};
    shadow_ellipses(*middle, shadow_plane_y(), 0.0, near_gap);
    shadow_ellipses(*middle, shadow_plane_y(), 60.0, far_gap);
    CHECK(far_gap[0].strength < near_gap[0].strength);
    CHECK(far_gap[0].softness > near_gap[0].softness);

    begin("shadow-width-follows-the-projected-card");
    std::array<ShadowEllipse, 2> turned{};
    const auto turned_cards = run_layout(9, 4.0);
    for (const PlacedCard &card : turned_cards)
    {
        if (near(card.slot, 3.0))
            shadow_ellipses(card, shadow_plane_y(), kShadowPlaneOffset, turned);
    }
    CHECK(turned[0].rx < contact.rx);
    CHECK(turned[0].strength < contact.strength);

    begin("placed-card-fields-are-finite");
    const auto cards = run_layout(5, 2.0);
    CHECK(!cards.empty());
    for (const PlacedCard &card : cards)
    {
        CHECK(std::isfinite(card.angle) && std::isfinite(card.depth));
        CHECK(card.index >= 0 && card.index < 5);
    }
}

// --- navigation and snapping (test_coverflow_animation.py) --------------

void test_navigation()
{
    begin("initial-state-selects-the-first-item");
    const NavState initial{};
    CHECK(initial.count == 0 && initial.selected == 0 && near(initial.pos, 0.0));
    const NavState nine{9, 0, 0.0, true};
    CHECK(near(target(nine), 0.0));
    CHECK(is_settled(nine));

    begin("empty-and-single-item-state-is-inert");
    const NavState empty{0, 0, 0.0, true};
    CHECK(near(target(empty), 0.0));
    CHECK(step(empty, 1).selected == 0 && near(step(empty, 1).pos, 0.0));
    CHECK(select(empty, 3).selected == 0);
    CHECK(advance(empty, 0.5).pos == 0.0);
    const NavState single{1, 0, 0.0, true};
    CHECK(step(single, 1).selected == 0 && near(step(single, 1).pos, 0.0));
    CHECK(select(single, 9).selected == 0);
    CHECK(advance(single, 0.5).pos == 0.0);

    begin("step-and-select-move-the-selection");
    CHECK(step(NavState{9, 0, 0.0, true}, 1).selected == 1);
    CHECK(select(NavState{9, 0, 0.0, true}, 5).selected == 5);
    CHECK(step(NavState{9, 0, 0.0, true}, 1).selected == 1);
    CHECK(step(NavState{9, 0, 0.0, true}, -1).selected == 8);
    CHECK(step(NavState{9, 0, 0.0, false}, -1).selected == 0);

    begin("clamping-without-wrap");
    CHECK(step(NavState{5, 0, 0.0, false}, -1).selected == 0);
    CHECK(step(NavState{5, 4, 4.0, false}, 1).selected == 4);

    begin("wrap-around-at-both-ends");
    const NavState last = step(NavState{5, 4, 4.0, true}, 1);
    CHECK(last.selected == 0);
    CHECK_CLOSE(target(last), 5.0, 1e-12);
    const NavState first = step(NavState{5, 0, 0.0, true}, -1);
    CHECK(first.selected == 4);
    CHECK_CLOSE(target(first), -1.0, 1e-12);

    begin("unwrap-target-chooses-the-nearest-equivalent");
    CHECK_CLOSE(unwrap_target(5, 4.0, 0), 5.0, 1e-12);
    CHECK_CLOSE(unwrap_target(5, 0.0, 4), -1.0, 1e-12);
    CHECK_CLOSE(unwrap_target(5, 1.0, 2), 2.0, 1e-12);
    CHECK_CLOSE(unwrap_target(9, 3.0, 7, false), 7.0, 1e-12);
    CHECK_CLOSE(unwrap_target(1, 0.0, 0), 0.0, 1e-12);
}

void test_snapping()
{
    begin("snapping-converges-and-then-stops-exactly");
    NavState state = step(NavState{9, 0, 0.0, true}, 1);
    for (int frame = 0; frame < 240; ++frame)
        state = advance(state, 1.0 / 60.0);
    CHECK(state.pos == 1.0);
    CHECK(is_settled(state));
    CHECK(advance(state, 1.0 / 60.0).pos == state.pos);
    CHECK(advance(state, 10.0).pos == state.pos);

    begin("snapping-never-overshoots-and-is-monotonic");
    state = select(NavState{9, 0, 0.0, true}, 4);
    double previous = state.pos;
    for (int frame = 0; frame < 60; ++frame)
    {
        state = advance(state, 1.0 / 60.0);
        CHECK(state.pos >= previous - 1e-12);
        CHECK(state.pos <= 4.0);
        previous = state.pos;
    }
    CHECK(state.pos == 4.0);

    begin("snapping-is-dt-invariant-when-subdivided");
    const NavState one = advance(select(NavState{9, 0, 0.0, true}, 3), 0.12);
    NavState many = select(NavState{9, 0, 0.0, true}, 3);
    for (int frame = 0; frame < 6; ++frame)
        many = advance(many, 0.02);
    CHECK_CLOSE(many.pos, one.pos, 1e-9);

    begin("advance-zero-and-large-steps");
    state = select(NavState{9, 0, 0.0, true}, 2);
    CHECK(advance(state, 0.0).pos == state.pos);
    CHECK(advance(state, 5.0).pos == 2.0);
    // The Python reference raises for a negative dt; the port leaves the
    // state untouched instead (no exceptions on the target).
    CHECK(advance(state, -0.01).pos == state.pos);

    begin("eased-motion-is-smooth-not-linear");
    const NavState first = advance(select(NavState{9, 0, 0.0, true}, 1), 1.0 / 60.0);
    CHECK(first.pos > 0.05 && first.pos < 0.35);
    const NavState half = settle(NavState{9, 1, 0.0, true}, kTau);
    CHECK(half.pos > 0.55 && half.pos < 0.75);
    CHECK(half.pos < 1.0);

    begin("navigation-preserves-continuous-position");
    const NavState moved = step(NavState{9, 2, 2.3, true}, 1);
    CHECK(moved.pos == 2.3);
    CHECK_CLOSE(target(moved), 3.0, 1e-12);

    begin("settle-reaches-the-target-for-every-selection");
    for (int index = 0; index < 9; ++index)
    {
        state = settle(select(NavState{9, 0, 0.0, true}, index), 1.0);
        CHECK(state.selected == index);
        CHECK_CLOSE(std::fmod(state.pos + 9.0, 9.0), index % 9, 1e-6);
        CHECK(is_settled(state));
    }

    begin("snapping-stops-within-the-epsilon-band");
    state = NavState{9, 2, 2.0 - kSnapEpsilon / 2.0, true};
    CHECK(advance(state, 1e-9).pos == 2.0);

    begin("repeated-navigation-accumulates-deterministically");
    NavState three = NavState{9, 0, 0.0, true};
    for (int count = 0; count < 3; ++count)
        three = step(three, 1);
    CHECK(three.selected == 3);
    CHECK_CLOSE(target(three), 3.0, 1e-12);
}
} // namespace

// --- shell state machine and catalog -----------------------------------

void test_catalog()
{
    using namespace ps5::shell;
    begin("catalog-parses-entry-objects");
    const char json[] = R"([
        {"id": "CTR-P-AAAA", "title": "Super Example", "subtitle": "Example Soft",
         "tone": "#204080", "art": "/data/PSDS/library/art/CTR-P-AAAA.png"},
        {"id": "CTR-P-BBBB", "title": "Puzzle Row", "subtitle": "Puzzle Co",
         "tone": "#ff8800", "art": "/data/PSDS/library/art/CTR-P-BBBB.png"}
    ])";
    std::array<Game, kMaxGames> games{};
    CHECK(parse_catalog(json, games) == 2);
    CHECK(std::strcmp(games[0].id.data(), "CTR-P-AAAA") == 0);
    CHECK(std::strcmp(games[0].title.data(), "Super Example") == 0);
    CHECK(std::strcmp(games[0].subtitle.data(), "Example Soft") == 0);
    CHECK(std::strcmp(games[0].art.data(), "/data/PSDS/library/art/CTR-P-AAAA.png") == 0);
    CHECK(games[0].tone == pack(0x20, 0x40, 0x80));
    CHECK(std::strcmp(games[1].title.data(), "Puzzle Row") == 0);
    CHECK(games[1].tone == pack(0xff, 0x88, 0x00));

    begin("catalog-accepts-a-games-wrapper");
    const char wrapped[] = R"({"games": [{"id": "one", "title": "One"}]})";
    CHECK(parse_catalog(wrapped, games) == 1);
    CHECK(std::strcmp(games[0].id.data(), "one") == 0);

    begin("catalog-falls-back-to-art-url-and-id");
    const char minimal[] = R"([{"id": "solo-game", "art_url": "/art/solo.png"}])";
    CHECK(parse_catalog(minimal, games) == 1);
    CHECK(std::strcmp(games[0].art.data(), "/art/solo.png") == 0);
    Shell shell;
    shell.load_catalog(minimal);
    CHECK(std::strcmp(shell.game(0).title.data(), "solo-game") == 0);

    begin("catalog-ignores-unknown-keys-and-escapes");
    const char noisy[] = R"([{"extra": {"deep": [1, 2, 3]}, "id": "x", "title": "A \"Quoted\" Title"}])";
    CHECK(parse_catalog(noisy, games) == 1);
    CHECK(std::strcmp(games[0].title.data(), "A \"Quoted\" Title") == 0);

    begin("catalog-survives-malformed-json");
    CHECK(parse_catalog("", games) == 0);
    CHECK(parse_catalog("not json", games) == 0);
    CHECK(parse_catalog("[", games) == 0);
    CHECK(parse_catalog("[{\"id\": \"a\"", games) == 0);
    CHECK(parse_catalog("[]", games) == 0);

    begin("tone-parsing-hex-with-fallback");
    CHECK(parse_tone("#000000", pack(9, 9, 9)) == pack(0, 0, 0));
    CHECK(parse_tone("#FFFFFF", pack(9, 9, 9)) == pack(255, 255, 255));
    CHECK(parse_tone("#123", pack(9, 9, 9)) == pack(9, 9, 9));
    CHECK(parse_tone("nope", pack(9, 9, 9)) == pack(9, 9, 9));

    begin("catalog-caps-at-max-games");
    std::string many = "[";
    for (int index = 0; index < kMaxGames + 5; ++index)
    {
        if (index)
            many += ",";
        many += "{\"id\": \"g\"}";
    }
    many += "]";
    CHECK(parse_catalog(many, games) == kMaxGames);
}

void test_state_machine()
{
    using namespace ps5::shell;
    Shell shell;
    shell.load_catalog(R"([
        {"id": "a", "title": "Alpha"}, {"id": "b", "title": "Bravo"},
        {"id": "c", "title": "Charlie"}, {"id": "d", "title": "Delta"},
        {"id": "e", "title": "Echo"}
    ])");
    CHECK(shell.game_count() == 5);
    CHECK(shell.screen() == Screen::browse);
    CHECK(shell.selected_index() == 0);

    begin("dpad-left-right-moves-the-selection");
    shell.handle(Action::right);
    shell.handle(Action::right);
    CHECK(shell.selected_index() == 2);
    shell.handle(Action::left);
    CHECK(shell.selected_index() == 1);

    begin("selection-wraps-around-both-ends");
    shell.handle(Action::left);
    shell.handle(Action::left);
    CHECK(shell.selected_index() == 4);
    shell.handle(Action::right);
    CHECK(shell.selected_index() == 0);

    begin("cross-opens-the-selected-game");
    CHECK(shell.opened_game() == nullptr);
    shell.handle(Action::right);
    shell.handle(Action::confirm);
    CHECK(shell.opened_game() != nullptr);
    CHECK(std::strcmp(shell.opened_game(), "b") == 0);
    shell.clear_opened();
    CHECK(shell.opened_game() == nullptr);

    begin("options-opens-the-settings-pane");
    shell.handle(Action::options);
    CHECK(shell.screen() == Screen::settings);
    CHECK(shell.settings_row() == SettingsRow::screen);
    shell.handle(Action::back);
    CHECK(shell.screen() == Screen::browse);

    begin("settings-rows-move-and-wrap");
    shell.handle(Action::options);
    shell.handle(Action::up);
    CHECK(shell.settings_row() == SettingsRow::about);
    shell.handle(Action::down);
    CHECK(shell.settings_row() == SettingsRow::screen);
    shell.handle(Action::down);
    CHECK(shell.settings_row() == SettingsRow::second);

    begin("settings-rows-are-informational");
    // coverflow/ui.py's panel rows show values; they change no state. Only
    // the last row (or OPTIONS/BACK) leaves the pane.
    CHECK(shell.wrap() && shell.shadows());
    shell.handle(Action::confirm);
    CHECK(shell.screen() == Screen::settings);
    CHECK(shell.wrap() && shell.shadows());
    shell.handle(Action::options); // closes the pane
    CHECK(shell.screen() == Screen::browse);

    begin("selection-moves-one-step-per-press");
    shell.handle(Action::left); // selection was 1
    CHECK(shell.selected_index() == 0);
    shell.handle(Action::right);
    CHECK(shell.selected_index() == 1);

    begin("settings-close-row-leaves-the-pane");
    shell.handle(Action::options);
    shell.handle(Action::down);
    shell.handle(Action::down);
    shell.handle(Action::down);
    shell.handle(Action::down);
    CHECK(shell.settings_row() == SettingsRow::about);
    shell.handle(Action::confirm);
    CHECK(shell.screen() == Screen::browse);

    begin("empty-catalog-shows-the-empty-state");
    Shell empty;
    empty.load_catalog("[]");
    CHECK(empty.game_count() == 0);
    empty.handle(Action::right);
    empty.handle(Action::left);
    empty.handle(Action::confirm);
    CHECK(empty.selected_index() == 0);
    CHECK(empty.opened_game() == nullptr);
    CHECK(empty.nav().pos == 0.0);

    begin("render-draws-title-count-and-empty-state");
    std::vector<Pixel> frame(static_cast<std::size_t>(kFrameWidth) * kFrameHeight);
    const Pixel ink = pack(232, 236, 244);       // ui.py TEXT
    const Pixel title_ink = pack(255, 176, 64);  // ui.py ACCENT (the large title)
    const Pixel muted = pack(140, 148, 162);      // ui.py TEXT_DIM
    auto count_ink = [&](const std::vector<Pixel> &buffer, int x0, int y0, int x1, int y1,
                         Pixel colour) {
        int found = 0;
        for (int y = y0; y < y1; ++y)
        {
            for (int x = x0; x < x1; ++x)
            {
                if (buffer[static_cast<std::size_t>(y * kFrameWidth + x)] == colour)
                    ++found;
            }
        }
        return found;
    };
    shell.render(frame);
    CHECK(count_ink(frame, 300, 745, 1620, 815, title_ink) > 20); // accent title
    CHECK(count_ink(frame, 700, 855, 1220, 900, muted) > 20);     // "1 / 5" counter
    empty.render(frame);
    CHECK(count_ink(frame, 300, 745, 1620, 815, ink) > 20);       // "Choose a game."

    begin("render-maps-covers-onto-the-selected-card");
    // Let the snap animation settle exactly so the selection is the centred
    // card at full alpha.
    for (int tick = 0; tick < 60; ++tick)
        shell.advance(1.0 / 60.0);
    CHECK(ps5::coverflow::is_settled(shell.nav()));
    const std::array<Pixel, 16> cover_pixels = {
        pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0),
        pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0),
        pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0),
        pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0), pack(255, 0, 0)};
    shell.set_cover(shell.selected_index(), Bitmap{4, 4, cover_pixels.data()});
    shell.render(frame);
    const Pixel centre = frame[static_cast<std::size_t>(540 * kFrameWidth + 960)];
    CHECK(centre == pack(255, 0, 0));
}

// --- cart-art PNG decoding ----------------------------------------------

void test_art_decode()
{
    // A real 2x2 RGB PNG (red, green, blue, white), as PIL writes them.
    static const unsigned char tiny_png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00,
        0x00, 0xfd, 0xd4, 0x9a, 0x73, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78,
        0xda, 0x63, 0xf8, 0xcf, 0xc0, 0xc0, 0xf0, 0x9f, 0x81, 0x91, 0x81, 0xe1, 0xff, 0xff,
        0xff, 0x0c, 0x00, 0x1e, 0xf6, 0x04, 0xfd, 0x0b, 0x31, 0x7c, 0x09, 0x00, 0x00, 0x00,
        0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
    begin("png-decoder-maps-cart-art-pixels");
    PsdsImage image{};
    CHECK(psds_png_decode(tiny_png, sizeof(tiny_png), &image) == 1);
    CHECK(image.width == 2 && image.height == 2);
    if (image.pixels != nullptr && image.width == 2 && image.height == 2)
    {
        CHECK(image.pixels[0] == ps5::shell::pack(255, 0, 0));
        CHECK(image.pixels[1] == ps5::shell::pack(0, 255, 0));
        CHECK(image.pixels[2] == ps5::shell::pack(0, 0, 255));
        CHECK(image.pixels[3] == ps5::shell::pack(255, 255, 255));
    }
    psds_png_free(&image);
    CHECK(image.pixels == nullptr);

    begin("png-decoder-rejects-malformed-input");
    PsdsImage bad{};
    CHECK(psds_png_decode("not a png at all", 16, &bad) == 0);
    CHECK(psds_png_decode(tiny_png, sizeof(tiny_png) / 2, &bad) == 0);
    CHECK(psds_png_decode(nullptr, 0, &bad) == 0);
}

// --- the selected card's label (console defect: blank grey centre) -------

// The five hue classes of the solid test covers, checked by channel
// dominance so shading, dimming and the amber glow cannot fake them.
int hue_class(ps5::shell::Pixel pixel)
{
    const int red = static_cast<int>(pixel & 0xffu);
    const int green = static_cast<int>((pixel >> 8) & 0xffu);
    const int blue = static_cast<int>((pixel >> 16) & 0xffu);
    if (red > green + 30 && red > blue + 30 && green < 120 && blue < 120)
        return 0; // red
    if (green > red + 30 && green > blue + 30 && red < 140 && blue < 140)
        return 1; // green
    if (blue > red + 30 && blue > green + 30 && red < 140 && green < 140)
        return 2; // blue
    if (red > blue + 40 && green > blue + 40 && red > 90 && green > 90)
        return 3; // yellow
    if (red > green + 30 && blue > green + 30 && red > 70 && blue > 70)
        return 4; // purple
    return -1;
}

int count_hue(const std::vector<ps5::shell::Pixel> &frame, int x0, int y0, int x1, int y1,
              int klass)
{
    int found = 0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t at =
                static_cast<std::size_t>(y * ps5::shell::kFrameWidth + x);
            if (hue_class(frame[at]) == klass)
                ++found;
        }
    }
    return found;
}

void test_selected_label()
{
    using namespace ps5::shell;
    Shell shell;
    shell.load_catalog(R"([
        {"id": "g0", "title": "RED GAME"}, {"id": "g1", "title": "GREEN GAME"},
        {"id": "g2", "title": "BLUE GAME"}, {"id": "g3", "title": "YELLOW GAME"},
        {"id": "g4", "title": "PURPLE GAME"}
    ])");
    // Strong solid covers, one hue per game. The selected card (g0, slot 0)
    // uses a deliberately non-square bitmap so the cover-crop mapping is
    // exercised on the card that reads at 1.12x.
    const Pixel hues[5] = {pack(220, 30, 30), pack(30, 200, 40), pack(40, 60, 220),
                           pack(220, 200, 30), pack(160, 40, 200)};
    std::array<std::vector<Pixel>, 5> art{};
    art[0].assign(64 * 16, hues[0]);
    for (int index = 1; index < 5; ++index)
        art[static_cast<std::size_t>(index)].assign(16 * 64, hues[index]);
    shell.set_cover(0, Bitmap{64, 16, art[0].data()});
    for (int index = 1; index < 5; ++index)
        shell.set_cover(index,
                        Bitmap{16, 64, art[static_cast<std::size_t>(index)].data()});
    for (int tick = 0; tick < 60; ++tick)
        shell.advance(1.0 / 60.0);
    CHECK(ps5::coverflow::is_settled(shell.nav()));

    // Where each card's label sits at rest: slot * 34.06 mm projected through
    // the shell camera (6480 focal, 900 mm eye). g0 slot 0 (centre), g1 +1,
    // g2 +2, g3 -2, g4 -1.
    const int boxes[5][4] = {
        {880, 470, 1040, 650},  {1123, 480, 1283, 640}, {1363, 480, 1523, 640},
        {397, 480, 557, 640},   {637, 480, 797, 640},
    };

    begin("selected-card-keeps-its-label-while-idle");
    // The console defect: once the shell idles, only the selected cartridge
    // turned (a spin applied through its closeness) and spent most of each
    // revolution showing its blank grey back while the four neighbours kept
    // their stickers. The label must stay up at every idle frame, checked
    // across a full revolution of the old turntable (it was 45 deg/s).
    std::vector<Pixel> frame(static_cast<std::size_t>(kFrameWidth) * kFrameHeight);
    const int sample_seconds[6] = {0, 1, 2, 3, 5, 8};
    int elapsed = 0;
    for (int second : sample_seconds)
    {
        for (int tick = elapsed * 60; tick < second * 60; ++tick)
            shell.advance(1.0 / 60.0);
        elapsed = second;
        shell.render(frame);
        for (int index = 0; index < 5; ++index)
        {
            const int *box = boxes[index];
            CHECK(count_hue(frame, box[0], box[1], box[2], box[3], index) > 500);
        }
    }

    begin("label-band-shows-the-title-strip");
    // The sticker's title band samples the pre-rendered title strip in its
    // own pixel grid: paper tone with the title in dark ink, never a black
    // strip where the lookup missed the texture.
    shell.render(frame);
    int paper = 0;
    int ink = 0;
    for (int y = 448; y < 474; ++y)
    {
        for (int x = 860; x < 1060; ++x)
        {
            const Pixel pixel = frame[static_cast<std::size_t>(y * kFrameWidth + x)];
            const int red = static_cast<int>(pixel & 0xffu);
            const int green = static_cast<int>((pixel >> 8) & 0xffu);
            const int blue = static_cast<int>((pixel >> 16) & 0xffu);
            if (red > 150 && green > 150 && blue > 150)
                ++paper;
            else if (red < 45 && green < 45 && blue < 45)
                ++ink;
        }
    }
    CHECK(paper > 1000);
    CHECK(ink > 100);
}

void run_shell_tests()
{
    test_catalog();
    test_state_machine();
    test_selected_label();
    test_art_decode();
}

int main()
{
    test_constants();
    test_arc_and_projection();
    test_quads();
    test_homography();
    test_layout();
    test_wrap();
    test_shadows();
    test_navigation();
    test_snapping();
    run_shell_tests();

    std::printf("%d tests, %d checks, %d failures\n", tests, checks, failures);
    return failures == 0 ? 0 : 1;
}
