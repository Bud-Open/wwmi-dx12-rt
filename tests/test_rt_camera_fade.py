"""RT A4 must be scoped to final color emission, never RT admission."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ADDON = ROOT / "source/main/reshade_addon"
CXX = shutil.which("c++") or shutil.which("clang++")


class RtCameraFadeTests(unittest.TestCase):
    @unittest.skipUnless(CXX, "requires C++ compiler")
    def test_color_selection_and_restore(self):
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / "test_rt_camera_fade"
            subprocess.run([CXX, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            "-I", ROOT / "source/include", "-I", ADDON / "rt",
                            ROOT / "tests/test_rt_camera_fade.cpp", "-o", exe], check=True)
            subprocess.run([exe], check=True)

    def test_emission_after_rt_selection(self):
        gate = (ADDON / "rt/rt_raster_gate.cpp").read_text()
        self.assertIn('return refuse("masked-effective-pso")', gate)
        native = gate.split("bool RtTryGpuSkinDraw(", 1)[1].split("\n}", 1)[0]
        self.assertLess(native.index("outcome.cancels_native()"), native.index("RtCameraFadeVariant("))
        self.assertLess(native.index("if(!variant)return false;"), native.index("DrawIndexedInstanced("))
        self.assertEqual(native.count("DrawIndexedInstanced("), 1)
        self.assertIn("DrawIndexedInstanced(cl,count,instances,first,base,first_instance,", native)
        for filename, commit in [("rt/rt_hybrid_main.inc", "ctx.reader.hybrid_commit("),
                                 ("rabbitfx/rt_stream_section.inc", "RtCommitAuthor(ctx.reader,commit,")]:
            section = (ADDON / filename).read_text()
            at = section.index("ctx.depth_only?0:RtCameraFadeVariant(")
            self.assertLess(section.index(commit), at)
            self.assertLess(at, section.index("cl->DrawIndexedInstanced("))
