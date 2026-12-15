"""CLI: python -m webui [--host 127.0.0.1] [--port 8765] [--state-dir DIR] [--data-dir DIR]."""
from __future__ import annotations

import argparse
import signal
import sys
import tempfile
from pathlib import Path

from .app import create_app
from .limits import DEFAULT_HOST, DEFAULT_PORT
from .server import serve


def main(argv=None):
    parser = argparse.ArgumentParser(prog='python3 -m webui')
    parser.add_argument('--host', default=DEFAULT_HOST,
                        help='bind address (default 127.0.0.1; pass explicitly to change)')
    parser.add_argument('--port', type=int, default=DEFAULT_PORT)
    parser.add_argument('--state-dir', type=Path,
                        help='directory for auth.token (0600)')
    parser.add_argument('--data-dir', type=Path,
                        help='directory for uploads, games and job state')
    args = parser.parse_args(argv)

    state_dir = args.state_dir or Path(tempfile.mkdtemp(prefix='psds-webui-state-'))
    data_dir = args.data_dir or Path(tempfile.mkdtemp(prefix='psds-webui-data-'))
    state_dir.mkdir(parents=True, exist_ok=True)
    data_dir.mkdir(parents=True, exist_ok=True)

    app = create_app(state_dir=state_dir, data_dir=data_dir, host=args.host)
    server, thread = serve(app, host=args.host, port=args.port)
    host, port = server.server_address[:2]
    # Never print the token. Point operators at the file only.
    print(f'PSDS web UI on http://{host}:{port}/ '
          f'(token file: {state_dir / "auth.token"})', flush=True)

    def _stop(*_):
        server.shutdown()

    signal.signal(signal.SIGINT, _stop)
    signal.signal(signal.SIGTERM, _stop)
    thread.join()
    server.server_close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
