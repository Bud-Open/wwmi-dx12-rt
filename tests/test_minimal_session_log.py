"""Tests for minimal always-on session logging policy, redaction, and call-site wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class MinimalSessionLogTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_budget_and_path_redaction(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / "test_minimal_session_log"
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/src'}",
                    str(ROOT / "tests/test_minimal_session_log.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn("OK", res.stdout)

    def test_always_on_event_wiring_and_ini_noise_demotion(self):
        log_h = (ROOT / "source/main/src/log.h").read_text(encoding="utf-8")
        self.assertIn("void event(", log_h)
        self.assertIn("void critical_event(", log_h)

        addon = (ROOT / "source/main/reshade_addon/wwmi_addon.cpp").read_text(encoding="utf-8")
        self.assertIn("SESSION start build=", addon)
        self.assertIn("SESSION gpu=", addon)

        port_g = (ROOT / "source/main/reshade_addon/migoto/port_globals.cpp").read_text(encoding="utf-8")
        self.assertIn("logger::event(\"migoto:", port_g)

        ini_h = (ROOT / "source/main/3dm_override/IniHandler.cpp").read_text(encoding="utf-8")
        # Per-file/per-entry WWMI-INI verbose lines must not flush via logger::probe when A2=OFF.
        self.assertNotIn('logger::probe("WWMI-INI phase=entry', ini_h)
        self.assertNotIn('logger::probe("WWMI-INI phase=query-start', ini_h)
        self.assertIn('logger::event("WWMI-INI phase=load-end', ini_h)

        overlay = (ROOT / "source/main/reshade_addon/ui/overlay.cpp").read_text(encoding="utf-8")
        self.assertIn("lightweight session log is always saved", overlay)


if __name__ == "__main__":
    unittest.main()
