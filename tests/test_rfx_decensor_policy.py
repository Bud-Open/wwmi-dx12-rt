"""Tests for structural Bayer-dither decensor policy, cache overwrite, and RFX source hash wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class RfxDecensorPolicyTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_bayer_dither_ir_policy(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / "test_rfx_decensor_policy"
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/reshade_addon/rabbitfx'}",
                    str(ROOT / "tests/test_rfx_decensor_policy.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn("OK", res.stdout)

    def test_rfx_dxil_uses_bayer_policy_and_preserves_dissolve(self):
        dxil = (ROOT / "source/main/reshade_addon/rabbitfx/rfx_dxil.cpp").read_text(encoding="utf-8")
        self.assertIn('#include "rfx_decensor_policy.hpp"', dxil)
        self.assertIn("NeutralizeBayerDitherOpacityMasks(m.t)", dxil)
        self.assertNotIn("kThirdOff", dxil)
        self.assertNotIn("FMin - 1/3 threshold(s) -> +1", dxil)
        self.assertIn("0xBFD554C980000000", dxil)
        self.assertIn("0x404A7DD040000000", dxil)
        self.assertIn("0xBFC3333340000000", dxil)

    def test_native_camera_fade_is_reachable_without_mod_claim(self):
        addon = ROOT / "source/main/reshade_addon"
        pipeline = (addon / "hooks/pipeline_hooks.cpp").read_text(encoding="utf-8")
        bind = (addon / "hooks/cmd_bind_hooks.cpp").read_text(encoding="utf-8")
        patch = (addon / "rabbitfx/rfx_dxil.cpp").read_text(encoding="utf-8")
        init = pipeline.split("void on_init_pipeline(", 1)[1].split("void on_destroy_pipeline(", 1)[0]
        self.assertIn("NativeCameraFadeCandidate(", init)
        self.assertIn("s->dc_candidate.store(", init)
        self.assertIn("RfxDecensorQueue(dev, pso)", pipeline)
        self.assertNotIn("PsoCharacterPs", pipeline)
        self.assertIn("g_decensor && !addon_dis", bind)
        self.assertIn("v = PsoDecensorVariant(", bind)
        self.assertIn("SetPipelineState", bind)
        native = patch.split("if (!spec.inject) {", 1)[1].split("if (res_node < 0)", 1)[0]
        self.assertIn("NeutralizeBayerDitherOpacityMasks(m.t)", native)
        self.assertNotIn("Decensor(m,", native)

    def test_rfx_cache_store_overwrites_stale_entries_and_hash_tracks_policy(self):
        pso = (ROOT / "source/main/reshade_addon/hooks/pso_world_base.inc").read_text(encoding="utf-8")
        self.assertIn("MOVEFILE_REPLACE_EXISTING", pso)
        self.assertIn("DeleteFileW(tmp.c_str());", pso)

        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("rfx_decensor_policy.hpp", cmake)
        self.assertIn("WWMI_RFX_SRC_HASH=0x${_WWMI_RFX_SRC_HASH_HEX}u", cmake)

        stamp = (ROOT / "source/main/reshade_addon/build_stamp.h").read_text(encoding="utf-8")
        self.assertIn("#ifndef WWMI_RFX_SRC_HASH", stamp)


if __name__ == "__main__":
    unittest.main()
