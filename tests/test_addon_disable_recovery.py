"""Tests for non-RT A1/F6 disable & re-enable recovery policy and wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class AddonDisableRecoveryTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("g++"), "requires host g++")
    def test_policy_header_cpp17_and_cpp20(self):
        with tempfile.TemporaryDirectory() as td:
            for std in ("c++17", "c++20"):
                binary = str(Path(td) / f"test_addon_disable_recovery_{std}")
                subprocess.run([
                    "g++", f"-std={std}", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "source/include"),
                    str(ROOT / "tests/test_addon_disable_recovery.cpp"),
                    "-o", binary,
                ], check=True, timeout=20)
                subprocess.run([binary], check=True, timeout=5)

    def test_non_rt_reenable_preserves_descriptors_and_retries_textures(self):
        tracker = (ROOT / "source/main/reshade_addon/hooks/resource_tracker.cpp").read_text(encoding="utf-8")
        views = (ROOT / "source/main/reshade_addon/hooks/descriptor_publish_views.inc").read_text(encoding="utf-8")
        present = (ROOT / "source/main/reshade_addon/present/present_hook.cpp").read_text(encoding="utf-8")
        overlay = (ROOT / "source/main/reshade_addon/ui/overlay.cpp").read_text(encoding="utf-8")

        fn_start = tracker.index("void SetAddonDisabled(bool dis)")
        fn_body = tracker[fn_start:fn_start + 1800]

        # Must flip g_addon_disabled=true BEFORE UnstampAll so concurrent GlobalTexSwap cannot race behind it.
        store_true = fn_body.index("g_addon_disabled.store(true")
        unstamp = fn_body.index("UnstampAll(")
        self.assertLess(store_true, unstamp)

        # Must hold unstamped textures via policy and avoid unconditional ResetDescriptorTracking on re-enable.
        self.assertIn("ShouldHoldTexturesOnDisable", fn_body)
        self.assertIn("TexHoldForRetry", fn_body)
        self.assertIn("ShouldResetDescriptorsOnEnable(descriptor_control != nullptr)", fn_body)
        self.assertIn("ShouldRetryHeldTexturesOnEnable", fn_body)
        self.assertIn("TexRetryMissed(", fn_body)

        # Disabled SRV writes on non-RT must still maintain g_res_to_slot / retry hints.
        self.assertIn("ShouldNoteDisabledTextureSlot", views)
        self.assertIn("NoteDisabledTextureSlot(", views)

        # F6 toggles and ignored states must emit always-on critical logs even when A2 Debug log is off.
        self.assertIn('logger::critical_event("HOTKEY: F6 RT mods %s"', present)
        self.assertIn('logger::critical_event("HOTKEY: F6 non-RT addon %s"', present)
        self.assertIn('logger::critical_event("HOTKEY: F6 ignored (g_faulted=1)")', present)

        # Overlay log labels must point users to the real standalone runtime logs folder.
        self.assertNotIn("wwmi_dx12_addon.log", overlay)
        self.assertIn("wwmi_dx12_candidate-*.log", overlay)
