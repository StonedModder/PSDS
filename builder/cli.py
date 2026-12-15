"""Command line entry for the private image check.

    python3 -m builder.cli --root ~/dumps --alias my-game

Prints only the inspection result: format, pass/fail and whether a private
digest sidecar matched. Never prints a path, file name, game ID or digest.
Exit codes: 0 accepted, 2 rejected, 3 bad arguments.
"""
import argparse
import json
import sys

import os

from pathlib import Path

from .preflight import inspect_game


def main(argv=None):
    parser = argparse.ArgumentParser(prog='python3 -m builder.cli', add_help=True)
    parser.add_argument('--root', required=True, help='folder holding the image')
    parser.add_argument('--alias', required=True, help='file name without its extension')
    parser.add_argument('--verify', action='store_true',
                        help='also compare against <name>.sha256 in the same folder')
    args = parser.parse_args(argv)
    # resolve the prefix once so a symlinked home still works; the library
    # itself stays strict about symlinks inside the folder it inspects
    result = inspect_game(Path(os.path.realpath(args.root)), args.alias, verify=args.verify)
    print(json.dumps(result, sort_keys=True))
    return 0 if result['ok'] else 2


if __name__ == '__main__':
    try:
        sys.exit(main())
    except SystemExit:
        raise
    except BaseException:
        print(json.dumps({'ok': False, 'verified': False, 'error': 'input unavailable'}))
        sys.exit(3)
