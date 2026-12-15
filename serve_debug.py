"""Launch the local debug server from any working directory.

Used by `hermes mcp add`; the package is imported from this file's directory.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from debugger.__main__ import mcp  # noqa: E402

if __name__ == '__main__':
    mcp.run(transport='stdio')
