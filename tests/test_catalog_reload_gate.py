"""Tests for unified RT/non-RT F10 hot-reload quiescence gate and wiring."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class CatalogReloadGateTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_multithreaded_quiescence_gate(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / ("test_catalog_reload_gate.exe" if os.name == "nt" else "test_catalog_reload_gate")
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-O2",
                    "-pthread",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/reshade_addon/mods'}",
                    str(ROOT / "tests/test_catalog_reload_gate.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], capture_output=True, text=True, errors="replace", timeout=30)
            self.assertEqual(res.returncode, 0, f"gate failed ({res.returncode}):\n{res.stdout}\n{res.stderr}")
            self.assertIn("OK", res.stdout)

    def test_unified_f10_and_reader_guards_wired(self):
        present = (ROOT / "source/main/reshade_addon/present/present_hook.cpp").read_text(encoding="utf-8")
        pack = (ROOT / "source/main/reshade_addon/present/pack-frame.inc").read_text(encoding="utf-8")
        reload_h = (ROOT / "source/main/reshade_addon/present/present_reload.hpp").read_text(encoding="utf-8")

        # Unified VK_F10 polling lives in present_hook.cpp, not duplicated in pack-frame.inc.
        self.assertIn("GameKeyDown(VK_F10)", present)
        self.assertNotIn("GameKeyDown(VK_F10)", pack)

        # Non-RT reload must unstamp game heaps before ModLoader::Reload and leave scope before TexRetryMissed.
        unstamp_idx = reload_h.index("UnstampAll(TexHoldForRetry)")
        reload_idx = reload_h.index("ModLoader::Reload()")
        self.assertLess(unstamp_idx, reload_idx)

        leave_idx = present.index("reload_scope.Leave();")
        retry_idx = present.index('TexRetryMissed("F10 hot reload")')
        self.assertLess(leave_idx, retry_idx)
        self.assertIn("PortApi::RequestReload();", present)
        self.assertIn("PortApi::ProcessPendingReload();", present)
        self.assertIn("ReloadAddonIniConfig();", present)

        # All four concurrent catalog readers must take CatalogReadGuard.
        for rel in (
            "source/main/reshade_addon/draw/draw_hook.cpp",
            "source/main/reshade_addon/dispatch/dispatch_hook.cpp",
            "source/main/reshade_addon/textures/texture_module.cpp",
            "source/main/reshade_addon/ui/overlay.cpp",
        ):
            src = (ROOT / rel).read_text(encoding="utf-8")
            self.assertIn("CatalogReadGuard", src, f"Missing CatalogReadGuard in {rel}")


if __name__ == "__main__":
    unittest.main()
