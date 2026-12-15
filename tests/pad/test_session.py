"""Remember/forget and session open/frame/input/audio/close."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from pad import (
    Status,
    forget,
    pairing_begin,
    pairing_confirm,
    registry_close,
    registry_open,
    remember,
    session_audio,
    session_close,
    session_frame,
    session_input,
    session_open,
)
from pad.transport import FakePad, FakeTransport


def _pair(reg, pad_id="pad-a"):
    st, pairing, code = pairing_begin(reg, pad_id, timeout_ms=1000)
    assert st == Status.OK
    st, token = pairing_confirm(pairing, code)
    assert st == Status.OK
    return token


class RememberForgetTests(unittest.TestCase):
    def test_remember_and_forget_round_trip(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "pads.json"
            transport = FakeTransport(
                pads=[FakePad(pad_id="pad-a", waiting=True)]
            )
            _, reg = registry_open("demo.app", str(path), transport=transport)
            token = _pair(reg)
            self.assertEqual(remember(reg, "pad-a", token), Status.OK)
            registry_close(reg)

            _, reg2 = registry_open("demo.app", str(path), transport=transport)
            self.assertEqual(reg2.tokens.get("pad-a"), token)
            self.assertEqual(forget(reg2, "pad-a"), Status.OK)
            self.assertNotIn("pad-a", reg2.tokens)
            registry_close(reg2)

            _, reg3 = registry_open("demo.app", str(path), transport=transport)
            self.assertNotIn("pad-a", reg3.tokens)
            registry_close(reg3)

    def test_tokens_do_not_cross_apps(self):
        transport = FakeTransport(pads=[FakePad(pad_id="pad-a", waiting=True)])
        _, app_a = registry_open("app.a", None, transport=transport)
        _, app_b = registry_open("app.b", None, transport=transport)
        token_a = _pair(app_a)
        self.assertEqual(remember(app_a, "pad-a", token_a), Status.OK)
        # app.b has no remembered entry and must not inherit app.a's token store.
        self.assertIsNone(app_b.tokens.get("pad-a"))
        st, session = session_open(app_b, "pad-a", token_a, timeout_ms=1000)
        # Token was minted for app.a; app.b must deny even if the hex is supplied.
        self.assertEqual(st, Status.DENIED)
        self.assertIsNone(session)
        registry_close(app_a)
        registry_close(app_b)


class SessionTests(unittest.TestCase):
    def setUp(self):
        self.transport = FakeTransport(pads=[FakePad(pad_id="pad-a", waiting=True)])
        _, self.reg = registry_open("demo.app", None, transport=self.transport)
        self.token = _pair(self.reg)
        self.assertEqual(remember(self.reg, "pad-a", self.token), Status.OK)

    def tearDown(self):
        registry_close(self.reg)

    def test_open_denied_without_token(self):
        forget(self.reg, "pad-a")
        st, session = session_open(self.reg, "pad-a", None, timeout_ms=1000)
        self.assertEqual(st, Status.DENIED)
        self.assertIsNone(session)

    def test_open_frame_input_audio_close(self):
        st, session = session_open(self.reg, "pad-a", None, timeout_ms=1000)
        self.assertEqual(st, Status.OK)
        self.assertIsNotNone(session)

        pixels = bytes(854 * 480 * 4)
        self.assertEqual(session_frame(session, pixels, 854 * 4, "RGBA"), Status.OK)
        samples = bytes(800 * 4)  # 800 stereo s16 frames
        self.assertEqual(session_audio(session, samples, 800), Status.OK)
        st, inp = session_input(session)
        self.assertEqual(st, Status.OK)
        self.assertEqual(inp["buttons"], 0)

        session_close(session)
        st, _ = session_input(session)
        self.assertEqual(st, Status.CLOSED)

    def test_second_open_while_busy_fails(self):
        st, session = session_open(self.reg, "pad-a", None, timeout_ms=1000)
        self.assertEqual(st, Status.OK)
        st2, session2 = session_open(self.reg, "pad-a", self.token, timeout_ms=1000)
        self.assertEqual(st2, Status.BUSY)
        self.assertIsNone(session2)
        session_close(session)


if __name__ == "__main__":
    unittest.main()
