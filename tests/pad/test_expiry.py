"""Pairing challenge expiry."""
from __future__ import annotations

import unittest

from pad import Status, pairing_begin, pairing_confirm, registry_close, registry_open
from pad.transport import FakePad, FakeTransport


class ExpiryTests(unittest.TestCase):
    def test_expired_challenge_denied(self):
        transport = FakeTransport(
            pads=[FakePad(pad_id="pad-a", waiting=True)],
            now_ms=1_000,
        )
        _, reg = registry_open("demo.app", None, transport=transport)
        st, pairing, code = pairing_begin(reg, "pad-a", timeout_ms=500)
        self.assertEqual(st, Status.OK)
        transport.now_ms = 1_000 + 501
        st, token = pairing_confirm(pairing, code)
        self.assertEqual(st, Status.EXPIRED)
        self.assertIsNone(token)
        registry_close(reg)


if __name__ == "__main__":
    unittest.main()
