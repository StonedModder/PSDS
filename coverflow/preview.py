"""Preview frames: the reference images the native port is compared against.

Nine frames, one per (count, position) pair: 5, 9 and 15 items at the first,
middle and last selection. Names are stable so a diff run is trivial:

    build/preview/coverflow-05-first.png
    build/preview/coverflow-15-last.png
"""

from pathlib import Path

from PIL import Image

from coverflow.animation import NavState, settle
from coverflow.card import default_title
from coverflow.geometry import SCREEN_H, SCREEN_W
from coverflow.scene import SSAA, render_scene

PREVIEW_SIZE = (SCREEN_W, SCREEN_H)
PREVIEW_COUNTS = (5, 9, 15)
POSITIONS = ("first", "middle", "last")
DEFAULT_DIR = Path("build/preview")

_SLOTS = {name: slot for slot, name in enumerate(POSITIONS)}


def preview_selection(count: int, position: str) -> int:
    """The selection index a named preview shows."""
    _SLOTS[position]  # KeyError for an unknown position, before any work.
    if count < 1:
        raise ValueError("count must be positive")
    if position == "first":
        return 0
    if position == "middle":
        return count // 2
    return count - 1


def preview_name(count: int, position: str) -> str:
    """File name for one preview frame."""
    _SLOTS[position]
    return f"coverflow-{count:02d}-{position}.png"


def preview_titles(count: int) -> list:
    """Deterministic titles for ``count`` items."""
    return [default_title(index) for index in range(count)]


def render_preview(count: int, position: str, *, size: tuple = PREVIEW_SIZE,
                   ss: int = SSAA) -> Image.Image:
    """Render one settled preview frame."""
    selection = preview_selection(count, position)
    state = settle(NavState(count=count, selected=selection, pos=float(selection)),
                   seconds=1.0)
    # Previews clamp rather than wrap, so the first and last frames show the
    # asymmetric fan instead of a ring that looks like every other frame.
    return render_scene(preview_titles(count), state.pos,
                        width=size[0], height=size[1], ss=ss, wrap=False)


def write_previews(out_dir: Path = DEFAULT_DIR, *, ss: int = SSAA) -> tuple:
    """Render every preview frame into ``out_dir``; returns the paths written."""
    target = Path(out_dir)
    target.mkdir(parents=True, exist_ok=True)
    written = []
    for count in PREVIEW_COUNTS:
        for position in POSITIONS:
            path = target / preview_name(count, position)
            render_preview(count, position, ss=ss).save(path, format="PNG", optimize=True)
            written.append(path)
    return tuple(written)


if __name__ == "__main__":
    for written_path in write_previews():
        print(written_path)
