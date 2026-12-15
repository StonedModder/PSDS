"""Layout: which cards exist, where they sit, what order they are painted in."""

import math

import pytest

from coverflow.geometry import (
    ANGLE_STEP,
    CAM_DIST,
    MAX_VISIBLE_ANGLE,
    SCREEN_H,
    SCREEN_W,
    shadow_plane_y,
)
from coverflow.layout import PlacedCard, layout, shadow_ellipses, slot_for


def visible_cards(count, pos, **kwargs):
    return [card for card in layout(count, pos, **kwargs) if card.visible]


def test_empty_list_places_nothing():
    assert layout(0, 0.0) == ()
    assert layout(0, 3.5) == ()
    assert visible_cards(0, 0.0) == []


def test_single_item_is_selected_centred_and_unrotated():
    cards = layout(1, 0.0)
    assert len(cards) == 1
    card = cards[0]
    assert (card.index, card.slot) == (0, 0)
    assert card.angle == 0.0
    assert card.depth == CAM_DIST
    assert card.alpha == 1.0
    assert card.visible is True
    assert card.quad.centroid == pytest.approx((SCREEN_W / 2, 144.0))


def test_one_item_ignores_navigation_offsets():
    for pos in (0.0, -1.0, 2.5):
        cards = layout(1, pos)
        assert len(cards) == 1
        assert cards[0].slot == 0
        assert cards[0].quad.centroid[0] == pytest.approx(SCREEN_W / 2)


def test_layout_returns_one_entry_per_item():
    for count in (1, 2, 5, 9, 15):
        assert len(layout(count, 0.0, wrap=False)) == count


def test_slots_are_index_minus_position_without_wrap():
    cards = {card.index: card.slot for card in layout(9, 3.25, wrap=False)}
    assert cards == {index: index - 3.25 for index in range(9)}


def test_selected_card_faces_the_viewer():
    for pos in (0, 4, 7.0):
        cards = layout(9, pos)
        centred = [card for card in cards if card.slot == 0]
        assert len(centred) == 1
        assert centred[0].angle == 0.0
        assert centred[0].depth == CAM_DIST
        assert centred[0].alpha == 1.0


def test_rotation_bounds_are_never_exceeded_and_outer_cards_are_culled():
    cards = layout(15, 7.0)
    for card in cards:
        if card.visible:
            assert abs(card.angle) <= MAX_VISIBLE_ANGLE + 1e-12
            assert abs(card.slot) <= 4
            assert card.quad.width_span > 0.0
        else:
            # Culled cards are still reported, past the visibility bound.
            assert abs(card.angle) > MAX_VISIBLE_ANGLE
            assert abs(card.slot) > 4


def test_rotation_grows_with_distance_from_the_selection():
    cards = {card.slot: card for card in layout(9, 4.0, wrap=False)}
    angles = [abs(cards[slot].angle) for slot in (0, 1, 2, 3, 4)]
    assert angles == sorted(angles)
    assert cards[1].angle == pytest.approx(ANGLE_STEP)


