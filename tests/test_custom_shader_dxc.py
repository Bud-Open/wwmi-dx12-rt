"""Tests for DXC -HV 2018 custom-shader backend policy and reflection wiring."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class CustomShaderDxcTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_policy_and_container_detection(self):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / "test_custom_shader_dxc"
            subprocess.run(
                [
                    COMPILER,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{ROOT / 'source/main/reshade_addon/migoto'}",
                    str(ROOT / "tests/test_custom_shader_dxc.cpp"),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn("OK", res.stdout)

    def test_wiring_in_commandlist_and_pipeline(self):
        cmd_src = (ROOT / "source/main/3dm_override/CommandList.cpp").read_text(encoding="utf-8")
        self.assertIn("MigotoPort::PreferDxcForCustomShaders()", cmd_src)
        self.assertIn("MigotoPort::CompileCustomShaderWithDxc(", cmd_src)
        self.assertIn("MigotoPort::CustomShaderCacheTag(", cmd_src)

        pipe_src = (ROOT / "source/main/reshade_addon/migoto/dx12_pipeline.cpp").read_text(encoding="utf-8")
        self.assertIn("IsDxilContainer(", pipe_src)
        self.assertIn("ReflectDxilShader(", pipe_src)

        addon_src = (ROOT / "source/main/reshade_addon/wwmi_addon.cpp").read_text(encoding="utf-8")
        self.assertIn("MigotoPort::SetCustomShaderDxcDir(", addon_src)

        cmake_src = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("reshade_addon/migoto/dxc_custom_shader.cpp", cmake_src)


if __name__ == "__main__":
    unittest.main()
