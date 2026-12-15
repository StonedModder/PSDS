"""Gate: inspect images with the existing verified builder/preflight.py.

Usage: python3 tools/preflight_check.py <directory>

Discovers supported images by suffix (never by name) and prints one clean
line per image - format and outcome only. No file name, path, id or digest
is printed. Exit status is non-zero when any image fails inspection.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))  # repo root

from builder.preflight import inspect_game  # noqa: E402

SUFFIXES = (".3ds", ".cci", ".cxi", ".cia", ".3dsx")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: preflight_check.py <directory>", file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    if not root.is_dir():
        print("preflight: no image folder; skipped")
        return 0
    images = sorted(
        p for p in root.iterdir() if p.is_file() and p.suffix in SUFFIXES
    )
    if not images:
        print("preflight: no image present; skipped")
        return 0
    failed = 0
    for image in images:
        result = inspect_game(root, image.name[: -len(image.suffix)])
        if result.get("ok"):
            print(f"preflight: ok ({result['format']})")
        else:
            failed += 1
            print(f"preflight: FAIL ({result.get('error', 'unknown')})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
