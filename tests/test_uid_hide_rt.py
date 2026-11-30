"""Unit tests and source regression guards for Hide UID in Hardware RT mode."""

import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


@unittest.skipUnless(COMPILER, "requires a host C++ compiler")
class UidHideRtTests(unittest.TestCase):
    def _compile_and_run(self, std_flag: str) -> None:
        src = ROOT / "tests/test_uid_hide_rt.cpp"
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / f"test_uid_hide_rt_{std_flag}"
            cmd = [
                COMPILER,
                f"-std={std_flag}",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{ROOT / 'source/include'}",
                str(src),
                "-o",
                str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f"Compile ({std_flag}) failed:\n{res.stderr}")
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f"Run ({std_flag}) failed:\n{run.stdout}\n{run.stderr}")
            self.assertIn("OK: test_uid_hide_rt", run.stdout)

    def test_policy_header_cpp17_and_cpp20(self) -> None:
        self._compile_and_run("c++17")
        self._compile_and_run("c++20")

    def test_rt_mode_wiring_and_overlay_only_mode(self) -> None:
        present = (ROOT / "source/main/reshade_addon/present/present_hook.cpp").read_text(encoding="utf-8")
        note_pos = present.find("g_uid_hide.NoteBackBuffer(sc)")
        disabled_pos = present.find("if (g_addon_disabled)")
        self.assertGreaterEqual(note_pos, 0)
        self.assertGreater(disabled_pos, note_pos, "NoteBackBuffer must run before the RT g_addon_disabled early return")
        self.assertIn("ShouldNoteUidBackBuffer(", present)

        bind = (ROOT / "source/main/reshade_addon/hooks/cmd_bind_hooks.cpp").read_text(encoding="utf-8")
        self.assertIn("ShouldApplyUidHide(", bind)
        self.assertIn("WwmiRtPackActive()", bind)
        self.assertIn("g_uid_hide.Target(g_hide_uid, g_hide_uid_keep_menus", bind)
        self.assertIn("hide_coords", bind)

        uid_cpp = (ROOT / "source/main/reshade_addon/hud/uid_hide.cpp").read_text(encoding="utf-8")
        self.assertIn("UidTargetHideUid(target)", uid_cpp)
        self.assertIn("UidTargetKeepMenus(target)", uid_cpp)
        self.assertIn("UidTargetHideCoords(target)", uid_cpp)
        self.assertIn("HudCutGroup::BottomLeftCoords", uid_cpp)

        pso_inc = (ROOT / "source/main/reshade_addon/hooks/pso_world_base.inc").read_text(encoding="utf-8")
        self.assertIn("UidTargetWidth(job.target)", pso_inc)
        self.assertIn("UidTargetHeight(job.target)", pso_inc)
        self.assertIn("UidTargetKeepMenus(job.target)", pso_inc)
        self.assertIn("UidTargetHideCoords(job.target)", pso_inc)

        overlay = (ROOT / "source/main/reshade_addon/ui/overlay.cpp").read_text(encoding="utf-8")
        self.assertIn("hide_uid_keep_menus", overlay)
        self.assertIn("hide_coords", overlay)
        addon = (ROOT / "source/main/reshade_addon/wwmi_addon.cpp").read_text(encoding="utf-8")
        self.assertIn("hide_uid_keep_menus", addon)
        self.assertIn("hide_coords", addon)


if __name__ == "__main__":
    unittest.main()
