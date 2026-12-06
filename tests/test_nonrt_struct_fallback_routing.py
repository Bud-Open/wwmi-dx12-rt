"""Tests for non-RT Layer 3 texture structural fallback routing and Shadow Table wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class NonRtStructFallbackRoutingTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_routing_and_priority_policy(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / "test_nonrt_struct_fallback_routing"
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/reshade_addon/textures'}",
                    str(ROOT / "tests/test_nonrt_struct_fallback_routing.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn("OK", res.stdout)

    def test_section_draw_wiring_order(self):
        src = (ROOT / "source/main/reshade_addon/draw/draw_section_draw.cpp").read_text(encoding="utf-8")
        rt_early = src.index("if (RtQueuePrivateSubdraw(")
        fb_gate = src.index("ShouldRunNonRtStructFallback(")
        fb_apply = src.index("ApplyNonRtStructTexFallback(")
        queue_sect = src.index("sect_ps.QueueForShadow();")
        bind_shadow = src.index("ShouldBindNonRtShadowTable(")
        clear_extra = src.index("SetShadowExtraSlots(nullptr, 0);")

        # Non-RT fallback runs strictly after RT early-return, queues before sect_ps (so explicit ps-tN wins),
        # binds through Shadow Table, and clears thread-local extra slots right after.
        self.assertLess(rt_early, fb_gate)
        self.assertLess(fb_gate, fb_apply)
        self.assertLess(fb_apply, queue_sect)
        self.assertLess(queue_sect, bind_shadow)
        self.assertLess(bind_shadow, clear_extra)
        self.assertIn("ShouldStampSectPsInPlaceOnShadowFail(sect_ps.shared)", src)


if __name__ == "__main__":
    unittest.main()
