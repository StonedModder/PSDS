"""Card layers: the reference print stack (SPEC 8), thickness and backdrop."""

import re

import pytest
from PIL import Image, ImageChops, ImageStat

from coverflow.card import (
    LAYER_ORDER,
    art_layer,
    background_layer,
    code_for,
    code_layer,
    compose_card,
    default_title,
    drop_shadow_layer,
    edge_layer,
    header_layer,
    label_layer,
    layer_stack,
    plate_mask,
    publisher_for,
    publisher_layer,
    recess_layer,
    seal_layer,
    shell_layer,
    specular_sheen_layer,
)
from coverflow.geometry import (
    ANGLE_STEP,
    ART_H,
    ART_W,
    ART_X,
    ART_Y,
    CARD_BEVEL,
    CARD_H,
    CARD_W,
    HEADER_H,
    KINDS,
    LABEL_GAP,
    LABEL_H,
    LABEL_W,
    LABEL_X,
    LABEL_Y,
    PUBLISHER_H,
    SEAL_H,
    SEAL_W,
    SEAL_Y,
    edge_side,
    mm,
    visible_thickness,
)

SIZE = (round(CARD_W), round(CARD_H))


def band(image, box):
    """Mean RGBA value of a region, used to compare brightness of layers."""
    return sum(ImageStat.Stat(image.convert("RGBA").crop(box)).mean) / 4


def mean_alpha(image):
    return ImageStat.Stat(image.getchannel("A")).mean[0] / 255.0


def alpha_at(image, x, y):
    channel = image if image.mode == "L" else image.getchannel("A")
    return channel.getpixel((round(x), round(y)))


def is_red(colour):
    return colour[0] > 150 and colour[1] < 100 and colour[2] < 100


def test_layer_order_is_the_documented_print_stack():
    assert LAYER_ORDER == ("shell", "recess", "label", "art", "header",
                           "publisher", "code", "seal", "edge", "sheen")


def test_layer_stack_has_exactly_the_documented_layers():
    stack = layer_stack(2, "Test")
    assert tuple(stack) == LAYER_ORDER
    for layer in stack.values():
        assert layer.size == SIZE
        assert layer.mode == "RGBA"


def test_composed_card_is_opaque_at_the_spec_size():
    card = compose_card(3)
    assert card.size == SIZE
    assert card.mode == "RGBA"
    # The shell fills the whole card, so nothing is see-through.
    assert card.getchannel("A").getextrema() == (255, 255)


def test_composed_card_scales_with_supersampling():
    assert compose_card(3, ss=2).size == (2 * SIZE[0], 2 * SIZE[1])


def test_composition_is_the_alpha_stack_of_its_layers():
    rebuilt = Image.new("RGBA", SIZE, (0, 0, 0, 0))
    for layer in layer_stack(3, default_title(3)).values():
        rebuilt.alpha_composite(layer)
    assert ImageChops.difference(rebuilt, compose_card(3)).getbbox() is None


def test_composition_is_deterministic():
    assert compose_card(4).tobytes() == compose_card(4).tobytes()
    assert compose_card(4, angle=0.7).tobytes() == compose_card(4, angle=0.7).tobytes()


def test_shell_colour_is_the_3ds_plastic_in_the_margin():
    shell = compose_card(0)
    # Right of the label plate is bare shell: 202, 202, 198.
    pixel = shell.getpixel((round(CARD_W) - 6, round(CARD_H / 2)))[:3]
    assert pixel == pytest.approx(KINDS["3ds"].shell, abs=14)


def test_recess_is_darker_than_the_sticker_it_carries():
    card = compose_card(0)
    middle = round(CARD_H / 2)
    gap_x = round(LABEL_X - LABEL_GAP / 2)
    sticker_x = round(LABEL_X + 6)
    assert band(card, (gap_x, middle, gap_x + 2, middle + 2)) < band(
        card, (sticker_x, middle, sticker_x + 2, middle + 2))


