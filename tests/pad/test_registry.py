"""Per-app registry: opt-in store of remembered pad tokens."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from pad import Status, registry_close, registry_open


class RegistryOpenTests(unittest.TestCase):
    def test_registry_open_requires_nonempty_app_id(self):
        status, reg = registry_open("", None)
        self.assertEqual(status, Status.INVALID)
        self.assertIsNone(reg)

    def test_registry_open_rejects_oversized_app_id(self):
        status, reg = registry_open("a" * 65, None)
        self.assertEqual(status, Status.INVALID)
        self.assertIsNone(reg)

    def test_registry_open_in_memory_and_close(self):
        status, reg = registry_open("demo.app", None)
        self.assertEqual(status, Status.OK)
        self.assertIsNotNone(reg)
        registry_close(reg)

    def test_registry_persists_to_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "pads.json"
            status, reg = registry_open("demo.app", str(path))
            self.assertEqual(status, Status.OK)
            registry_close(reg)
            self.assertTrue(path.is_file())


if __name__ == "__main__":
    unittest.main()
