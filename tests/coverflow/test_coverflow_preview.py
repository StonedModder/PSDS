"""Scene compositing and the 512x288 preview contract."""

import pytest
from PIL import Image

from coverflow.preview import (
    POSITIONS,
    PREVIEW_COUNTS,
    PREVIEW_SIZE,
    preview_name,
    preview_selection,
    render_preview,
    write_previews,
)
from coverflow.scene import SSAA, backdrop, render_scene

TITLES = [f"Title {index:02d}" for index in range(15)]


def test_scene_renders_at_the_screen_size():
    image = render_scene(TITLES[:9], 4.0)
    assert image.size == (512, 288)
    assert image.mode == "RGB"


def test_supersampled_scene_still_returns_the_screen_size():
    assert render_scene(TITLES[:9], 4.0, ss=1).size == (512, 288)
    assert render_scene(TITLES[:9], 4.0, ss=3).size == (512, 288)
    assert SSAA >= 2


def test_empty_scene_is_just_the_backdrop():
    empty = render_scene([], 0.0)
    assert empty.tobytes() == backdrop(512, 288).convert("RGB").tobytes()


def test_single_item_scene_draws_one_centred_card():
    one = render_scene(["Solo"], 0.0)
    empty = render_scene([], 0.0)
    assert one.getpixel((256, 144)) != empty.getpixel((256, 144))
    assert one.getpixel((2, 2)) == empty.getpixel((2, 2))
    assert one.getpixel((509, 2)) == empty.getpixel((509, 2))


def test_scene_draws_a_floor_decal_under_the_card():
    frame = render_scene(["Solo"], 0.0)
    empty = render_scene([], 0.0)

    def luminance(x, y):
        return sum(frame.getpixel((x, y))) - sum(empty.getpixel((x, y)))

    # Card base is y = 228; the decal plane is 10 px below it. The shadow must
    # darken the floor under the card, fade with distance, and leave the far
    # corners of the frame untouched.
    under_card = luminance(256, 240)
    further = luminance(256, 262)
    assert under_card < -10
    assert under_card < further < 0
    assert luminance(4, 4) == 0 and luminance(508, 4) == 0
    assert luminance(4, 284) == 0


def test_scene_is_deterministic_and_position_sensitive():
    first = render_scene(TITLES[:9], 0.0)
    again = render_scene(TITLES[:9], 0.0)
    other = render_scene(TITLES[:9], 4.0)
    assert first.tobytes() == again.tobytes()
    assert first.tobytes() != other.tobytes()


def test_scene_handles_out_of_range_positions():
    edges = render_scene(TITLES[:5], 99.0)
    assert edges.size == (512, 288)
    assert edges.getpixel((256, 144)) != render_scene([], 0.0).getpixel((256, 144))


def test_preview_constants_and_names():
    assert PREVIEW_SIZE == (512, 288)
    assert PREVIEW_COUNTS == (5, 9, 15)
    assert POSITIONS == ("first", "middle", "last")
    assert preview_name(5, "first") == "coverflow-05-first.png"
    assert preview_name(9, "middle") == "coverflow-09-middle.png"
    assert preview_name(15, "last") == "coverflow-15-last.png"
    with pytest.raises(KeyError):
        preview_name(5, "nope")


def test_preview_selection_maps_positions_to_indices():
    assert preview_selection(9, "first") == 0
    assert preview_selection(9, "middle") == 4
    assert preview_selection(9, "last") == 8
    assert preview_selection(15, "middle") == 7
    assert preview_selection(5, "last") == 4


def test_render_preview_is_a_correctly_sized_rgb_frame():
    image = render_preview(9, "middle")
    assert image.size == PREVIEW_SIZE
    assert image.mode == "RGB"
    assert len(image.getcolors(1 << 24)) > 64


def test_render_preview_positions_differ():
    frames = [render_preview(9, position).tobytes() for position in POSITIONS]
    assert len(set(frames)) == 3


def test_render_preview_counts_differ():
    frames = [render_preview(count, "middle").tobytes() for count in PREVIEW_COUNTS]
    assert len(set(frames)) == 3


def test_render_preview_rejects_unknown_position_and_empty_count():
    with pytest.raises(KeyError):
        render_preview(9, "sideways")
    with pytest.raises(ValueError):
        render_preview(0, "first")


def test_write_previews_emits_one_png_per_count_and_position(tmp_path):
    written = write_previews(tmp_path)
    assert len(written) == len(PREVIEW_COUNTS) * len(POSITIONS)
    assert {path.name for path in written} == {
        preview_name(count, position)
        for count in PREVIEW_COUNTS
        for position in POSITIONS
    }
    for path in written:
        assert path.parent == tmp_path
        with Image.open(path) as image:
            assert image.size == PREVIEW_SIZE
            assert image.format == "PNG"
            assert image.mode == "RGB"


def test_write_previews_is_repeatable(tmp_path):
    once = [path.read_bytes() for path in write_previews(tmp_path)]
    twice = [path.read_bytes() for path in write_previews(tmp_path)]
    assert once == twice
