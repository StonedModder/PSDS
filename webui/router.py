"""Minimal exact/prefix/POST router (playden layout, Python stdlib)."""
from __future__ import annotations

from typing import Callable


Handler = Callable[[dict, str, dict], None]


class Router:
    def __init__(self):
        self._exact: dict[tuple[str, str], Handler] = {}
        self._prefix: list[tuple[str, str, Handler]] = []

    def get(self, path: str, handler: Handler):
        self._exact[('GET', path)] = handler
        self._exact[('HEAD', path)] = handler

    def post(self, path: str, handler: Handler):
        self._exact[('POST', path)] = handler

    def put(self, path: str, handler: Handler):
        self._exact[('PUT', path)] = handler

    def delete(self, path: str, handler: Handler):
        self._exact[('DELETE', path)] = handler

    def prefix(self, method: str, prefix: str, handler: Handler):
        if not prefix.endswith('/'):
            prefix += '/'
        self._prefix.append((method.upper(), prefix, handler))

    def handle(self, method: str, path: str, request: dict, response: dict) -> bool:
        method = method.upper()
        key = (method, path)
        if key in self._exact:
            self._exact[key](request, '', response)
            return True
        # HEAD falls back to GET exact handlers when no dedicated HEAD was registered
        # (get() already registers both).
        for m, prefix, handler in self._prefix:
            if m == method and path.startswith(prefix):
                handler(request, path[len(prefix):], response)
                return True
        # Method mismatch on a known path → 405; unknown → 404.
        known = {p for (_, p) in self._exact} | {p.rstrip('/') for (_, p, _) in self._prefix}
        # Also treat prefix roots without trailing match.
        for _, p in self._exact:
            known.add(p)
        if path in known or any(path.startswith(pref) for _, pref, _ in self._prefix):
            response.update(status=405, headers={'Content-Type': 'text/plain; charset=utf-8'},
                            body=b'Method not allowed\n')
        else:
            response.update(status=404, headers={'Content-Type': 'text/plain; charset=utf-8'},
                            body=b'Not found\n')
        return False
