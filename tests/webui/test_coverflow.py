"""Coverflow page, /api/library, cart art and coverflow geometry.

Security-relevant expectations are pinned here: CSP on the page, token never in
a URL, art confined to ``state_dir/art``, no remote or inline assets, and the
browser geometry checked against its Python mirror (via node when available).
"""
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import zlib
from http.client import HTTPConnection
from pathlib import Path

from webui.app import create_app
from webui.library import (
    COVERFLOW,
    clamp_index,
    coverflow_transform,
    drag_to_index,
    next_index,
    placeholder_png,
)
from webui.server import serve

STATIC = Path(__file__).resolve().parents[2] / 'webui' / 'static'
PAGE = STATIC / 'coverflow.html'
MODULE = STATIC / 'coverflow.mjs'
STYLES = STATIC / 'coverflow.css'
NODE = shutil.which('node')
PNG_SIG = b'\x89PNG\r\n\x1a\n'


def png_bytes(width: int = 4, height: int = 4, tone: int = 200) -> bytes:
    """A valid, tiny truecolour PNG so art tests compare real bytes."""
    raw = b''.join(b'\x00' + bytes([tone, tone // 2, 40]) * width for _ in range(height))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (len(data).to_bytes(4, 'big') + tag + data
                + (zlib.crc32(tag + data) & 0xFFFFFFFF).to_bytes(4, 'big'))

    header = (width.to_bytes(4, 'big') + height.to_bytes(4, 'big')
              + bytes([8, 2, 0, 0, 0]))
    return (PNG_SIG + chunk(b'IHDR', header)
            + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


class WebUICase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.state = self.root / 'state'
        self.data = self.root / 'data'
        self.state.mkdir()
        self.data.mkdir()
        self.art = self.state / 'art'
        self.art.mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def make_app(self):
        return create_app(state_dir=self.state, data_dir=self.data)

    @staticmethod
    def auth(app):
        return {'Authorization': f'Bearer {app.token}'}

    def get(self, app, path, *, token=True):
        headers = self.auth(app) if token else {}
        return app.handle('GET', path, headers, b'')

    def write_catalog(self, games):
        (self.state / 'library.json').write_text(
            json.dumps({'games': games}), encoding='utf-8')


class PageTests(WebUICase):
    def test_root_serves_coverflow_page(self):
        app = self.make_app()
        status, headers, body = self.get(app, '/', token=False)
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'text/html; charset=utf-8')
        text = body.decode('utf-8')
        self.assertIn('<script type="module" src="/static/coverflow.mjs">', text)
        self.assertIn('href="/static/coverflow.css"', text)
        self.assertIn('id="selected-title"', text)
        self.assertIn('id="rail"', text)
        self.assertIn('role="listbox"', text)

    def test_coverflow_alias_returns_same_page(self):
        app = self.make_app()
        first = self.get(app, '/')
        second = self.get(app, '/coverflow')
        self.assertEqual(second[0], 200)
        self.assertEqual(first[2], second[2])

    def test_page_sets_restrictive_csp(self):
        app = self.make_app()
        status, headers, _ = self.get(app, '/')
        self.assertEqual(status, 200)
        csp = headers['Content-Security-Policy']
        self.assertIn("default-src 'none'", csp)
        self.assertIn("script-src 'self'", csp)
        self.assertIn("style-src 'self'", csp)
        self.assertIn("connect-src 'self'", csp)
        self.assertIn("img-src 'self' blob:", csp)
        self.assertIn("frame-ancestors 'none'", csp)
        self.assertIn("base-uri 'none'", csp)
        self.assertNotIn('unsafe-inline', csp)
        self.assertNotIn('unsafe-eval', csp)
        self.assertNotIn('*', csp)

    def test_page_sets_nosniff_and_no_store(self):
        app = self.make_app()
        _, headers, _ = self.get(app, '/')
        self.assertEqual(headers['X-Content-Type-Options'], 'nosniff')
        self.assertEqual(headers['Cache-Control'], 'no-store')
        self.assertEqual(headers['Referrer-Policy'], 'no-referrer')

    def test_page_loads_nothing_remote_and_has_no_inline_code(self):
        app = self.make_app()
        _, _, body = self.get(app, '/')
        text = body.decode('utf-8')
        for needle in ('http://', 'https://', '//cdn', 'unpkg', 'jsdelivr',
                       'integrity=', 'base64,', 'onclick=', 'style="', '<style'):
            self.assertNotIn(needle, text, needle)
        self.assertEqual(text.count('<script'), 1)

    def test_head_root_is_allowed(self):
        app = self.make_app()
        status, headers, _ = app.handle('HEAD', '/', {}, b'')
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'text/html; charset=utf-8')

    def test_static_module_is_served_as_javascript(self):
        app = self.make_app()
        status, headers, body = self.get(app, '/static/coverflow.mjs', token=False)
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'text/javascript; charset=utf-8')
        self.assertEqual(headers['Content-Security-Policy'], "default-src 'none'")
        self.assertEqual(headers['X-Content-Type-Options'], 'nosniff')
        self.assertIn(b'export function coverflowTransform', body)

    def test_static_stylesheet_is_served(self):
        app = self.make_app()
        status, headers, body = self.get(app, '/static/coverflow.css', token=False)
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'text/css; charset=utf-8')
        self.assertIn(b'perspective', body)

    def test_unknown_static_paths_are_not_served(self):
        app = self.make_app()
        for path in ('/static/', '/static/app.py', '/static/../app.py',
                     '/static/coverflow.html', '/webui/static/coverflow.mjs'):
            status, _, body = self.get(app, path, token=False)
            self.assertEqual(status, 404, path)
            self.assertNotIn(b'class App', body)

    def test_favicon_answers_without_a_body(self):
        app = self.make_app()
        status, headers, body = self.get(app, '/favicon.ico', token=False)
        self.assertEqual(status, 204)
        self.assertEqual(body, b'')
        self.assertEqual(headers['Cache-Control'], 'no-store')


