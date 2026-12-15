"""Game library catalog, cart art and coverflow geometry.

Covers are served from ``state_dir/art/<id>.png`` only. A missing cover gets a
deterministic procedural PNG, so the page never shows a broken card; nothing is
fetched from the network and no image is inlined as base64.

``coverflow_transform`` is the Python mirror of ``static/coverflow.mjs``; both
files carry the same ``COVERFLOW`` keys and return the same fields, so the
browser geometry is testable from pytest.
"""
from __future__ import annotations

import hashlib
import json
import math
import re
import struct
import zlib
from pathlib import Path

# Game ids double as file names, so this pattern is the traversal guard.
ID_PATTERN = r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}'
_ART_URL = '/api/art/{}.png'
_ID = re.compile(ID_PATTERN)
_TITLE_LIMIT = 72
_GAME_SUFFIXES = ('.3ds', '.cci', '.cxi', '.cia', '.3dsx')

MAX_LIBRARY_GAMES = 48
MAX_CATALOG_BYTES = 1 << 20
MAX_ART_BYTES = 4 << 20


# Keep in sync with COVERFLOW in static/coverflow.mjs (same keys, same values).
COVERFLOW = {
    'spacing': 168,
    'depth': 150,
    'depthStep': 62,
    'minDepth': -140,
    'angleStep': 34,
    'maxAngle': 52,
    'lift': 6,
    'scaleStep': 0.1,
    'minScale': 0.72,
    'fadeStep': 0.18,
    'minOpacity': 0.18,
    'dimStep': 0.14,
    'minDim': 0.35,
    'blurStep': 0.9,
    'maxBlur': 3.6,
    'visible': 4,
}


def _round3(value: float) -> float:
    """Match ``Math.round(value * 1000) / 1000`` (half rounds up)."""
    return math.floor(value * 1000.0 + 0.5) / 1000.0


def coverflow_transform(index: float, selected: float, params: dict | None = None) -> dict:
    """Geometry for one card: index -> transform values for the CSS 3D stage.

    ``selected`` may be fractional while dragging; the caller snaps it to an
    integer on pointer release.
    """
    p = COVERFLOW if params is None else params
    offset = float(index) - float(selected)
    steps = abs(offset)
    if offset > 0:
        direction = 1.0
    elif offset < 0:
        direction = -1.0
    else:
        direction = 0.0
    return {
        'index': index,
        'offset': _round3(offset),
        'x': _round3(offset * p['spacing']),
        'y': _round3(steps * p['lift']),
        'z': _round3(max(p['minDepth'], p['depth'] - steps * p['depthStep'])),
        'rotateY': _round3(min(p['maxAngle'], steps * p['angleStep']) * -direction),
        'scale': _round3(max(p['minScale'], 1.0 - steps * p['scaleStep'])),
        'opacity': _round3(max(p['minOpacity'], 1.0 - steps * p['fadeStep'])),
        'dim': _round3(max(p['minDim'], 1.0 - steps * p['dimStep'])),
        'blur': _round3(min(p['maxBlur'], steps * p['blurStep'])),
        'hidden': steps > p['visible'],
        'zIndex': int(math.floor(1000.0 - steps * 10.0 + 0.5)),
    }


def _js_round(value: float) -> int:
    """Match ``Math.round``: halves round up, including negative values."""
    return int(math.floor(value + 0.5))


def clamp_index(index, count) -> int:
    """Mirror of clampIndex in static/coverflow.mjs."""
    try:
        total = float(count)
    except (TypeError, ValueError):
        return 0
    if math.isnan(total) or math.isinf(total) or total <= 0:
        return 0
    try:
        value = float(index)
    except (TypeError, ValueError):
        return 0
    if math.isnan(value) or math.isinf(value):
        return 0
    return max(0, min(int(math.floor(total)) - 1, _js_round(value)))


def next_index(index, delta, count) -> int:
    """Mirror of nextIndex: step by one card, clamped, never wrapping."""
    try:
        step = float(delta or 0)
    except (TypeError, ValueError):
        step = 0.0
    if math.isnan(step) or math.isinf(step):
        step = 0.0
    return clamp_index(clamp_index(index, count) + step, count)


def drag_to_index(start_index, dx, count, params: dict | None = None) -> int:
    """Mirror of dragToIndex: pointer travel in px -> snapped card index."""
    p = COVERFLOW if params is None else params
    try:
        moved = float(dx) / float(p['spacing'])
    except (TypeError, ValueError, ZeroDivisionError):
        return clamp_index(start_index, count)
    if math.isnan(moved) or math.isinf(moved):
        return clamp_index(start_index, count)
    try:
        start = float(start_index)
    except (TypeError, ValueError):
        start = 0.0
    if math.isnan(start) or math.isinf(start):
        start = 0.0
    return clamp_index(start - moved, count)


def is_valid_id(game_id) -> bool:
    return isinstance(game_id, str) and _ID.fullmatch(game_id) is not None


def art_url(game_id: str) -> str:
    return _ART_URL.format(game_id)


def _clean_title(value, fallback: str) -> str:
    if not isinstance(value, str):
        return fallback
    text = ''.join(ch for ch in ' '.join(value.split()) if ch.isprintable())
    return (text or fallback)[:_TITLE_LIMIT]


