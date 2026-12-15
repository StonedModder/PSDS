"""PSDS web UI application: routes, auth gate, JSON helpers."""
from __future__ import annotations

import json
from pathlib import Path
from typing import Callable
from urllib.parse import parse_qs

from .auth import Auth
from .console import ConsoleError, ConsoleProxy, answer_header
from .jobs import JobManager
from .library import Library
from .limits import DEFAULT_HOST, MAX_LOG_LINES
from .logs import LogRing
from .pads import PadRegistry
from .router import Router
from .upload import UploadStore, parse_json_body
from tools.compat_report import CompatError, render_report

# The coverflow page loads only its own files: no CDN, no inline script or style.
CSP_PAGE = ("default-src 'none'; script-src 'self'; style-src 'self'; "
            "img-src 'self' blob:; connect-src 'self'; base-uri 'none'; "
            "form-action 'none'; frame-ancestors 'none'")
CSP_ASSET = "default-src 'none'"

STATIC_DIR = Path(__file__).resolve().parent / 'static'

# Exact route -> (file on disk, content type). No directory serving.
STATIC_ROUTES = {
    '/static/coverflow.css': ('coverflow.css', 'text/css; charset=utf-8'),
    '/static/coverflow.mjs': ('coverflow.mjs', 'text/javascript; charset=utf-8'),
}



def _json(response: dict, status: int, payload: dict, extra_headers: dict | None = None):
    body = json.dumps(payload, separators=(',', ':'), sort_keys=True).encode('utf-8')
    headers = {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}
    if extra_headers:
        headers.update(extra_headers)
    response.update(status=status, headers=headers, body=body)