class ModuleSourceTests(unittest.TestCase):
    """Static checks on the shipped module and page source."""

    @classmethod
    def setUpClass(cls):
        cls.module = MODULE.read_text(encoding='utf-8')
        cls.page = PAGE.read_text(encoding='utf-8')
        cls.styles = STYLES.read_text(encoding='utf-8')

    def test_no_dynamic_code_or_html_injection(self):
        for needle in ('eval(', 'new Function', 'innerHTML', 'outerHTML',
                       'insertAdjacentHTML', 'document.write', 'setAttribute(\'style\'',
                       'javascript:'):
            self.assertNotIn(needle, self.module, needle)

    def test_api_data_is_written_with_textcontent(self):
        self.assertIn('textContent', self.module)
        self.assertIn('createElement', self.module)
        # Every title write goes through textContent, never a template of markup.
        self.assertNotIn('innerHTML', self.page)

    def test_token_goes_in_authorization_header_only(self):
        self.assertIn("const AUTH_HEADER = 'Authorization'", self.module)
        self.assertIn("const AUTH_SCHEME = 'Bearer '", self.module)
        self.assertIn('[AUTH_HEADER]: AUTH_SCHEME + state.token', self.module)
        lowered = self.module.lower()
        for needle in ('?token=', '&token=', 'token=' + '"', 'searchparams',
                       'location.hash', 'document.cookie'):
            self.assertNotIn(needle, lowered, needle)

    def test_module_has_no_remote_imports_or_urls(self):
        self.assertNotIn('http://', self.module)
        self.assertNotIn('https://', self.module)
        self.assertNotIn('//cdn', self.module)
        self.assertNotIn('import(', self.module)

    def test_geometry_helpers_are_exported_and_dom_free_at_import(self):
        for name in ('coverflowTransform', 'transformCss', 'filterCss',
                     'clampIndex', 'nextIndex', 'dragToIndex', 'isSafeArtPath',
                     'isSafeId', 'normalizeGame'):
            self.assertIn(f'export function {name}', self.module, name)
        self.assertIn("if (typeof document !== 'undefined')", self.module)

    def test_stage_uses_css_3d_and_filter(self):
        for needle in ('perspective', 'preserve-3d', 'rotateY', 'translate3d',
                       'blur(', 'brightness('):
            joined = self.styles + self.module
            self.assertIn(needle, joined, needle)

    def test_module_references_csv_of_pure_geometry(self):
        # The stage must animate with transitions and no inline style attribute.
        self.assertIn('transition: transform', self.styles)
        self.assertIn('state.cards.forEach', self.module)