def _prettify(stem: str) -> str:
    return _clean_title(stem.replace('_', ' ').replace('-', ' '), stem)


class Library:
    """Read-only game catalog: explicit list first, then committed carts."""

    def __init__(self, state_dir: Path, data_dir: Path):
        self.state_dir = Path(state_dir)
        self.data_dir = Path(data_dir)
        self.art_dir = self.state_dir / 'art'
        self.catalog_path = self.state_dir / 'library.json'
        self.games_dir = self.data_dir / 'games'
        try:
            # Keep the drop point for operator-supplied covers discoverable.
            self.art_dir.mkdir(parents=True, exist_ok=True)
        except OSError:
            pass

    # -- catalog ---------------------------------------------------------
    def games(self) -> list[dict]:
        entries: dict[str, dict] = {}
        for entry in self._catalog():
            entries.setdefault(entry['id'], entry)
        for entry in self._scanned():
            entries.setdefault(entry['id'], entry)
        ordered = sorted(entries.values(), key=lambda e: (e['title'].casefold(), e['id']))
        return ordered[:MAX_LIBRARY_GAMES]

    def _entry(self, game_id: str, title: str) -> dict:
        return {'id': game_id, 'title': title, 'art_url': art_url(game_id)}

    def _catalog(self) -> list[dict]:
        try:
            if self.catalog_path.stat().st_size > MAX_CATALOG_BYTES:
                return []
            raw = self.catalog_path.read_text(encoding='utf-8')
        except (OSError, UnicodeDecodeError):
            return []
        try:
            data = json.loads(raw)
        except json.JSONDecodeError:
            return []
        items = data.get('games') if isinstance(data, dict) else data
        if not isinstance(items, list):
            return []
        out = []
        for item in items[:MAX_LIBRARY_GAMES]:
            if not isinstance(item, dict):
                continue
            game_id = item.get('id')
            if not is_valid_id(game_id) or game_id in {e['id'] for e in out}:
                continue
            out.append(self._entry(game_id, _clean_title(item.get('title'), game_id)))
        return out

    def _scanned(self) -> list[dict]:
        try:
            names = sorted(self.games_dir.iterdir())
        except OSError:
            return []
        out = []
        for path in names:
            if not path.is_file() or path.suffix.lower() not in _GAME_SUFFIXES:
                continue
            if not is_valid_id(path.stem):
                continue
            out.append(self._entry(path.stem, _prettify(path.stem)))
            if len(out) >= MAX_LIBRARY_GAMES:
                break
        return out

    # -- art -------------------------------------------------------------
    def art(self, game_id) -> tuple[int, bytes, bool]:
        """Return ``(status, png_bytes, is_placeholder)`` for one game id."""
        if not is_valid_id(game_id):
            return 404, b'', False
        path = self._art_path(game_id)
        if path is not None:
            try:
                data = path.read_bytes()
            except OSError:
                data = b''
            if data:
                return 200, data, False
        return 200, placeholder_png(game_id), True

    def _art_path(self, game_id: str) -> Path | None:
        try:
            root = self.art_dir.resolve()
        except OSError:
            return None
        candidate = self.art_dir / f'{game_id}.png'
        if candidate.suffix != '.png':
            return None
        try:
            # resolve() follows symlinks, so a link pointing outside art/ is refused.
            resolved = candidate.resolve()
            size = resolved.stat().st_size
        except OSError:
            return None
        if resolved.parent != root or not resolved.is_file():
            return None
        if size < 8 or size > MAX_ART_BYTES:
            return None
        return resolved


def _png(width: int, height: int, rows: list[bytes]) -> bytes:
    raw = b''.join(b'\x00' + row for row in rows)

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack('>I', len(data)) + tag + data
                + struct.pack('>I', zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr)
            + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def placeholder_png(game_id: str, width: int = 96, height: int = 128) -> bytes:
    """Neutral cover stand-in: deterministic per id, no network, no base64."""
    seed = hashlib.sha256(str(game_id).encode('utf-8', 'replace')).digest()
    top = 26 + seed[0] % 20
    bottom = top + 26 + seed[1] % 12
    band_at = 0.34 + (seed[2] % 12) / 100.0
    rows = []
    for y in range(height):
        t = y / max(1, height - 1)
        value = round(top + (bottom - top) * t)
        if abs(t - band_at) < 0.05:
            value = min(255, value + 8)
        rows.append(bytes([value, value, min(255, value + 5)]) * width)
    # A short bar strip from the id hash keeps two covers from looking identical.
    strip_top = height - 18
    for i, y in enumerate(range(strip_top, height - 6)):
        tone = 40 + seed[(i + 3) % len(seed)] % 120
        row = bytearray()
        for x in range(width):
            if 8 <= x < width - 8 and (x // 6 + seed[(x + 7) % len(seed)]) % 3 == 0:
                row += bytes([tone, tone, min(255, tone + 6)])
            else:
                base = rows[y][0]
                row += bytes([base, base, base])
        rows[y] = bytes(row)
    return _png(width, height, rows)