class App:
    def __init__(self, state_dir: Path, data_dir: Path, log: Callable[[str], None] | None = None,
                 host: str = DEFAULT_HOST, console: ConsoleProxy | None = None,
                 pad_transport=None):
        self.state_dir = Path(state_dir)
        self.data_dir = Path(data_dir)
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self._external_log = log
        self.host = host
        self.auth = Auth(self.state_dir)
        self.token = self.auth.token
        self.logs = LogRing()
        self.uploads = UploadStore(self.data_dir)
        self.jobs = JobManager(self.data_dir)
        self.pads = PadRegistry(self.state_dir, transport=pad_transport)
        self.console = console or ConsoleProxy()
        self.library = Library(self.state_dir, self.data_dir)
        self.router = Router()
        self._register()
        self.record_log('webui ready')

    def record_log(self, line: str):
        self.logs.append(line)
        if self._external_log:
            self._external_log(line)

    def log(self, line: str):
        self.record_log(line)

    def _register(self):
        self.router.get('/api/status', self._status)
        self.router.get('/api/logs', self._logs)
        self.router.post('/api/upload/ticket', self._upload_ticket)
        self.router.prefix('PUT', '/api/upload/', self._upload_put)
        self.router.prefix('POST', '/api/upload/', self._upload_post)
        self.router.post('/api/jobs', self._jobs_create)
        self.router.prefix('GET', '/api/jobs/', self._jobs_get)
        self.router.prefix('POST', '/api/jobs/', self._jobs_post)
        # Compatibility reporting: per-game results -> wiki-worded tables.
        self.router.post('/api/compat/report', self._compat_report)
        self.router.get('/api/pads', self._pads_list)
        self.router.post('/api/pads/pair/start', self._pads_start)
        self.router.post('/api/pads/pair/confirm', self._pads_confirm)
        self.router.prefix('DELETE', '/api/pads/', self._pads_delete)
        # Console proxy: the ps5devloop payload text protocol over argv-only calls.
        self.router.get('/api/console', self._console_status)
        self.router.post('/api/console/launch', self._console_launch)
        self.router.post('/api/console/kill', self._console_kill)
        self.router.post('/api/console/fixmode', self._console_fixmode)
        self.router.post('/api/console/grab', self._console_grab)
        # Coverflow library surface.
        self.router.get('/', self._coverflow_page)
        self.router.get('/coverflow', self._coverflow_page)
        for route in STATIC_ROUTES:
            self.router.get(route, self._static(route))
        self.router.get('/api/library', self._library)
        self.router.prefix('GET', '/api/art/', self._art)
        # Browsers ask for this unprompted; answer quietly instead of logging a 404.
        self.router.get('/favicon.ico', self._favicon)

    def handle(self, method: str, path: str, headers: dict, body: bytes,
               client: str = '127.0.0.1') -> tuple[int, dict, bytes]:
        folded = {str(k).lower(): v for k, v in headers.items()}
        request = {
            'method': method.upper(),
            'path': path.split('?', 1)[0],
            'query': path.split('?', 1)[1] if '?' in path else '',
            'headers': folded,
            'body': body or b'',
            'client': client,
        }
        response: dict = {
            'status': 500,
            'headers': {'Content-Type': 'text/plain; charset=utf-8'},
            'body': b'Internal error\n',
        }
        path_only = request['path']
        if path_only.startswith('/api/'):
            if not self.auth.check(folded.get('authorization')):
                self.record_log(f'auth fail method={method} path={path_only} client={client}')
                response.update(status=401, headers={'Content-Type': 'application/json',
                                                     'Cache-Control': 'no-store'},
                                body=b'{"ok":false,"error":"unauthorized"}')
                return response['status'], response['headers'], response['body']
        self.router.handle(request['method'], path_only, request, response)
        self.record_log(f'{method.upper()} {path_only} -> {response["status"]}')
        return response['status'], response['headers'], response['body']

    # -- coverflow library surface ---------------------------------------
    def _coverflow_page(self, request: dict, _rest: str, response: dict):
        self._send_static(response, 'coverflow.html', 'text/html; charset=utf-8', CSP_PAGE)

    def _static(self, route: str):
        filename, content_type = STATIC_ROUTES[route]

        def handler(request: dict, _rest: str, response: dict):
            self._send_static(response, filename, content_type, CSP_ASSET)

        return handler

    def _send_static(self, response: dict, filename: str, content_type: str, csp: str):
        path = STATIC_DIR / filename
        try:
            body = path.read_bytes()
        except OSError:
            self.record_log(f'static missing {filename}')
            response.update(status=404, headers={'Content-Type': 'text/plain; charset=utf-8',
                                                 'Cache-Control': 'no-store'},
                            body=b'Not found\n')
            return
        response.update(status=200, headers={
            'Content-Type': content_type,
            'Cache-Control': 'no-store',
            'Content-Security-Policy': csp,
            'X-Content-Type-Options': 'nosniff',
            'Referrer-Policy': 'no-referrer',
        }, body=body)

    def _library(self, request: dict, _rest: str, response: dict):
        _json(response, 200, {'ok': True, 'games': self.library.games()})

    def _favicon(self, request: dict, _rest: str, response: dict):
        response.update(status=204, headers={'Cache-Control': 'no-store'}, body=b'')

    def _art(self, request: dict, rest: str, response: dict):
        name = rest.strip('/')
        if name.endswith('.png'):
            name = name[:-4]
        status, body, placeholder = self.library.art(name)
        if status != 200:
            _json(response, 404, {'ok': False, 'error': 'unknown art'})
            return
        headers = {
            'Content-Type': 'image/png',
            'Cache-Control': 'no-store',
            'Content-Security-Policy': CSP_ASSET,
            'X-Content-Type-Options': 'nosniff',
            'Cross-Origin-Resource-Policy': 'same-origin',
        }
        if placeholder:
            headers['X-PSDS-Art'] = 'placeholder'
        response.update(status=200, headers=headers, body=body)

    def _status(self, request: dict, _rest: str, response: dict):
        _json(response, 200, {
            'ok': True,
            'app': 'psds',
            'host': self.host,
            'jobs': self.jobs.count(),
            'pads': self.pads.count(),
            'uploads': self.uploads.open_count(),
        })

    def _logs(self, request: dict, _rest: str, response: dict):
        qs = parse_qs(request['query'], keep_blank_values=False)
        raw = (qs.get('tail') or ['100'])[0]
        try:
            n = int(raw)
        except ValueError:
            _json(response, 400, {'ok': False, 'error': 'invalid'})
            return
        if n < 1 or n > MAX_LOG_LINES:
            _json(response, 400, {'ok': False, 'error': 'invalid'})
            return
        lines, total = self.logs.tail(n)
        _json(response, 200, {'ok': True, 'lines': lines, 'total': total})

    def _upload_ticket(self, request: dict, _rest: str, response: dict):
        data = parse_json_body(request['body'])
        if data is None:
            _json(response, 400, {'ok': False, 'error': 'invalid'})
            return
        status, payload = self.uploads.create(
            data.get('alias'), data.get('suffix'), data.get('size'))
        _json(response, status, payload)

    def _upload_put(self, request: dict, rest: str, response: dict):
        ticket_id = rest.strip('/')
        if not ticket_id or '/' in ticket_id:
            _json(response, 404, {'ok': False, 'error': 'unknown ticket'})
            return
        status, payload = self.uploads.write(ticket_id, request['body'])
        _json(response, status, payload)

    def _upload_post(self, request: dict, rest: str, response: dict):
        parts = [p for p in rest.split('/') if p]
        if len(parts) == 2 and parts[1] == 'commit':
            status, payload = self.uploads.commit(parts[0])
            _json(response, status, payload)
            return
        _json(response, 404, {'ok': False, 'error': 'not found'})

    def _jobs_create(self, request: dict, _rest: str, response: dict):
        data = parse_json_body(request['body']) or {}
        status, payload = self.jobs.start(data.get('alias'), root=data.get('root'))
        _json(response, status, payload)

    def _compat_report(self, request: dict, _rest: str, response: dict):
        data = parse_json_body(request['body'])
        if not isinstance(data, dict) or not isinstance(data.get('records'), list):
            _json(response, 400, {'ok': False, 'error': 'invalid'})
            return
        try:
            table = render_report(data['records'])
        except CompatError as exc:
            _json(response, 400, {'ok': False, 'error': str(exc)})
            return
        _json(response, 200, {'ok': True, 'table': table})

    def _jobs_get(self, request: dict, rest: str, response: dict):
        parts = [p for p in rest.split('/') if p]
        if len(parts) == 1:
            status, payload = self.jobs.get(parts[0])
            _json(response, status, payload)
            return
        if len(parts) == 2 and parts[1] == 'log':
            qs = parse_qs(request['query'], keep_blank_values=False)
            raw = (qs.get('offset') or ['0'])[0]
            try:
                offset = int(raw)
            except ValueError:
                _json(response, 400, {'ok': False, 'error': 'invalid'})
                return
            status, payload = self.jobs.log(parts[0], offset)
            _json(response, status, payload)
            return
        _json(response, 404, {'ok': False, 'error': 'not found'})

    def _jobs_post(self, request: dict, rest: str, response: dict):
        parts = [p for p in rest.split('/') if p]
        if len(parts) == 2 and parts[1] == 'cancel':
            status, payload = self.jobs.cancel(parts[0])
            _json(response, status, payload)
            return
        if len(parts) == 2 and parts[1] == 'cleanup':
            status, payload = self.jobs.cleanup(parts[0])
            _json(response, status, payload)
            return
        _json(response, 404, {'ok': False, 'error': 'not found'})

    def _pads_list(self, request: dict, _rest: str, response: dict):
        status, payload = self.pads.list()
        _json(response, status, payload)

    def _pads_start(self, request: dict, _rest: str, response: dict):
        status, payload = self.pads.start()
        _json(response, status, payload)

    def _pads_confirm(self, request: dict, _rest: str, response: dict):
        data = parse_json_body(request['body']) or {}
        status, payload = self.pads.confirm(data.get('code'), data.get('name'))
        _json(response, status, payload)

    def _pads_delete(self, request: dict, rest: str, response: dict):
        pad_id = rest.strip('/')
        if not pad_id or '/' in pad_id:
            _json(response, 404, {'ok': False, 'error': 'unknown pad'})
            return
        status, payload = self.pads.remove(pad_id)
        _json(response, status, payload)

    # -- console proxy ----------------------------------------------------
    def _console_body(self, request: dict, response: dict, fields: set) -> dict | None:
        data = parse_json_body(request['body']) or {}
        if not isinstance(data, dict) or set(data) != fields:
            _json(response, 400, {'ok': False, 'error': 'invalid'})
            return None
        return data

    def _console_run(self, response: dict, call, *args):
        try:
            result = call(*args)
        except ValueError as exc:
            _json(response, 400, {'ok': False, 'error': str(exc)})
            return None
        except ConsoleError as exc:
            self.record_log(f'console error: {exc} answer={answer_header(exc.answer)}')
            _json(response, 502, {'ok': False, 'error': str(exc),
                                  'answer': answer_header(exc.answer), 'argv': exc.argv})
            return None
        return result

    def _console_status(self, request: dict, _rest: str, response: dict):
        result = self._console_run(response, self.console.status)
        if result is not None:
            _json(response, 200, result)

    def _console_launch(self, request: dict, _rest: str, response: dict):
        data = self._console_body(request, response, {'title_id'})
        if data is None:
            return
        result = self._console_run(response, self.console.launch, data['title_id'])
        if result is not None:
            _json(response, 200, result)

    def _console_kill(self, request: dict, _rest: str, response: dict):
        if self._console_body(request, response, set()) is None:
            return
        result = self._console_run(response, self.console.kill)
        if result is not None:
            _json(response, 200, result)

    def _console_fixmode(self, request: dict, _rest: str, response: dict):
        data = self._console_body(request, response, {'title_id'})
        if data is None:
            return
        result = self._console_run(response, self.console.fixmode, data['title_id'])
        if result is not None:
            _json(response, 200, result)

    def _console_grab(self, request: dict, _rest: str, response: dict):
        data = self._console_body(request, response, {'request', 'folder'})
        if data is None:
            return
        result = self._console_run(response, self.console.grab, data['request'], data['folder'])
        if result is None:
            return
        png = result.pop('png')
        self.record_log(f"console grab {len(png)} bytes answer={answer_header(result['answer'])}")
        response.update(status=200, headers={
            'Content-Type': 'image/png',
            'Cache-Control': 'no-store',
            'Content-Security-Policy': CSP_ASSET,
            'X-Content-Type-Options': 'nosniff',
            'X-PSDS-Console-Answer': answer_header(result['answer']),
        }, body=png)


def create_app(*, state_dir, data_dir, log=None, host=DEFAULT_HOST,
               console=None, pad_transport=None, **_kwargs) -> App:
    return App(Path(state_dir), Path(data_dir), log=log, host=host,
               console=console, pad_transport=pad_transport)
