"""Offline checks; no ADB or Apple files required."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import stage_natrium_ufs_runtime as stage


class RuntimeTests(unittest.TestCase):
    def test_explicit_serial_required(self):
        with patch.dict(os.environ, {"NATRIUM_SERIAL": ""}):
            with self.assertRaises(ValueError):
                stage.device()

    def test_map(self):
        rows = [f"{i * 4096:016x} 0000000000001000" for i in (4, 5, 1)]
        self.assertEqual(stage.merge_extents(rows, 100, 6, 3), [(104, 2), (101, 1)])
        for bad in [rows[:2], rows + [rows[0]], ["bad"]]:
            with self.assertRaises(ValueError):
                stage.merge_extents(bad, 100, 6, 3)
        with self.assertRaises(ValueError):
            stage.merge_extents(rows, 100, 5, 3)

    @patch.dict(os.environ, {"NATRIUM_SERIAL": "offline"})
    def test_readback(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "fixture"
            prefix = b"a" * 4096
            body = b"b" * (1 << 20)
            image.write_bytes(prefix + body)
            with patch.object(stage.subprocess, "check_output", side_effect=[prefix, body]) as read:
                self.assertEqual(stage.verify_extents(image, [(255, 257)]), image.stat().st_size)
                self.assertIn("bs=4096 skip=255 count=1 ", read.call_args_list[0].args[0][-1])
                self.assertIn("bs=1048576 skip=1 count=1 ", read.call_args_list[1].args[0][-1])
            for bad in [prefix[:-1], b"x" + prefix[1:]]:
                with patch.object(stage.subprocess, "check_output", return_value=bad):
                    with self.assertRaises(ValueError):
                        stage.verify_extents(image, [(255, 257)])
