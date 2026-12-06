"""Unit tests and source guardrails for detached mod texture upload queue isolation."""

import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


@unittest.skipUnless(COMPILER, "requires a host C++ compiler")
class TexUploadIsolationTests(unittest.TestCase):
    def _compile_and_run(self, std_flag: str) -> None:
        src = ROOT / "tests/test_tex_upload_isolation.cpp"
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / f"test_tex_upload_isolation_{std_flag}"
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
            self.assertIn("OK: test_tex_upload_isolation", run.stdout)

    def test_policy_header_cpp17_and_cpp20(self) -> None:
        self._compile_and_run("c++17")
        self._compile_and_run("c++20")

    def test_present_engine_queue_isolation_and_lock_order(self) -> None:
        text = (ROOT / "source/main/reshade_addon/present/present_engine.cpp").read_text(encoding="utf-8")

        # Never introduce cross-queue GPU Wait() or extra upload pass/queue COM refs in present_engine.
        self.assertNotIn("->Wait(", text)
        self.assertNotIn("GameUploadPass", text)

        # EngineRedrawTick must hold g_engine_frame_mtx before Begin(false) and never drain detached textures.
        m_redraw = re.search(r"void EngineRedrawTick\([^)]*\)\s*\{(.*?)\n\}", text, re.S)
        self.assertIsNotNone(m_redraw)
        redraw_body = m_redraw.group(1)
        lock_pos = redraw_body.find("g_engine_frame_mtx")
        begin_pos = redraw_body.find("g_present_pass.Begin(")
        self.assertGreaterEqual(lock_pos, 0)
        self.assertGreater(begin_pos, lock_pos)
        self.assertIn("g_present_pass.Begin(/*wait_if_busy=*/false, /*profile_gpu=*/false)", redraw_body)
        self.assertIn("FlushPendingUploads(present_cl, /*allow_detached_world=*/false)", redraw_body)

        # PresentPass::Submit must check Signal failure.
        self.assertIn("const HRESULT  sig_hr = game_queue->Signal(", text)
        self.assertIn("if (FAILED(sig_hr))", text)

        # EngineFrameTick must gate detached uploads via ShouldDrainDetachedOnEngineFrame + Commit/Abort.
        self.assertIn("ShouldDrainDetachedOnEngineFrame(", text)
        self.assertIn("CommitDetachedUploadsOnFence(", text)
        self.assertIn("AbortRecordedDetachedUploads(", text)

        # Direct GameQueue detached drain must be non-blocking, lock-isolated, and wired on ExecuteCommandLists.
        self.assertIn("ShouldDrainDetachedOnGameExecute(", text)
        self.assertIn("FlushDetachedUploadsOnly(", text)
        m_drain = re.search(r"static void DrainDetachedUploadsOnGameQueueBody\([^)]*\)\s*\{(.*?)\n\}", text, re.S)
        self.assertIsNotNone(m_drain)
        drain_body = m_drain.group(1)
        self.assertNotIn("g_engine_frame_mtx", drain_body)
        self.assertNotIn("EngineLock", drain_body)
        self.assertNotIn("PortApi::", drain_body)
        self.assertNotIn("WaitForFence", drain_body)
        self.assertIn("try_to_lock", drain_body)
        self.assertIn("CommitDetachedUploadsOnFence(", drain_body)
        self.assertIn("AbortRecordedDetachedUploads(", drain_body)

        addon = (ROOT / "source/main/reshade_addon/wwmi_addon.cpp").read_text(encoding="utf-8")
        self.assertIn("MigotoPort::HasQueuedDetachedUploads()", addon)
        self.assertIn("DrainDetachedUploadsOnGameQueue(queue)", addon)
        shut_pos = addon.find("ShutdownDetachedUploadPass();")
        up_shut_pos = addon.find("MigotoPort::UploadDeviceShutdown();")
        self.assertGreaterEqual(shut_pos, 0)
        self.assertGreater(up_shut_pos, shut_pos)

    def test_steady_state_no_retry_or_self_rearm_storms(self) -> None:
        port_vars = (ROOT / "source/main/reshade_addon/migoto/port_vars.cpp").read_text(encoding="utf-8")
        self.assertNotIn("RevertDeferredTextureFailure", port_vars)
        self.assertNotIn("RtMarkHybridNamedSrvPending", port_vars)

        m_clear = re.search(r"void ClearDeferredTexturePending\([^)]*\)\s*\{(.*?)\n\}", port_vars, re.S)
        self.assertIsNotNone(m_clear)
        clear_body = m_clear.group(1)
        self.assertNotIn("substantiated = false", clear_body)
        self.assertNotIn("BumpSelectionInputs", clear_body)

        tex_mod = (ROOT / "source/main/reshade_addon/textures/texture_module.cpp").read_text(encoding="utf-8")
        m_pub = re.search(r"void RtPublishPendingHybridNamedTextures\(\)\s*\{(.*?)\n\}", tex_mod, re.S)
        self.assertIsNotNone(m_pub)
        self.assertNotIn("BumpPublishedTextureEpoch", m_pub.group(1))

        tex_defer = (ROOT / "source/main/reshade_addon/textures/tex_defer.cpp").read_text(encoding="utf-8")
        self.assertIn("ScopedDetachedWorldUpload", tex_defer)
        self.assertIn("PublishDeferredTextureForGeneration", tex_defer)
        self.assertIn("ClearDeferredTexturePending", tex_defer)


if __name__ == "__main__":
    unittest.main()