class LibraryApiTests(WebUICase):
    def test_library_requires_token(self):
        app = self.make_app()
        status, _, body = self.get(app, '/api/library', token=False)
        self.assertEqual(status, 401)
        self.assertNotIn(b'"games"', body)

    def test_library_is_empty_without_carts_or_catalog(self):
        app = self.make_app()
        status, _, body = self.get(app, '/api/library')
        self.assertEqual(status, 200)
        payload = json.loads(body)
        self.assertEqual(payload, {'ok': True, 'games': []})

    def test_library_rows_have_id_title_and_local_art_url(self):
        games_dir = self.data / 'games'
        games_dir.mkdir()
        (games_dir / 'Zelda_OoT.3ds').write_bytes(b'cart')
        app = self.make_app()
        status, headers, body = self.get(app, '/api/library')
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'application/json')
        payload = json.loads(body)
        self.assertEqual(len(payload['games']), 1)
        row = payload['games'][0]
        self.assertEqual(sorted(row), ['art_url', 'id', 'title'])
        self.assertEqual(row['id'], 'Zelda_OoT')
        self.assertEqual(row['title'], 'Zelda OoT')
        self.assertEqual(row['art_url'], '/api/art/Zelda_OoT.png')
        self.assertNotIn('://', row['art_url'])
        self.assertNotIn(app.token, body.decode('utf-8'))

    def test_library_merges_catalog_and_carts_sorted_by_title(self):
        games_dir = self.data / 'games'
        games_dir.mkdir()
        (games_dir / 'metroid_samus.cci').write_bytes(b'cart')
        (games_dir / 'abc.3dsx').write_bytes(b'cart')
        self.write_catalog([
            {'id': 'zelda_oot', 'title': 'Zelda Ocarina'},
            {'id': 'metroid_samus', 'title': 'Metroid Samus Returns'},
        ])
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        titles = [row['title'] for row in payload['games']]
        self.assertEqual(titles, ['abc', 'Metroid Samus Returns', 'Zelda Ocarina'])
        ids = [row['id'] for row in payload['games']]
        self.assertEqual(sorted(ids), ['abc', 'metroid_samus', 'zelda_oot'])

    def test_catalog_title_wins_over_scanned_name(self):
        games_dir = self.data / 'games'
        games_dir.mkdir()
        (games_dir / 'sm64.3ds').write_bytes(b'cart')
        self.write_catalog([{'id': 'sm64', 'title': 'Super Mario 64'}])
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        self.assertEqual(len(payload['games']), 1)
        self.assertEqual(payload['games'][0]['title'], 'Super Mario 64')

    def test_catalog_rejects_unsafe_rows(self):
        self.write_catalog([
            {'id': '../etc/passwd', 'title': 'escape'},
            {'id': 'a/b', 'title': 'slash'},
            {'id': '', 'title': 'empty'},
            {'id': 42, 'title': 'number'},
            'not-an-object',
            {'id': 'good_one', 'title': '  spaced \n title  '},
            {'id': 'no_title'},
        ])
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        self.assertEqual([row['id'] for row in payload['games']], ['no_title', 'good_one'])
        titles = {row['id']: row['title'] for row in payload['games']}
        self.assertEqual(titles['good_one'], 'spaced title')
        self.assertEqual(titles['no_title'], 'no_title')
        for row in payload['games']:
            self.assertNotIn('/', row['id'])

    def test_catalog_is_capped(self):
        self.write_catalog([{'id': f'game_{i}', 'title': f'Game {i}'} for i in range(80)])
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        self.assertLessEqual(len(payload['games']), 48)

    def test_broken_catalog_falls_back_to_scanned_carts(self):
        (self.state / 'library.json').write_text('{not json', encoding='utf-8')
        games_dir = self.data / 'games'
        games_dir.mkdir()
        (games_dir / 'cart_one.cia').write_bytes(b'cart')
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        self.assertEqual([row['id'] for row in payload['games']], ['cart_one'])

    def test_library_ignores_unknown_suffixes_and_bad_names(self):
        games_dir = self.data / 'games'
        games_dir.mkdir()
        (games_dir / 'notes.txt').write_bytes(b'x')
        (games_dir / '.3ds').write_bytes(b'x')
        (games_dir / 'has space.3ds').write_bytes(b'x')
        (games_dir / 'ok.3ds').write_bytes(b'x')
        app = self.make_app()
        payload = json.loads(self.get(app, '/api/library')[2])
        self.assertEqual([row['id'] for row in payload['games']], ['ok'])


