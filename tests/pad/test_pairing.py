"""Detection and explicit pairing — no TOFU without a typed console code."""
from __future__ import annotations

import unittest

from pad import (
    Status,
    detect,
    pairing_begin,
    pairing_cancel,
    pairing_confirm,
    registry_close,
    registry_open,
)
from pad.transport import FakePad, FakeTransport


class DetectTests(unittest.TestCase):
    def test_detect_empty_network(self):
        transport = FakeTransport()
        status, reg = registry_open("demo.app", None, transport=transport)
        self.assertEqual(status, Status.OK)
        st, pads = detect(reg, timeout_ms=10)
        self.assertEqual(st, Status.OK)
        self.assertEqual(pads, [])
        registry_close(reg)

    def test_detect_lists_waiting_pads(self):
        transport = FakeTransport(
            pads=[FakePad(pad_id="pad-a", name="GamePad", version=3, waiting=True)]
        )
        _, reg = registry_open("demo.app", None, transport=transport)
        st, pads = detect(reg, timeout_ms=10)
        self.assertEqual(st, Status.OK)
        self.assertEqual(len(pads), 1)
        self.assertEqual(pads[0].pad_id, "pad-a")
        self.assertTrue(pads[0].waiting)
        self.assertFalse(pads[0].paired)
        registry_close(reg)


class PairingTests(unittest.TestCase):
    def setUp(self):
        self.transport = FakeTransport(
            pads=[FakePad(pad_id="pad-a", name="GamePad", version=3, waiting=True)]
        )
        _, self.reg = registry_open("demo.app", None, transport=self.transport)

    def tearDown(self):
        registry_close(self.reg)

    def test_pairing_begin_returns_six_digit_code(self):
        st, pairing, code = pairing_begin(self.reg, "pad-a", timeout_ms=1000)
        self.assertEqual(st, Status.OK)
        self.assertIsNotNone(pairing)
        self.assertEqual(len(code), 6)
        self.assertTrue(code.isdigit())
        pairing_cancel(pairing)

    def test_wrong_code_is_denied_and_issues_no_token(self):
        st, pairing, code = pairing_begin(self.reg, "pad-a", timeout_ms=1000)
        self.assertEqual(st, Status.OK)
        bad = "000000" if code != "000000" else "111111"
        st, token = pairing_confirm(pairing, bad)
        self.assertEqual(st, Status.DENIED)
        self.assertIsNone(token)

    def test_correct_code_issues_token(self):
        st, pairing, code = pairing_begin(self.reg, "pad-a", timeout_ms=1000)
        self.assertEqual(st, Status.OK)
        st, token = pairing_confirm(pairing, code)
        self.assertEqual(st, Status.OK)
        self.assertIsNotNone(token)
        self.assertEqual(len(token), 64)

    def test_cannot_open_style_trust_without_confirm(self):
        """Announcement alone must not yield a pairing token (no TOFU)."""
        st, pads = detect(self.reg, timeout_ms=10)
        self.assertEqual(st, Status.OK)
        self.assertEqual(len(pads), 1)
        # No token exists until confirm.
        self.assertIsNone(self.reg.tokens.get("pad-a"))

    def test_incompatible_version_rejected(self):
        self.transport.pads[0].version = 2
        st, pairing, code = pairing_begin(self.reg, "pad-a", timeout_ms=1000)
        self.assertEqual(st, Status.INCOMPATIBLE)
        self.assertIsNone(pairing)
        self.assertEqual(code, "")


if __name__ == "__main__":
    unittest.main()
