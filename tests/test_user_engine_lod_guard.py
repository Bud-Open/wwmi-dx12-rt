#!/usr/bin/env python3
"""Unit and Wine CLI tests for lossless, ledger-backed UserEngine.ini LOD0 guard and cutout-neutralizer filtering."""
from __future__ import annotations

import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts/runtime"))

import installer_core as core  # noqa: E402

SETUP_EXE = ROOT / "payload/artifacts/stage5/WWMI-DX12-RT-Setup.exe"


def _load_runtime_module(name: str, filename: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / "scripts/runtime" / filename)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _make_game_tree(root: Path, name: str = "WuWa") -> Path:
    win64 = root / name / "Client/Binaries/Win64"
    win64.mkdir(parents=True, exist_ok=True)
    (win64 / core.TARGET_SHIPPING_EXE).write_bytes(b"MZ-stub")
    (root / name / "Client/Config").mkdir(parents=True, exist_ok=True)
    return win64


def _make_wwmi_tree(root: Path, name: str = "WWMI") -> Path:
    wwmi = root / name
    (wwmi / "Core/WWMI").mkdir(parents=True, exist_ok=True)
    (wwmi / "Mods").mkdir(parents=True, exist_ok=True)
    (wwmi / "d3dx.ini").write_text("[Include]\n", encoding="utf-8")
    (wwmi / "Core/WWMI/WuWa-Model-Importer.ini").write_text("; ok\n", encoding="utf-8")
    return wwmi


def _populate_payload(target: Path, version: str, commit: str, host_bytes: bytes) -> Path:
    target.mkdir(parents=True, exist_ok=True)
    for rel in core.REQUIRED_PAYLOAD:
        p = target / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        if rel == "host/ReShade64-game-forward.dll":
            p.write_bytes(host_bytes)
        else:
            p.write_bytes(f"{version}:{rel}".encode("utf-8"))
    (target / "seed").mkdir(parents=True, exist_ok=True)
    (target / "seed/wwmi_dx12_seed.texlook").write_bytes(b"SEED-" + version.encode("utf-8"))
    (target / "BUILD-PROVENANCE.json").write_text(
        json.dumps({"version": version, "repository_commit": commit, "working_tree_dirty": False}, indent=2) + "\n",
        encoding="utf-8",
    )
    return target


def _to_wine_path(p: Path) -> str:
    return "Z:" + str(p.resolve()).replace("/", "\\")