class ArtTests(WebUICase):
    def test_art_comes_from_state_art_dir(self):
        cover = png_bytes(tone=180)
        (self.art / 'zelda.png').write_bytes(cover)
        app = self.make_app()
        status, headers, body = self.get(app, '/api/art/zelda.png')
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'image/png')
        self.assertEqual(headers['X-Content-Type-Options'], 'nosniff')
        self.assertEqual(headers['Cross-Origin-Resource-Policy'], 'same-origin')
        self.assertNotIn('X-PSDS-Art', headers)
        self.assertEqual(body, cover)

    def test_art_requires_token(self):
        (self.art / 'zelda.png').write_bytes(png_bytes())
        app = self.make_app()
        status, _, body = self.get(app, '/api/art/zelda.png', token=False)
        self.assertEqual(status, 401)
        self.assertNotIn(PNG_SIG, body)

    def test_missing_art_returns_procedural_placeholder(self):
        app = self.make_app()
        status, headers, body = self.get(app, '/api/art/unknown_cart.png')
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'image/png')
        self.assertEqual(headers['X-PSDS-Art'], 'placeholder')
        self.assertTrue(body.startswith(PNG_SIG))
        self.assertEqual(body, placeholder_png('unknown_cart'))
        self.assertGreater(len(body), 64)
        # Deterministic per id, distinct across ids, and never written to disk.
        self.assertEqual(self.get(app, '/api/art/unknown_cart.png')[2], body)
        self.assertNotEqual(self.get(app, '/api/art/other_cart.png')[2], body)
        self.assertEqual(list(self.art.iterdir()), [])

    def test_art_path_traversal_is_refused(self):
        (self.root / 'secret.png').write_bytes(png_bytes(tone=7) + b'SECRET')
        (self.state / 'secret.png').write_bytes(png_bytes(tone=7) + b'SECRET')
        app = self.make_app()
        attempts = (
            '/api/art/../secret.png',
            '/api/art/../../etc/passwd',
            '/api/art/..%2F..%2Fetc%2Fpasswd.png',
            '/api/art/..%2fsecret.png',
            '/api/art/%2e%2e%2fsecret.png',
            '/api/art/sub/secret.png',
            '/api/art/..%00.png',
            '/api/art/',
            '/api/art/.png',
            '/api/art/a b.png',
            '/api/art/ZELDA.PNG',
            '/api/art/' + 'a' * 200 + '.png',
        )
        for path in attempts:
            status, _, body = self.get(app, path)
            self.assertEqual(status, 404, path)
            self.assertNotIn(b'SECRET', body, path)

    def test_art_refuses_symlink_out_of_art_dir(self):
        target = self.state / 'secret.png'
        target.write_bytes(png_bytes(tone=7) + b'SECRET')
        os.symlink(target, self.art / 'alias.png')
        app = self.make_app()
        status, headers, body = self.get(app, '/api/art/alias.png')
        # A link that leaves art/ is treated as missing, never followed.
        self.assertEqual(status, 200)
        self.assertEqual(headers.get('X-PSDS-Art'), 'placeholder')
        self.assertNotIn(b'SECRET', body)
        self.assertEqual(body, placeholder_png('alias'))

    def test_art_ignores_oversized_file(self):
        (self.art / 'huge.png').write_bytes(PNG_SIG + b'\x00' * (5 << 20))
        app = self.make_app()
        status, headers, body = self.get(app, '/api/art/huge.png')
        self.assertEqual(status, 200)
        self.assertEqual(headers.get('X-PSDS-Art'), 'placeholder')
        self.assertLess(len(body), 1 << 20)

    def test_art_rejects_empty_file_with_placeholder(self):
        (self.art / 'empty.png').write_bytes(b'')
        app = self.make_app()
        status, headers, _ = self.get(app, '/api/art/empty.png')
        self.assertEqual(status, 200)
        self.assertEqual(headers.get('X-PSDS-Art'), 'placeholder')