def test_header_band_is_paper_white_with_one_accent_letter():
    header = header_layer("Iron Meridian", 4)
    assert band(header, (round(LABEL_X) + 2, round(LABEL_Y) + 3,
                         round(LABEL_X) + 8, round(LABEL_Y) + 9)) > 190
    colours = header.convert("RGB").getcolors(1 << 20)
    assert any(is_red(colour) for _, colour in colours)


def test_label_plate_is_a_cut_rounded_rectangle():
    mask = plate_mask(1)
    assert alpha_at(mask, LABEL_X + LABEL_W / 2, LABEL_Y + LABEL_H / 2) == 255
    assert alpha_at(mask, LABEL_X - LABEL_GAP - 1, LABEL_Y + LABEL_H / 2) == 0
    # The bottom-left corner is chamfered away, the other three are not.
    assert alpha_at(mask, LABEL_X + 1, LABEL_Y + LABEL_H - 1) == 0
    # The other three corners are only rounded (1 mm), never chamfered.
    assert alpha_at(mask, LABEL_X + LABEL_W - 3, LABEL_Y + LABEL_H - 3) > 0
    assert alpha_at(mask, LABEL_X + 3, LABEL_Y + 3) > 0


def test_art_is_clipped_to_the_plate_and_differs_per_index():
    digests = [art_layer(index).tobytes() for index in range(6)]
    assert len(set(digests)) == 6
    assert art_layer(2).tobytes() == art_layer(2).tobytes()
    # Nothing spills outside the sticker.
    assert alpha_at(art_layer(1), 2, 2) == 0
    assert alpha_at(art_layer(1), ART_X + ART_W / 2, ART_Y + ART_H / 2) > 0


def test_art_stops_at_the_art_rect_not_at_the_plate():
    art = art_layer(1)
    # Below the artwork, inside the plate, is the publisher strip: no art there.
    assert alpha_at(art, ART_X + 5, ART_Y + ART_H + 4) == 0
    assert alpha_at(art, ART_X + 5, ART_Y + 3) > 0


def test_artwork_area_matches_the_spec_bands():
    assert (ART_X, ART_Y) == pytest.approx((LABEL_X, LABEL_Y + HEADER_H))
    assert ART_W == pytest.approx(LABEL_W)
    assert ART_H == pytest.approx(mm(20.8))
    assert ART_Y + ART_H + PUBLISHER_H == pytest.approx(LABEL_Y + LABEL_H)


def test_publisher_strip_carries_paper_an_icon_and_a_name():
    strip = publisher_layer(3).convert("RGB")
    top = round(LABEL_Y + LABEL_H - PUBLISHER_H)
    region = strip.crop((round(LABEL_X), top, round(LABEL_X + LABEL_W),
                         top + round(PUBLISHER_H)))
    colours = region.getcolors(1 << 20)
    assert any(sum(colour) > 600 for _, colour in colours), "no paper strip"
    assert any(is_red(colour) for _, colour in colours), "no icon"
    assert any(sum(colour) < 260 for _, colour in colours), "no publisher name"


def test_code_is_right_aligned_and_uses_the_spec_format():
    assert re.fullmatch(r"WEB-[A-Z0-9X]{3}-E-USA", code_for(0))
    assert code_for(0) != code_for(1)
    layer = code_layer(3)
    y0 = round(LABEL_Y + LABEL_H - PUBLISHER_H)
    right = round(LABEL_X + LABEL_W - mm(1.5))
    assert mean_alpha(layer.crop((right - 60, y0, right, y0 + round(PUBLISHER_H)))) > 0.02
    assert alpha_at(layer, LABEL_X + 4, y0 + 2) == 0


def test_embossed_seal_is_relief_with_no_ink():
    seal = seal_layer()
    x0 = (CARD_W - SEAL_W) / 2
    inside = seal.crop((round(x0), round(SEAL_Y), round(x0 + SEAL_W), round(SEAL_Y + SEAL_H)))
    assert 0 < inside.getchannel("A").getextrema()[1] <= 96
    assert alpha_at(seal, CARD_W / 2, SEAL_Y - mm(2)) == 0


