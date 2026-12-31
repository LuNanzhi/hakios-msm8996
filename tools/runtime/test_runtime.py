"""Offline checks; no ADB or Apple files required."""
import os
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import stage_natrium_ufs_runtime as stage
import compare_natrium_backboard as report


class RuntimeTests(unittest.TestCase):
    def test_panic_after_layer(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(report, "cache_images", return_value={}):
            path = Path(tmp) / "console"
            path.write_bytes(b"MiniIOMobileFramebuffer: swap 2 layer 0: surface 5 (\n"
                             b"panic(cpu 0 caller 0x123): Ticket spinlock timeout\n\xff\x00")
            out = StringIO()
            with redirect_stdout(out):
                report.summarize(path)
            self.assertIn("XNU panic records (CPU, reason) [('0', 'Ticket spinlock timeout')]", out.getvalue())
            self.assertIn("framebuffer layer records (swap, surface) [('2', '5')]", out.getvalue())

    def test_crash_copies_and_stack_types(self):
        msg = "SpringBoard[27:1] *** Terminating app due to uncaught exception 'test', reason: 'full'\n"
        text = (msg + "*** First throw call stack:\n(0x1018 0x20)\n" + msg[:-5] + "\n"
                "userabort: SpringBoard[28] aborts, shared cache slide 0x10; called from: 0x1020\n"
                "hakios: crash SpringBoard[29] signal 11\nhakios:   frame 0: 1030\n")
        out = StringIO()
        with patch.object(report, "cache_images", return_value={0x1000: "Test"}), redirect_stdout(out):
            report.springboard_exceptions(text, {"27": 16, "28": 16, "29": 16})
        self.assertEqual(out.getvalue().count("] exception "), 1)
        self.assertIn("reason: 'full'", out.getvalue())
        self.assertIn("first throw Test+0x8 runtime:0x20", out.getvalue())
        self.assertIn("abort stack Test+0x10", out.getvalue())
        self.assertIn("fault stack Test+0x20", out.getvalue())

    def test_display_and_codec_evidence(self):
        raw = ("Loaded 1 HID plugin (/System/Library/HIDPlugins)\n"
               "SpringBoard; reason: SB + backlight-on; displayState: on;\n"
               "MiniIOMobileFramebuffer: swap 1 (#0): surfaces 0 0 0 0\n"
               "natrium graphics: start image-codec-vcp pid=11\n"
               "natrium prefs hook: image-codec-vcp exit=1\n"
               "natrium codec: bitmap-vcp encoded=0 domain=PaperBoardImageEncoding code=2\n")
        with tempfile.TemporaryDirectory() as tmp, patch.object(report, "cache_images", return_value={}):
            path = Path(tmp) / "console"
            for extra, expected in (("", "[]"), ("MiniIOMobileFramebuffer: swap 2 layer 0: surface 8 (", "[('2', '8')]")):
                path.write_text(raw + extra)
                out = StringIO()
                with redirect_stdout(out):
                    report.summarize(path)
                self.assertIn("framebuffer layer records (swap, surface) " + expected, out.getvalue())
                self.assertIn("SpringBoard display states ['on']", out.getvalue())
                self.assertIn("HID plugin counts ['1']", out.getvalue())
                self.assertIn("image-codec-vcp 11 exit=1", out.getvalue())
                self.assertIn("image-codec not started", out.getvalue())
                self.assertIn("bitmap-vcp encoded=0", out.getvalue())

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