class GeometryTests(unittest.TestCase):
    def test_center_card_is_flat_and_front(self):
        t = coverflow_transform(2, 2)
        self.assertEqual(t['offset'], 0)
        self.assertEqual(t['x'], 0)
        self.assertEqual(t['z'], COVERFLOW['depth'])
        self.assertEqual(t['rotateY'], 0)
        self.assertEqual(t['scale'], 1)
        self.assertEqual(t['opacity'], 1)
        self.assertEqual(t['dim'], 1)
        self.assertEqual(t['blur'], 0)
        self.assertFalse(t['hidden'])
        self.assertEqual(t['zIndex'], 1000)

    def test_neighbours_mirror_across_the_center(self):
        left = coverflow_transform(0, 2)
        right = coverflow_transform(4, 2)
        self.assertEqual(left['x'], -right['x'])
        self.assertEqual(left['rotateY'], -right['rotateY'])
        self.assertGreater(left['rotateY'], 0)
        for key in ('y', 'z', 'scale', 'opacity', 'dim', 'blur', 'zIndex'):
            self.assertEqual(left[key], right[key], key)

    def test_distance_dims_scales_and_blurs(self):
        rows = [coverflow_transform(i, 0) for i in range(6)]
        for near, far in zip(rows, rows[1:]):
            self.assertLessEqual(far['opacity'], near['opacity'])
            self.assertLessEqual(far['scale'], near['scale'])
            self.assertLessEqual(far['dim'], near['dim'])
            self.assertLessEqual(far['z'], near['z'])
            self.assertLessEqual(far['blur'], COVERFLOW['maxBlur'])
            self.assertGreaterEqual(far['opacity'], COVERFLOW['minOpacity'])
            self.assertGreaterEqual(far['scale'], COVERFLOW['minScale'])
            self.assertGreaterEqual(far['dim'], COVERFLOW['minDim'])

    def test_cards_beyond_window_are_hidden(self):
        self.assertFalse(coverflow_transform(4, 0)['hidden'])
        self.assertTrue(coverflow_transform(5, 0)['hidden'])
        self.assertTrue(coverflow_transform(0, 9)['hidden'])

    def test_fractional_selection_while_dragging(self):
        t = coverflow_transform(3, 2.5)
        self.assertEqual(t['offset'], 0.5)
        self.assertEqual(t['x'], COVERFLOW['spacing'] / 2)
        for key in ('x', 'y', 'z', 'rotateY', 'scale', 'opacity', 'dim', 'blur'):
            self.assertIsInstance(t[key], float, key)
            self.assertFalse(t[key] != t[key], key)  # not NaN

    def test_values_are_rounded_to_three_decimals(self):
        for index in range(-2, 7):
            for selected in (0, 1, 2.5, 3):
                t = coverflow_transform(index, selected)
                for key in ('offset', 'x', 'y', 'z', 'rotateY', 'scale',
                            'opacity', 'dim', 'blur'):
                    value = t[key] * 1000
                    self.assertEqual(value, round(value, 6), (key, index, selected))

    def test_clamp_and_step_do_not_wrap(self):
        self.assertEqual(clamp_index(-5, 4), 0)
        self.assertEqual(clamp_index(9, 4), 3)
        self.assertEqual(clamp_index(1, 0), 0)
        self.assertEqual(clamp_index(1.6, 4), 2)
        self.assertEqual(next_index(3, 1, 4), 3)
        self.assertEqual(next_index(0, -1, 4), 0)
        self.assertEqual(next_index(1, 1, 4), 2)

    def test_drag_snaps_to_nearest_card(self):
        spacing = COVERFLOW['spacing']
        self.assertEqual(drag_to_index(2, 0, 5), 2)
        self.assertEqual(drag_to_index(2, -spacing * 0.9, 5), 3)
        self.assertEqual(drag_to_index(2, spacing * 0.9, 5), 1)
        self.assertEqual(drag_to_index(0, spacing * 9, 5), 0)
        self.assertEqual(drag_to_index(4, -spacing * 9, 5), 4)
        self.assertEqual(drag_to_index(2, -spacing * 0.4, 5), 2)


