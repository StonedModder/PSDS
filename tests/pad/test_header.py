"""C ABI header must be a self-contained compile unit for third-party homebrew."""
from __future__ import annotations

import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "pad" / "include" / "psds_pad.h"


def test_psds_pad_header_compiles_with_gcc_syntax_only():
    assert HEADER.is_file(), f"missing stable C header at {HEADER}"
    result = subprocess.run(
        ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", str(HEADER)],
        capture_output=True,
        text=True,
        timeout=30,
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_header_documents_ownership_and_pairing_rules():
    text = HEADER.read_text(encoding="utf-8")
    for needle in (
        "Ownership",
        "per-app",
        "no shared global secret",
        "trust-on-first-use",
        "PSDS_PAD_OK",
        "psds_pad_detect",
        "psds_pad_pairing_begin",
        "psds_pad_remember",
        "psds_pad_forget",
        "psds_pad_open",
        "psds_pad_frame",
        "psds_pad_input",
        "psds_pad_audio",
        "psds_pad_close",
    ):
        assert needle in text, f"header must document/expose {needle!r}"
