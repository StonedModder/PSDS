"""ABI parity between psds_pad.h and the Python reference."""
from __future__ import annotations

import re
import unittest
from pathlib import Path

from pad.errors import Status
from pad.registry import APP_ID_MAX, PAD_ID_MAX, TOKEN_HEX_LEN
from pad.session import HEIGHT, WIDTH
from pad.pairing import CODE_LEN

ROOT = Path(__file__).resolve().parents[2]
HEADER = (ROOT / "pad" / "include" / "psds_pad.h").read_text(encoding="utf-8")


def _define(name: str) -> int:
    match = re.search(rf"#define\s+{name}\s+(\d+)", HEADER)
    assert match, name
    return int(match.group(1))


def _enum_value(name: str) -> int:
    match = re.search(rf"{name}\s*=\s*(\d+)", HEADER)
    assert match, name
    return int(match.group(1))


class AbiParityTests(unittest.TestCase):
    def test_limits_match_header(self):
        self.assertEqual(APP_ID_MAX, _define("PSDS_PAD_APP_ID_MAX"))
        self.assertEqual(PAD_ID_MAX, _define("PSDS_PAD_ID_MAX"))
        self.assertEqual(TOKEN_HEX_LEN, _define("PSDS_PAD_TOKEN_BYTES") * 2)
        self.assertEqual(CODE_LEN, _define("PSDS_PAD_CODE_LEN"))
        self.assertEqual(WIDTH, _define("PSDS_PAD_WIDTH"))
        self.assertEqual(HEIGHT, _define("PSDS_PAD_HEIGHT"))

    def test_status_codes_match_header(self):
        mapping = {
            "PSDS_PAD_OK": Status.OK,
            "PSDS_PAD_ERR_INVALID": Status.INVALID,
            "PSDS_PAD_ERR_NOT_FOUND": Status.NOT_FOUND,
            "PSDS_PAD_ERR_BUSY": Status.BUSY,
            "PSDS_PAD_ERR_DENIED": Status.DENIED,
            "PSDS_PAD_ERR_EXPIRED": Status.EXPIRED,
            "PSDS_PAD_ERR_INCOMPATIBLE": Status.INCOMPATIBLE,
            "PSDS_PAD_ERR_IO": Status.IO,
            "PSDS_PAD_ERR_CLOSED": Status.CLOSED,
            "PSDS_PAD_ERR_NO_MEMORY": Status.NO_MEMORY,
            "PSDS_PAD_ERR_ALREADY": Status.ALREADY,
            "PSDS_PAD_ERR_CANCELLED": Status.CANCELLED,
        }
        for c_name, py in mapping.items():
            self.assertEqual(int(py), _enum_value(c_name), c_name)


if __name__ == "__main__":
    unittest.main()