def test_z_sorting_is_far_to_near_and_the_selection_is_painted_last():
    cards = layout(9, 4.0)
    depths = [card.depth for card in cards]
    assert depths == sorted(depths, reverse=True)
    assert cards[-1].slot == 0
    # The outer pair shares depth; the middle of the list is nearer, the
    # selection nearest of all.
    assert cards[0].depth == pytest.approx(cards[1].depth)
    assert cards[0].depth > cards[len(cards) // 2].depth > cards[-1].depth


def test_z_sorting_is_stable_for_symmetric_pairs():
    cards = layout(9, 4.0)
    for magnitude in (1, 2, 3, 4):
        pair = [card for card in cards if abs(card.slot) == magnitude]
        assert len(pair) == 2
        assert pair[0].depth == pytest.approx(pair[1].depth, abs=1e-9)
        # Ties break on ascending index, i.e. the left card is painted first.
        assert pair[0].slot < pair[1].slot
        assert pair[0].index < pair[1].index


def test_fractional_position_orders_a_straddling_pair():
    # Halfway between two items both are equally deep; the sort must not depend
    # on dictionary order or float noise.
    cards = layout(5, 1.5)
    pair = [card for card in cards if card.slot in (-0.5, 0.5)]
    assert len(pair) == 2
    assert pair[0].depth == pytest.approx(pair[1].depth, abs=1e-9)
    assert pair[0].index < pair[1].index


def test_alpha_dims_toward_the_edges_but_never_vanishes():
    cards = {card.slot: card for card in layout(9, 4.0)}
    alphas = [cards[slot].alpha for slot in (0, 1, 2, 3, 4)]
    assert alphas == sorted(alphas, reverse=True)
    assert alphas[0] == 1.0
    assert 0.2 <= alphas[-1] < 1.0


def test_fractional_positions_move_cards_smoothly():
    def by_slot(pos):
        return {round(card.slot, 6): card for card in layout(9, pos)}

    a, b = by_slot(4.0), by_slot(4.1)
    # Advancing the position slides every card to the left, by a small amount.
    assert b[-0.1].quad.centroid[0] < a[0.0].quad.centroid[0]
    for slot in (0.0, -1.0, 1.0, 2.0):
        moved = a[slot].quad.centroid[0] - b[round(slot - 0.1, 6)].quad.centroid[0]
        assert 0.0 < moved < 40.0


def test_wrap_around_puts_the_last_item_next_to_the_first():
    # Selection at the last index of a wrapping carousel: index 0 sits to the right.
    assert slot_for(index=0, pos=4.0, count=5, wrap=True) == pytest.approx(1.0)
    assert slot_for(index=4, pos=4.0, count=5, wrap=True) == pytest.approx(0.0)
    assert slot_for(index=3, pos=4.0, count=5, wrap=True) == pytest.approx(-1.0)
    cards = layout(5, 4.0, wrap=True)
    by_index = {card.index: card for card in cards}
    assert by_index[4].slot == 0
    assert by_index[0].slot == 1
    assert by_index[4].quad.centroid[0] == pytest.approx(SCREEN_W / 2)


def test_wrap_around_slots_are_unique_and_bounded():
    for count in (2, 3, 5, 9, 15):
        for pos in (0.0, 0.5, count - 1.0, count / 2):
            slots = [slot_for(index, pos, count, True) for index in range(count)]
            assert len(set(round(slot, 9) for slot in slots)) == count
            assert all(-count / 2 - 1e-9 <= slot <= count / 2 + 1e-9 for slot in slots)


def test_without_wrap_slots_are_unbounded_and_ordered():
    slots = [slot_for(index, 0.0, 9, False) for index in range(9)]
    assert slots == [float(index) for index in range(9)]


def test_shadow_law_gives_two_ellipses_per_card():
    card = [c for c in layout(9, 4.0) if c.slot == 0][0]
    contact, ambient = shadow_ellipses(card)
    # SPEC 6.3: a tight contact decal and a broad ambient blob under one floor.
    assert 0.4 < contact.strength < 0.66
    assert ambient.strength == pytest.approx(0.13)
    assert contact.ry == pytest.approx(contact.rx * 0.15)
    assert ambient.ry == pytest.approx(ambient.rx * 0.34)
    assert ambient.rx > contact.rx > card.quad.width_span / 2
    assert contact.softness < ambient.softness
    for ellipse in (contact, ambient):
        assert ellipse.centre[1] == pytest.approx(shadow_plane_y())
        assert ellipse.centre[0] == pytest.approx(card.quad.centroid[0])
    assert 0 < shadow_plane_y() < SCREEN_H


def test_shadow_shrinks_and_softens_with_gap():
    card = [c for c in layout(9, 4.0) if c.slot == 0][0]
    near = shadow_ellipses(card, gap=0.0)[0]
    far = shadow_ellipses(card, gap=60.0)[0]
    assert far.strength < near.strength
    assert far.softness > near.softness


def test_shadow_width_follows_the_projected_card():
    cards = {card.slot: card for card in layout(9, 4.0)}
    middle = shadow_ellipses(cards[0])[0]
    turned = shadow_ellipses(cards[3])[0]
    assert turned.rx < middle.rx
    assert turned.strength < middle.strength  # dimmed cards cast dimmer shadows


def test_placed_card_exposes_the_documented_fields():
    card = layout(5, 2.0)[0]
    assert isinstance(card, PlacedCard)
    assert isinstance(card.visible, bool)
    assert card.index in range(5)
    assert math.isfinite(card.angle) and math.isfinite(card.depth)