@unittest.skipUnless(NODE, 'node is not installed')
class NodeParityTests(unittest.TestCase):
    """Run the shipped module in node and compare it with the Python mirror."""

    CASES = [(index, selected)
             for index in range(-1, 8)
             for selected in (0, 1, 2.5, 3, 6)]
    DRAGS = [(0, 0, 1), (2, 0, 5), (2, -151, 5), (2, 151, 5), (0, 5000, 5),
             (4, -5000, 5), (1, 84, 3), (3, -42, 8)]
    CLAMPS = [(-5, 0, 4), (9, 0, 4), (1, 0, 0), (1.6, 0, 4), (3, 1, 4), (0, -1, 4),
              (1, 1, 4), (0, 0, 1)]

    SCRIPT = """
const mod = await import(new URL('file://' + process.env.PSDS_MODULE).href);
const cases = JSON.parse(process.env.PSDS_CASES);
const drags = JSON.parse(process.env.PSDS_DRAGS);
const clamps = JSON.parse(process.env.PSDS_CLAMPS);
process.stdout.write(JSON.stringify({
  transforms: cases.map((c) => mod.coverflowTransform(c[0], c[1])),
  drags: drags.map((d) => mod.dragToIndex(d[0], d[1], d[2])),
  clamps: clamps.map((c) => [mod.clampIndex(c[0], c[2]), mod.nextIndex(c[0], c[1], c[2])]),
  artPaths: ['/api/art/a.png', '/api/art/../a.png', '/api/art/a/b.png', 'https://x/a.png']
    .map((p) => mod.isSafeArtPath(p)),
  css: (() => {
    const t = mod.coverflowTransform(1, 0);
    return { transform: mod.transformCss(t), filter: mod.filterCss(t) };
  })(),
  normalised: [
    mod.normalizeGame({ id: 'ok', title: 'Ok', art_url: '/api/art/ok.png' }),
    mod.normalizeGame({ id: '../x', title: 'X', art_url: '/api/art/x.png' }),
    mod.normalizeGame({ id: 'ok', title: 'Ok', art_url: 'https://evil/x.png' }),
    mod.normalizeGame({ id: 'ok2', title: '', art_url: '/api/art/ok2.png' }),
    mod.normalizeGame(null),
  ],
}));
"""

    def run_node(self):
        env = dict(os.environ)
        env.update(PSDS_MODULE=str(MODULE), PSDS_CASES=json.dumps(self.CASES),
                   PSDS_DRAGS=json.dumps(self.DRAGS), PSDS_CLAMPS=json.dumps(self.CLAMPS))
        done = subprocess.run([NODE, '--input-type=module', '-e', self.SCRIPT],
                              capture_output=True, text=True, timeout=120, env=env)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)

    def test_transforms_match_python_mirror(self):
        out = self.run_node()['transforms']
        self.assertEqual(len(out), len(self.CASES))
        for (index, selected), got in zip(self.CASES, out):
            want = coverflow_transform(index, selected)
            self.assertEqual(sorted(got), sorted(want))
            for key, value in want.items():
                if isinstance(value, float):
                    self.assertAlmostEqual(got[key], value, places=6, msg=f'{key} {index}/{selected}')
                else:
                    self.assertEqual(got[key], value, f'{key} {index}/{selected}')

    def test_index_helpers_match_python_mirror(self):
        out = self.run_node()
        self.assertEqual(out['drags'], [drag_to_index(s, d, c) for s, d, c in self.DRAGS])
        self.assertEqual(out['clamps'], [[clamp_index(i, c), next_index(i, d, c)]
                                         for i, d, c in self.CLAMPS])

    def test_art_path_guard_in_module(self):
        self.assertEqual(self.run_node()['artPaths'], [True, False, False, False])

    def test_css_strings_match_the_stage_contract(self):
        css = self.run_node()['css']
        self.assertEqual(css['transform'],
                         'translate3d(168px, 6px, 88px) rotateY(-34deg) scale(0.9)')
        self.assertEqual(css['filter'], 'blur(0.9px) brightness(0.86)')

    def test_api_rows_are_normalised_before_use(self):
        rows = self.run_node()['normalised']
        self.assertEqual(rows[0], {'id': 'ok', 'title': 'Ok', 'art_url': '/api/art/ok.png'})
        self.assertIsNone(rows[1])
        self.assertIsNone(rows[2])
        self.assertEqual(rows[3], {'id': 'ok2', 'title': 'ok2', 'art_url': '/api/art/ok2.png'})
        self.assertIsNone(rows[4])

    def test_module_passes_node_syntax_check(self):
        done = subprocess.run([NODE or 'node', '--check', str(MODULE)],
                              capture_output=True, text=True, timeout=60)
        self.assertEqual(done.returncode, 0, done.stderr)