def test_edge_is_invisible_head_on_and_grows_as_the_card_turns():
    assert edge_layer(0.0).getchannel("A").getextrema() == (0, 0)
    widths = []
    for angle in (ANGLE_STEP, 2 * ANGLE_STEP, 3 * ANGLE_STEP, 4 * ANGLE_STEP):
        layer = edge_layer(angle)
        strip = layer.getchannel("A").crop((0, 0, round(visible_thickness(angle)) + 1, layer.height))
        assert strip.getextrema()[1] == 255
        widths.append(round(visible_thickness(angle)))
    assert widths == sorted(widths)
    assert widths[-1] > widths[0]


def test_edge_switches_side_with_the_arc():
    angle = 2 * ANGLE_STEP
    span = round(visible_thickness(angle))
    right_card = edge_layer(angle)
    left_card = edge_layer(-angle)
    assert edge_side(angle) == "left" and edge_side(-angle) == "right"
    assert alpha_at(right_card, 0, CARD_H / 2) == 255
    assert alpha_at(right_card, CARD_W - 1, CARD_H / 2) == 0
    assert alpha_at(left_card, CARD_W - 1, CARD_H / 2) == 255
    assert alpha_at(left_card, span + 2, CARD_H / 2) == 0


def test_sheen_is_confined_to_the_sticker_and_grows_with_rotation():
    flat = specular_sheen_layer(0.0)
    turned = specular_sheen_layer(0.6)
    steep = specular_sheen_layer(1.2)
    assert mean_alpha(flat) < mean_alpha(turned) < mean_alpha(steep)
    assert (specular_sheen_layer(0.5).tobytes()
            == specular_sheen_layer(-0.5).tobytes())
    # Bare shell outside the plate never catches the coat highlight.
    assert alpha_at(steep, 3, 3) == 0
    assert alpha_at(steep, LABEL_X + LABEL_W / 2, LABEL_Y + LABEL_H / 2) > 0
    assert steep.getchannel("A").getextrema()[1] < 190


def test_drop_shadow_footprint_is_an_ellipse():
    shadow = drop_shadow_layer()
    assert shadow.size == SIZE
    assert shadow.mode == "L"
    assert shadow.getpixel((round(CARD_W / 2), round(CARD_H / 2))) == 255
    assert shadow.getpixel((0, 0)) == 0


def test_background_is_a_dark_gradient_with_a_vignette():
    backdrop = background_layer(SIZE)
    assert backdrop.size == SIZE
    corner = band(backdrop, (0, 0, 12, 12))
    centre = band(backdrop, (CARD_W / 2 - 10, CARD_H / 2 - 10, CARD_W / 2 + 10, CARD_H / 2 + 10))
    assert corner < centre


def test_background_accepts_an_explicit_size():
    assert background_layer((320, 180)).size == (320, 180)


def test_shell_bevel_is_visible_but_never_loud():
    shell = shell_layer()
    edge = band(shell, (0, 0, round(CARD_BEVEL), round(CARD_BEVEL)))
    middle = band(shell, (CARD_W / 2 - 4, CARD_H / 2 - 4, CARD_W / 2 + 4, CARD_H / 2 + 4))
    assert 0.8 < edge / middle < 1.2


def test_titles_and_publishers_are_stable_and_distinct():
    titles = [default_title(index) for index in range(6)]
    assert len(set(titles)) == 6
    assert default_title(2) == default_title(2)
    assert publisher_for(0) and publisher_for(0) == publisher_for(0)


def test_label_layer_draws_the_die_cut_hairline():
    plate = label_layer()
    y = round(LABEL_Y + LABEL_H / 2)
    assert alpha_at(plate, LABEL_X + 1, y) > 0
    assert alpha_at(plate, 2, y) == 0
    assert alpha_at(recess_layer(), round(LABEL_X - LABEL_GAP / 2), y) == 255
