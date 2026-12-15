"""Bearer token minting and constant-time checks. Token is never logged."""
from __future__ import annotations

import hmac
import os
import secrets
from pathlib import Path

from .limits import TOKEN_BYTES, TOKEN_HEX_LEN


class Auth:
    """Owns one session token written to ``state_dir/auth.token`` mode 0600."""

    def __init__(self, state_dir: Path):
        self.path = Path(state_dir) / 'auth.token'
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.token = secrets.token_hex(TOKEN_BYTES)
        # Write privately: open with 0600, replace atomically when possible.
        tmp = self.path.with_suffix('.tmp')
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        try:
            os.write(fd, (self.token + '\n').encode('ascii'))
            os.fsync(fd)
        finally:
            os.close(fd)
        os.replace(tmp, self.path)
        os.chmod(self.path, 0o600)

    def check(self, authorization: str | None) -> bool:
        if not authorization or not authorization.startswith('Bearer '):
            return False
        got = authorization[7:].strip()
        if len(got) != TOKEN_HEX_LEN:
            return False
        return hmac.compare_digest(got, self.token)
