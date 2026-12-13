#!/usr/bin/env python3
"""End-to-end Wine CLI tests for Windows WWMI-DX12-RT-Setup.exe slot self-update and rollback."""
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

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import installer_core as core  # noqa: E402

SETUP_EXE = ROOT / "payload/artifacts/stage5/WWMI-DX12-RT-Setup.exe"


def load_package_release():
    spec = importlib.util.spec_from_file_location("package_release_wsu_test", ROOT / "scripts/package_release.py")
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def populate_win_release_dir(target: Path, version: str, commit: str, host_bytes: bytes) -> Path:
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


def to_wine_path(p: Path) -> str:
    return "Z:" + str(p.resolve()).replace("/", "\\")


@unittest.skipUnless(shutil.which("wine") and SETUP_EXE.is_file(), "Requires wine and built WWMI-DX12-RT-Setup.exe")
class Win32SelfUpdateWineTests(unittest.TestCase):
    def run_setup(self, exe: Path, args: list[str], wineprefix: Path) -> subprocess.CompletedProcess[str]:
        env = dict(os.environ)
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("DISPLAY", None)
        env["WINEDEBUG"] = "-all"
        env["WINEPREFIX"] = str(wineprefix)
        return subprocess.run(
            ["wine", str(exe), *args],
            env=env,
            capture_output=True,
            text=True,
            timeout=60,
        )

    def test_wine_legacy_rollback_prepares_target_before_switching_mount(self) -> None:
        with tempfile.TemporaryDirectory(prefix="wwmi-win-rollback-") as tmp:
            case = Path(tmp)
            wp = case / "wineprefix"
            wp.mkdir()
            win64 = case / "Game/Client/Binaries/Win64"
            win64.mkdir(parents=True)
            (win64 / core.TARGET_SHIPPING_EXE).touch()
            wwmi = core.init_wwmi_skeleton(case / "WWMI")
            legacy = populate_win_release_dir(case / "OldA", "v1.0.2", "a" * 40, b"HOST_A")
            (legacy / "wwmi_dx12.ini").write_text(
                f"[wwmi-dx12]\nwwmi_dir={to_wine_path(wwmi)}\n", encoding="utf-8",
            )
            base = populate_win_release_dir(case / "ActiveB", "v1.0.5", "b" * 40, b"HOST_B")
            exe = base / "WWMI-DX12-RT-Setup.exe"
            shutil.copy2(SETUP_EXE, exe)
            install = self.run_setup(exe, [
                "--cli", "install", "--lang", "en",
                "--game", to_wine_path(win64), "--wwmi", to_wine_path(wwmi),
            ], wp)
            self.assertEqual(install.returncode, 0, install.stdout + install.stderr)
            ledger = base / "runtime/install-ledger.json"
            self.assertEqual(json.loads(ledger.read_bytes())["state"], "installed")
            active = [ledger, win64 / "dxgi.dll", win64 / "ReShade.ini"]
            original = [path.read_bytes() for path in active]

            # A valid legacy folder may have no ledger. If the ledger directory
            # cannot be prepared, B must remain fully installed, not rolling_back.
            args = ["--cli", "rollback", "--lang", "en", "--to", to_wine_path(legacy)]
            runtime = legacy / "runtime"
            self.assertFalse(runtime.exists())
            runtime.write_bytes(b"not a directory")
            denied = self.run_setup(exe, args, wp)
            self.assertEqual(denied.returncode, 1, denied.stdout + denied.stderr)
            self.assertEqual(runtime.read_bytes(), b"not a directory")
            changed = [p.name for p, old in zip(active, original) if not p.is_file() or p.read_bytes() != old]
            self.assertEqual(changed, [], denied.stdout + denied.stderr)

            # With the obstruction moved aside, rollback must create A's ledger.
            runtime.rename(case / "obstruction")
            result = self.run_setup(exe, args, wp)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(json.loads((runtime / "install-ledger.json").read_bytes())["state"], "installed")
            self.assertEqual(json.loads(ledger.read_bytes())["state"], "uninstalled")
            self.assertEqual((win64 / "dxgi.dll").read_bytes(), b"HOST_A")
            self.assertIn(to_wine_path(legacy), (win64 / "ReShade.ini").read_text(encoding="utf-8"))

    def test_wine_slot_self_update_tamper_reject_prefs_and_rollback(self) -> None:
        pkg = load_package_release()
        with tempfile.TemporaryDirectory(prefix="wwmi-win-su-") as tmp:
            case = Path(tmp)
            wp = case / "wineprefix"
            wp.mkdir()
            win64 = case / "Game/Wuthering Waves Game/Client/Binaries/Win64"
            win64.mkdir(parents=True)
            (win64 / core.TARGET_SHIPPING_EXE).write_bytes(b"MZ_FAKE_GAME")
            wwmi = case / "WWMI"
            core.init_wwmi_skeleton(wwmi)

            base = populate_win_release_dir(case / "InstallRoot", "v1.0.5", "11111111" * 5, b"WIN_HOST_V105")
            exe = base / "WWMI-DX12-RT-Setup.exe"
            shutil.copy2(SETUP_EXE, exe)

            # 1. Initial install v1.0.5
            r_ins = self.run_setup(exe, [
                "--cli", "install", "--lang", "en",
                "--game", to_wine_path(win64),
                "--wwmi", to_wine_path(wwmi),
            ], wp)
            self.assertEqual(r_ins.returncode, 0, r_ins.stdout + r_ins.stderr)
            self.assertEqual((win64 / "dxgi.dll").read_bytes(), b"WIN_HOST_V105")

            # Add user third-party add-on + custom preset in external ReShade.ini
            (base / "reshade-addons/RenoDX.addon64").write_bytes(b"USER_RENODX_WIN")
            ext_rs = base / "ReShade.ini"
            ext_rs.write_text(ext_rs.read_text(encoding="utf-8") + "\r\n[GENERAL]\r\nPresetPath=UserPreset.ini\r\n", encoding="utf-8")
            orig_stub = (win64 / "ReShade.ini").read_bytes()

            # 2. Build real v1.0.6 ZIP + update-manifest.json
            rel6 = populate_win_release_dir(case / "pkg/WWMI-DX12-RT-win64", "v1.0.6", "22222222" * 5, b"WIN_HOST_V106")
            zip6 = case / "WWMI-DX12-RT-win64.zip"
            pkg.make_zip(rel6, zip6)
            manifest6 = pkg.build_update_manifest(
                {"version": "v1.0.6", "repository_commit": "22222222" * 5},
                {"win-x64": pkg.build_asset_manifest_entry(rel6, zip6, "zip")},
            )
            mpath = case / "update-manifest.json"
            pkg.write_update_manifest(manifest6, mpath)

            # 3. Apply verified local update via Win32 Setup CLI (mini_unzip + BCrypt + SwitchBaseRootSlot)
            r_upd = self.run_setup(exe, [
                "--cli", "apply-local-update", "--lang", "en",
                "--manifest", to_wine_path(mpath),
                "--archive", to_wine_path(zip6),
            ], wp)
            self.assertEqual(r_upd.returncode, 0, r_upd.stdout + r_upd.stderr)
            self.assertIn("CLI_OK:", r_upd.stdout)
            self.assertEqual((win64 / "dxgi.dll").read_bytes(), b"WIN_HOST_V106")
            self.assertEqual((win64 / "ReShade.ini").read_bytes(), orig_stub)
            self.assertEqual((base / "reshade-addons/RenoDX.addon64").read_bytes(), b"USER_RENODX_WIN")
            rs_after = ext_rs.read_text(encoding="utf-8")
            self.assertIn("PresetPath=UserPreset.ini", rs_after)
            self.assertIn("AddonPath=versions\\v1.0.6-22222222\\reshade-addons,reshade-addons", rs_after)

            led = json.loads((base / "runtime/install-ledger.json").read_text(encoding="utf-8"))
            self.assertEqual(led["installed_version"], "v1.0.6")
            self.assertEqual(led["active_slot"], "versions/v1.0.6-22222222")
            self.assertEqual(led["previous_slot"], "")
            self.assertEqual(led["previous_version"], "v1.0.5")

            # 3b. Drop an unverified rogue addon inside the managed slot and re-apply same v1.0.6:
            # MUST reject slot reuse, replace with clean slot, AND preserve previous_slot="" (v1.0.5)!
            rogue = base / "versions/v1.0.6-22222222/reshade-addons/rogue.addon64"
            rogue.write_bytes(b"ROGUE_WIN")
            r_idem = self.run_setup(exe, [
                "--cli", "apply-local-update", "--lang", "en",
                "--manifest", to_wine_path(mpath),
                "--archive", to_wine_path(zip6),
            ], wp)
            self.assertEqual(r_idem.returncode, 0, r_idem.stdout + r_idem.stderr)
            self.assertFalse(rogue.exists())
            led_idem = json.loads((base / "runtime/install-ledger.json").read_text(encoding="utf-8"))
            self.assertEqual(led_idem["previous_slot"], "")
            self.assertEqual(led_idem["previous_version"], "v1.0.5")

            # 4. Tampered archive MUST be rejected and keep v1.0.6 intact
            bad_zip = case / "tampered.zip"
            bad_bytes = bytearray(zip6.read_bytes())
            bad_bytes[-1] ^= 0xFF
            bad_zip.write_bytes(bytes(bad_bytes))
            r_bad = self.run_setup(exe, [
                "--cli", "apply-local-update", "--lang", "en",
                "--manifest", to_wine_path(mpath),
                "--archive", to_wine_path(bad_zip),
            ], wp)
            self.assertNotEqual(r_bad.returncode, 0)
            self.assertEqual((win64 / "dxgi.dll").read_bytes(), b"WIN_HOST_V106")

            # 5. Toggle auto-check preference off -> on
            r_off = self.run_setup(exe, ["--cli", "auto-check", "--mode", "off"], wp)
            self.assertEqual(r_off.returncode, 0, r_off.stdout + r_off.stderr)
            self.assertIn("auto_check=off", r_off.stdout)
            r_on = self.run_setup(exe, ["--cli", "auto-check", "--mode", "on"], wp)
            self.assertEqual(r_on.returncode, 0, r_on.stdout + r_on.stderr)
            self.assertIn("auto_check=on", r_on.stdout)

            # 6. One-click slot rollback v1.0.6 -> v1.0.5
            r_rb = self.run_setup(exe, ["--cli", "rollback", "--lang", "en"], wp)
            self.assertEqual(r_rb.returncode, 0, r_rb.stdout + r_rb.stderr)
            self.assertIn("CLI_OK:", r_rb.stdout)
            self.assertEqual((win64 / "dxgi.dll").read_bytes(), b"WIN_HOST_V105")
            self.assertEqual((base / "reshade-addons/RenoDX.addon64").read_bytes(), b"USER_RENODX_WIN")
            rs_rb = ext_rs.read_text(encoding="utf-8")
            self.assertIn("AddonPath=reshade-addons", rs_rb)
            self.assertNotIn("versions\\", rs_rb)
            self.assertIn("PresetPath=UserPreset.ini", rs_rb)

    def test_wine_check_update_renders_localized_release_notes(self) -> None:
        pkg = load_package_release()
        with tempfile.TemporaryDirectory(prefix="wwmi-win-notes-") as tmp:
            case = Path(tmp)
            wp = case / "wineprefix"
            wp.mkdir()
            base = populate_win_release_dir(case / "InstallRoot", "v1.0.9", "11111111" * 5, b"WIN_HOST_V109")
            exe = base / "WWMI-DX12-RT-Setup.exe"
            shutil.copy2(SETUP_EXE, exe)

            rel10 = populate_win_release_dir(case / "pkg/WWMI-DX12-RT-win64", "v1.0.10", "44444444" * 5, b"WIN_HOST_V1010")
            zip10 = case / "WWMI-DX12-RT-win64.zip"
            pkg.make_zip(rel10, zip10)
            manifest10 = pkg.build_update_manifest(
                {"version": "v1.0.10", "repository_commit": "44444444" * 5},
                {"win-x64": pkg.build_asset_manifest_entry(rel10, zip10, "zip")},
                notes_zh="- 新增双语更新说明展示\n- 支持长更新日志自动滚动",
                notes_en="- Show bilingual changelog in update prompt\n- Scroll long release notes cleanly",
            )
            mpath = case / "update-manifest.json"
            pkg.write_update_manifest(manifest10, mpath)

            # 1. Chinese CLI check-update shows Chinese notes
            r_zh = self.run_setup(exe, [
                "--cli", "check-update", "--lang", "zh",
                "--manifest", to_wine_path(mpath),
            ], wp)
            self.assertEqual(r_zh.returncode, 0, r_zh.stdout + r_zh.stderr)
            self.assertIn("更新内容：", r_zh.stdout)
            self.assertIn("新增双语更新说明展示", r_zh.stdout)
            self.assertNotIn("Show bilingual changelog", r_zh.stdout)

            # 2. English CLI check-update shows English notes with ZERO Chinese characters leaked
            r_en = self.run_setup(exe, [
                "--cli", "check-update", "--lang", "en",
                "--manifest", to_wine_path(mpath),
            ], wp)
            self.assertEqual(r_en.returncode, 0, r_en.stdout + r_en.stderr)
            self.assertIn("What's New:", r_en.stdout)
            self.assertIn("Show bilingual changelog in update prompt", r_en.stdout)
            self.assertFalse(
                any("\u4e00" <= ch <= "\u9fff" for ch in r_en.stdout),
                f"Chinese characters leaked in English check-update output:\n{r_en.stdout}",
            )

            # 3. Legacy manifest without notes_zh / notes_en still parses cleanly
            legacy_m = dict(manifest10)
            legacy_m.pop("notes_zh", None)
            legacy_m.pop("notes_en", None)
            legacy_path = case / "legacy-manifest.json"
            pkg.write_update_manifest(legacy_m, legacy_path)
            r_leg = self.run_setup(exe, [
                "--cli", "check-update", "--lang", "en",
                "--manifest", to_wine_path(legacy_path),
            ], wp)
            self.assertEqual(r_leg.returncode, 0, r_leg.stdout + r_leg.stderr)
            self.assertNotIn("What's New:", r_leg.stdout)
            self.assertIn("A newer version is available!", r_leg.stdout)


if __name__ == "__main__":
    unittest.main()
