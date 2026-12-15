"""Loopback-first HTTP server wrapping App.handle."""
from __future__ import annotations

import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import TYPE_CHECKING

from .limits import DEFAULT_HOST, MAX_REQUEST_HEAD, MAX_UPLOAD_BYTES

if TYPE_CHECKING:
    from .app import App


def serve(app: 'App', host: str = DEFAULT_HOST, port: int = 0):
    """Bind and serve in a daemon thread. Returns (server, thread)."""

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, format, *args):  # noqa: A003 — BaseHTTPRequestHandler API
            # Avoid printing Authorization. Route through app.log with path only.
            try:
                app.log(f'http {self.address_string()} {format % args}')
            except Exception:
                pass

        def _read_body(self) -> bytes | None:
            length = self.headers.get('Content-Length')
            if length is None:
                return b''
            try:
                n = int(length)
            except ValueError:
                return None
            if n < 0 or n > MAX_UPLOAD_BYTES:
                return None
            return self.rfile.read(n)

        def _dispatch(self):
            # Cap request head roughly: BaseHTTPRequestHandler already parsed headers.
            # Refuse absurd header blocks.
            raw_headers = self.headers.as_bytes() if hasattr(self.headers, 'as_bytes') else b''
            if len(raw_headers) > MAX_REQUEST_HEAD:
                self.send_response(431)
                self.send_header('Content-Type', 'text/plain; charset=utf-8')
                self.send_header('Connection', 'close')
                self.end_headers()
                self.wfile.write(b'Request header fields too large\n')
                return
            body = self._read_body()
            if body is None:
                self.send_response(413)
                self.send_header('Content-Type', 'text/plain; charset=utf-8')
                self.send_header('Connection', 'close')
                self.end_headers()
                self.wfile.write(b'Payload too large\n')
                return
            headers = {k: v for k, v in self.headers.items()}
            path = self.path
            status, out_headers, out_body = app.handle(
                self.command, path, headers, body, client=self.client_address[0])
            self.send_response(status)
            for key, value in out_headers.items():
                self.send_header(key, value)
            self.send_header('Content-Length', str(len(out_body)))
            self.send_header('Connection', 'close')
            self.end_headers()
            if self.command != 'HEAD':
                self.wfile.write(out_body)

        def do_GET(self):
            self._dispatch()

        def do_HEAD(self):
            self._dispatch()

        def do_POST(self):
            self._dispatch()

        def do_PUT(self):
            self._dispatch()

        def do_DELETE(self):
            self._dispatch()

    server = ThreadingHTTPServer((host, port), Handler)
    thread = threading.Thread(target=server.serve_forever, name='psds-webui', daemon=True)
    thread.start()
    return server, thread