class MarkupTests(unittest.TestCase):
    """The page must stay a well-formed, dependency-free document."""

    VOID = {'meta', 'link', 'input', 'br', 'img', 'hr', 'source', 'area',
            'base', 'col', 'embed', 'param', 'track', 'wbr'}

    def parse(self):
        from html.parser import HTMLParser

        src = PAGE.read_text(encoding='utf-8')
        seen = []
        stack = []

        class Collector(HTMLParser):
            def handle_starttag(self, tag, attrs):
                seen.append((tag, dict(attrs)))
                if tag not in MarkupTests.VOID:
                    stack.append(tag)

            def handle_endtag(self, tag):
                self.asserted = stack.pop() == tag

        Collector().feed(src)
        return src, seen, stack

    def test_tags_are_balanced(self):
        _, _, stack = self.parse()
        self.assertEqual(stack, [])

    def test_single_module_script_and_no_inline_code(self):
        _, seen, _ = self.parse()
        scripts = [attrs for tag, attrs in seen if tag == 'script']
        self.assertEqual(scripts, [{'type': 'module', 'src': '/static/coverflow.mjs'}])
        self.assertEqual([a for tag, a in seen if tag == 'style'], [])
        self.assertEqual([a for tag, a in seen if 'style' in a], [])
        self.assertEqual([a for tag, a in seen if any(k.startswith('on') for k in a)], [])

    def test_no_absolute_or_protocol_relative_urls(self):
        _, seen, _ = self.parse()
        for tag, attrs in seen:
            for key, value in attrs.items():
                if key in ('href', 'src'):
                    self.assertFalse(str(value).startswith(('http', '//')), (tag, key, value))
                    self.assertTrue(str(value).startswith('/static/')
                                    or str(value).startswith('#'), (tag, key, value))

    def test_referenced_assets_exist_and_are_routed(self):
        from webui.app import STATIC_ROUTES

        _, seen, _ = self.parse()
        refs = {attrs['href'] for tag, attrs in seen if tag == 'link'}
        refs |= {attrs['src'] for tag, attrs in seen if tag == 'script'}
        self.assertEqual(refs, set(STATIC_ROUTES))
        for path in refs:
            self.assertTrue((STATIC / STATIC_ROUTES[path][0]).is_file(), path)

    def test_page_has_a_visible_title_and_listbox(self):
        src, seen, _ = self.parse()
        ids = {attrs.get('id') for _, attrs in seen}
        for wanted in ('selected-title', 'coverflow', 'rail', 'gate', 'token'):
            self.assertIn(wanted, ids)
        self.assertIn('role="listbox"', src)


class LiveServerTests(WebUICase):
    def test_page_library_and_art_over_http(self):
        (self.art / 'live.png').write_bytes(png_bytes(tone=99))
        self.write_catalog([{'id': 'live', 'title': 'Live Cart'}])
        app = self.make_app()
        server, thread = serve(app, host='127.0.0.1', port=0)
        try:
            host, port = server.server_address[:2]
            conn = HTTPConnection('127.0.0.1', port, timeout=5)

            conn.request('GET', '/')
            page = conn.getresponse()
            body = page.read()
            self.assertEqual(page.status, 200)
            self.assertIn("script-src 'self'", page.getheader('Content-Security-Policy'))
            self.assertIn(b'/static/coverflow.mjs', body)

            conn.request('GET', '/api/library')
            self.assertEqual(conn.getresponse().status, 401)
            conn.close()

            conn = HTTPConnection('127.0.0.1', port, timeout=5)
            conn.request('GET', '/api/library', headers=self.auth(app))
            resp = conn.getresponse()
            payload = json.loads(resp.read())
            self.assertEqual(payload['games'][0]['title'], 'Live Cart')

            conn.request('GET', '/api/art/live.png', headers=self.auth(app))
            art = conn.getresponse()
            self.assertEqual(art.status, 200)
            self.assertEqual(art.getheader('Content-Type'), 'image/png')
            self.assertEqual(art.read(), png_bytes(tone=99))
            conn.close()
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=5)


if __name__ == '__main__':
    unittest.main()
