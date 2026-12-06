"""Tests for EngineRedrawTick empty-submission skip policy and command-list activity wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class PresentRedrawPolicyTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_redraw_submit_decision_matrix(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / "test_present_redraw_policy"
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/reshade_addon/present'}",
                    str(ROOT / "tests/test_present_redraw_policy.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn("OK", res.stdout)

    def test_engine_redraw_empty_skip_wiring(self):
        engine = (ROOT / "source/main/reshade_addon/present/present_engine.cpp").read_text(encoding="utf-8")
        self.assertIn("ScopedCommandListActivityTracker activity(present_cl);", engine)
        self.assertIn("ShouldSubmitRedrawList(activity.Snapshot())", engine)
        self.assertIn("g_present_pass.DiscardOpen();", engine)
        self.assertIn("Begin(/*wait_if_busy=*/false, /*profile_gpu=*/false)", engine)

        pipe = (ROOT / "source/main/reshade_addon/migoto/dx12_pipeline.cpp").read_text(encoding="utf-8")
        self.assertIn("NoteTrackedDraw(b.cl);", pipe)
        self.assertIn("NoteTrackedDispatch(b.cl);", pipe)
        self.assertIn("NoteTrackedUpload(cl);", pipe)
        self.assertIn("NoteTrackedBarrier(cl);", pipe)

        ctx = (ROOT / "source/main/reshade_addon/migoto/dx12_context_impl.cpp").read_text(encoding="utf-8")
        self.assertEqual(ctx.count("NoteTrackedClear(b.cl);"), 2)


if __name__ == "__main__":
    unittest.main()