class InstallerCoreUserEngineLodGuardTests(unittest.TestCase):
    def test_create_refresh_upgrade_rollback_and_uninstall_lifecycle(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            win64 = _make_game_tree(root)
            wwmi = _make_wwmi_tree(root)
            base_a = _populate_payload(root / "base-a", "v1.0.10", "aaaa111", b"HOST-A")
            base_b = _populate_payload(root / "base-b", "v1.0.11", "bbbb222", b"HOST-B")
            stage = root / "staging"
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"
            self.assertFalse(ue_ini.exists())

            # 1) Fresh install creates UserEngine.ini and records action=created
            res_a = core.install_mount(
                base_a, win64, wwmi, base_a,
                platform_kind="linux-proton",
                staging_root=stage,
                check_processes=False,
            )
            self.assertTrue(ue_ini.is_file())
            txt = ue_ini.read_text(encoding="utf-8")
            self.assertIn("[ConsoleVariables]", txt)
            self.assertIn("r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165", txt)
            guard_a = res_a["user_engine_lod_guard"]
            self.assertEqual(guard_a["action"], "created")
            self.assertTrue(guard_a["created_section"])

            # 2) In-place refresh inherits action=created (does not downgrade to untouched)
            res_refresh = core.install_mount(
                base_a, win64, wwmi, base_a,
                platform_kind="linux-proton",
                staging_root=stage,
                check_processes=False,
            )
            self.assertEqual(res_refresh["user_engine_lod_guard"]["action"], "created")

            # 3) Side-by-side upgrade A -> B inherits action=created
            res_b = core.install_mount(
                base_b, win64, wwmi, base_b,
                platform_kind="linux-proton",
                staging_root=stage,
                check_processes=False,
                migrate_from=base_a,
            )
            self.assertEqual(res_b["user_engine_lod_guard"]["action"], "created")

            # 4) Side-by-side rollback B -> A preserves guard on A
            core.rollback_mount(
                base_b,
                staging_root=stage,
                check_processes=False,
            )
            led_a = core.load_install_ledger(base_a)
            assert led_a is not None
            self.assertEqual(led_a["user_engine_lod_guard"]["action"], "created")

            # 5) Full uninstall stages created UserEngine.ini cleanly
            un = core.uninstall_mount(base_a, staging_root=stage, check_processes=False)
            self.assertEqual(un["state"], "uninstalled")
            self.assertFalse(ue_ini.exists())
            self.assertEqual(un["user_engine_lod_guard_reverted"]["status"], "staged")

    def test_lossless_append_and_revert_preserves_bom_crlf_and_user_cvars(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            win64 = _make_game_tree(root)
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"
            orig = (
                b"\xef\xbb\xbf; user tuning\r\n"
                b"[ConsoleVariables]\r\n"
                b"r.Tonemapper.Sharpen=0.6\r\n"
                b"\r\n"
                b"[SystemSettings]\r\n"
                b"r.MaxAnisotropy=16\r\n"
            )
            ue_ini.write_bytes(orig)

            guard = core.apply_user_engine_lod_guard(win64, default_crlf=True)
            assert guard is not None
            self.assertEqual(guard["action"], "appended_key")
            self.assertFalse(guard["created_section"])
            after = ue_ini.read_bytes()
            self.assertTrue(after.startswith(b"\xef\xbb\xbf"))
            self.assertIn(b"r.Tonemapper.Sharpen=0.6\r\n", after)
            self.assertIn(b"r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165\r\n", after)
            self.assertIn(b"[SystemSettings]\r\nr.MaxAnisotropy=16\r\n", after)

            reverted = core.revert_user_engine_lod_guard(win64, guard, root / "staging")
            assert reverted is not None
            self.assertEqual(reverted["status"], "reverted_key")
            self.assertEqual(ue_ini.read_bytes(), orig)

    def test_append_new_section_and_clean_section_removal(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            win64 = _make_game_tree(root)
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"
            orig = b"[SystemSettings]\nr.MaxAnisotropy=16\n"
            ue_ini.write_bytes(orig)

            guard = core.apply_user_engine_lod_guard(win64)
            assert guard is not None
            self.assertEqual(guard["action"], "appended_key")
            self.assertTrue(guard["created_section"])
            self.assertIn("[ConsoleVariables]\nr.Kuro.SkeletalMesh.DistanceLODBaseFOV=165\n", ue_ini.read_text("utf-8"))

            reverted = core.revert_user_engine_lod_guard(win64, guard, root / "staging")
            assert reverted is not None
            self.assertEqual(reverted["status"], "reverted_key")
            self.assertEqual(ue_ini.read_bytes(), orig)

    def test_respects_existing_or_user_customized_lod_value(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            win64 = _make_game_tree(root)
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"
            custom = b"[ConsoleVariables]\nr.Kuro.SkeletalMesh.DistanceLODBaseFOV=180\n"
            ue_ini.write_bytes(custom)

            # Pre-existing value is never overwritten
            guard = core.apply_user_engine_lod_guard(win64)
            assert guard is not None
            self.assertEqual(guard["action"], "untouched")
            self.assertEqual(ue_ini.read_bytes(), custom)
            self.assertIsNone(core.revert_user_engine_lod_guard(win64, guard, root / "staging"))
            self.assertEqual(ue_ini.read_bytes(), custom)

            # If we created the file and user later customized 165 -> 175, revert preserves user's 175
            ue_ini.unlink()
            created_guard = core.apply_user_engine_lod_guard(win64)
            assert created_guard is not None
            self.assertEqual(created_guard["action"], "created")
            ue_ini.write_text("[ConsoleVariables]\nr.Kuro.SkeletalMesh.DistanceLODBaseFOV=175\n", encoding="utf-8")
            rev = core.revert_user_engine_lod_guard(win64, created_guard, root / "staging")
            assert rev is not None
            self.assertEqual(rev["status"], "preserved_user_modified")
            self.assertIn("=175", ue_ini.read_text("utf-8"))

            # If we created the file and user later added another CVar, uninstall strips only our 165 and keeps the file
            ue_ini.write_text(
                "[ConsoleVariables]\nr.Kuro.SkeletalMesh.DistanceLODBaseFOV=165\nr.CustomFlag=1\n",
                encoding="utf-8",
            )
            rev2 = core.revert_user_engine_lod_guard(win64, created_guard, root / "staging")
            assert rev2 is not None
            self.assertEqual(rev2["status"], "reverted_key")
            self.assertTrue(ue_ini.is_file())
            txt2 = ue_ini.read_text("utf-8")
            self.assertNotIn("DistanceLODBaseFOV", txt2)
            self.assertIn("r.CustomFlag=1", txt2)

    def test_ignores_flat_dir_and_symlinks(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            flat = root / "Win64"
            flat.mkdir()
            self.assertIsNone(core.user_engine_ini_path(flat))
            self.assertIsNone(core.apply_user_engine_lod_guard(flat))

            win64 = _make_game_tree(root, "SymWuWa")
            outside = root / "outside.ini"
            outside.write_text("[ConsoleVariables]\n", encoding="utf-8")
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"
            ue_ini.symlink_to(outside)
            self.assertIsNone(core.user_engine_ini_path(win64))


class LinuxDeployRecoverLodGuardTests(unittest.TestCase):
    def test_deploy_and_recover_created_and_appended_user_engine_ini(self) -> None:
        deploy_mod = _load_runtime_module("wwmi_deploy_lod_test", "wwmi-stage5-native-host-deploy.py")
        recover_mod = _load_runtime_module("wwmi_recover_lod_test", "wwmi-stage5-native-host-recover.py")

        # These Linux scripts inspect /proc, which doesn't exist on Windows.
        # Keep the file, ledger and recovery code real on both hosts.
        if sys.platform == "win32":
            idle = {
                "cmdline_readable": 1, "cmdline_unreadable": 0, "visible_pid_count": 1,
                "namespace_scoped": False, "detection_complete": True, "detected": [],
            }
            for module in (deploy_mod, recover_mod):
                scan = patch.object(module, "process_scan", return_value=idle)
                scan.start()
                self.addCleanup(scan.stop)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            pkg = root / "pkg"
            for _, origin in deploy_mod.CANDIDATE_PLAN:
                if origin:
                    p = pkg / origin
                    p.parent.mkdir(parents=True, exist_ok=True)
                    p.write_bytes(b"stub")
            wwmi = _make_wwmi_tree(root)
            staging = root / "staging"

            # Case 1: absent UserEngine.ini -> created on deploy, staged on recover
            win1 = _make_game_tree(root, "Game1")
            ue1 = win1.parent.parent / "Config/UserEngine.ini"
            res1 = root / "res1"
            self.assertEqual(deploy_mod.deploy(pkg, res1, False, win64=win1, profile="candidate", wwmi_tree=wwmi), 0)
            self.assertTrue(ue1.is_file())
            self.assertIn("r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165", ue1.read_text("utf-8"))
            rec1 = json.loads((res1 / "deploy-manifest.json").read_text("utf-8"))
            self.assertEqual(rec1["user_engine_lod_guard"]["action"], "created")

            self.assertEqual(recover_mod.stage(res1, "batch-case1", False, staging_root=staging), 0)
            self.assertFalse(ue1.exists())
            self.assertTrue((staging / "batch-case1/Client/Config/UserEngine.ini").is_file())

            # Case 2: pre-existing UserEngine.ini -> lossless append on deploy, exact line revert on recover
            win2 = _make_game_tree(root, "Game2")
            ue2 = win2.parent.parent / "Config/UserEngine.ini"
            orig2 = b"[ConsoleVariables]\nr.ShadowQuality=3\n"
            ue2.write_bytes(orig2)
            res2 = root / "res2"
            self.assertEqual(deploy_mod.deploy(pkg, res2, False, win64=win2, profile="candidate", wwmi_tree=wwmi), 0)
            self.assertIn("r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165", ue2.read_text("utf-8"))
            self.assertIn("r.ShadowQuality=3", ue2.read_text("utf-8"))
            self.assertEqual(recover_mod.stage(res2, "batch-case2", False, staging_root=staging), 0)
            self.assertEqual(ue2.read_bytes(), orig2)


@unittest.skipUnless(shutil.which("wine") and SETUP_EXE.is_file(), "Requires wine and built WWMI-DX12-RT-Setup.exe")
class Win32SetupLodGuardWineTests(unittest.TestCase):
    def run_setup(self, exe: Path, args: list[str], wineprefix: Path) -> subprocess.CompletedProcess[str]:
        env = dict(os.environ)
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("DISPLAY", None)
        env["WINEDEBUG"] = "-all"
        env["WINEPREFIX"] = str(wineprefix)
        return subprocess.run(["wine", str(exe), *args], env=env, capture_output=True, text=True, timeout=60)

    def test_win32_cli_install_and_uninstall_lod_guard(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            wineprefix = root / "pfx"
            win64 = _make_game_tree(root, "WinWuWa")
            wwmi = _make_wwmi_tree(root, "WinWWMI")
            base = _populate_payload(root / "WinBase", "v1.0.10", "cccc333", b"WIN-HOST-A")
            exe_copy = base / "WWMI-DX12-RT-Setup.exe"
            shutil.copy2(SETUP_EXE, exe_copy)
            ue_ini = win64.parent.parent / "Config/UserEngine.ini"

            # 1) Create on fresh install, remove to staging on uninstall
            r_in = self.run_setup(exe_copy, ["--cli", "install", "--lang", "en", "--game", _to_wine_path(win64), "--wwmi", _to_wine_path(wwmi)], wineprefix)
            self.assertEqual(r_in.returncode, 0, msg=r_in.stdout + r_in.stderr)
            self.assertTrue(ue_ini.is_file())
            self.assertIn("r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165", ue_ini.read_text("utf-8"))
            led = json.loads((base / "runtime/install-ledger.json").read_text(encoding="utf-8"))
            self.assertEqual(led["user_engine_lod_guard"]["action"], "created")
            self.assertTrue(led["user_engine_lod_guard"]["created_section"])

            r_un = self.run_setup(exe_copy, ["--cli", "uninstall", "--lang", "en"], wineprefix)
            self.assertEqual(r_un.returncode, 0, msg=r_un.stdout + r_un.stderr)
            self.assertFalse(ue_ini.exists())

            # 2) Lossless append & revert on pre-existing user UserEngine.ini
            orig = b"[ConsoleVariables]\r\nr.Tonemapper.Sharpen=0.5\r\n"
            ue_ini.write_bytes(orig)
            r_in2 = self.run_setup(exe_copy, ["--cli", "install", "--lang", "en", "--game", _to_wine_path(win64), "--wwmi", _to_wine_path(wwmi)], wineprefix)
            self.assertEqual(r_in2.returncode, 0, msg=r_in2.stdout + r_in2.stderr)
            self.assertIn(b"r.Kuro.SkeletalMesh.DistanceLODBaseFOV=165\r\n", ue_ini.read_bytes())
            self.assertIn(b"r.Tonemapper.Sharpen=0.5\r\n", ue_ini.read_bytes())
            r_un2 = self.run_setup(exe_copy, ["--cli", "uninstall", "--lang", "en"], wineprefix)
            self.assertEqual(r_un2.returncode, 0, msg=r_un2.stdout + r_un2.stderr)
            self.assertEqual(ue_ini.read_bytes(), orig)


class TexStructCutoutGuardRegressionTests(unittest.TestCase):
    def test_cutout_neutralizer_excluded_from_observed_lods_and_visual_adapt(self) -> None:
        src = (ROOT / "source/main/reshade_addon/textures/tex_struct_fallback.hpp").read_text(encoding="utf-8")
        # 1) Pass 1 skips RecordObservedLod when cached/matched entry is a cutout neutralizer
        self.assertIn("if (!matched_is_cutout && !ds.is_cutout && ds.vis_key", src)
        # 2) RecordCutoutNeutralized purges stale observed_lods_ entries for that hash
        self.assertIn("observed_lods_.find(DmCompKey(dm, comp))", src)
        # 3) RunCompVisualAdapt filters TexLookIsCutoutMask(e.lod) before solving and before publishing
        self.assertIn("TexLookIsCutoutMask(e.lod)", src)
        self.assertIn("|| TexLookIsCutoutMask(lod))", src)


if __name__ == "__main__":
    unittest.main()
