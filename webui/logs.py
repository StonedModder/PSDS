"""Bounded in-memory log ring for the web UI."""
from __future__ import annotations

import threading
from collections import deque

from .limits import MAX_LOG_LINES, MAX_LOG_TAIL_BYTES


class LogRing:
    def __init__(self, max_lines: int = MAX_LOG_LINES):
        self._lines: deque[str] = deque(maxlen=max_lines)
        self._lock = threading.Lock()
        self._total = 0

    def append(self, line: str):
        text = line.replace('\0', '').rstrip('\n')
        if len(text.encode('utf-8')) > MAX_LOG_TAIL_BYTES:
            text = text.encode('utf-8')[:MAX_LOG_TAIL_BYTES].decode('utf-8', 'ignore')
        with self._lock:
            self._lines.append(text)
            self._total += 1

    def tail(self, n: int) -> tuple[list[str], int]:
        with self._lock:
            lines = list(self._lines)
            total = self._total
        if n <= 0:
            return [], total
        return lines[-n:], total
