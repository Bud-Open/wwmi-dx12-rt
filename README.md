# WWMI-DX12-RT

**English** | [简体中文](./README.zh-CN.md)

[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](./LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%2F%20SteamOS-informational)](#quick-start--uninstall)
[![Graphics API](https://img.shields.io/badge/API-DirectX%2012%20%2B%20DXR-success)](#texture-pack--graphics-settings-compatibility)

An open-source WWMI-compatible DX12 runtime and installer for *Wuthering Waves*, built on [wwmi-dx12](https://github.com/lekarsenten/wwmi-dx12) and [ReShade](https://github.com/crosire/reshade). It loads supported WWMI character mods with hardware ray tracing off or on. **DX12 is required; ray tracing, frame generation and UHD are optional.** The project ships runtime components and setup tools, not game assets or character mods.

Current release: [v1.0.11](https://github.com/Bud-Open/wwmi-dx12-rt/releases/tag/v1.0.11).

## Key Features

- **DX12 raster and hardware ray tracing:** The RT pack adds hybrid raster and DXR support for compatible mod draws. If a replacement cannot be selected safely, affected passes can use the original game draw; a mod that looks right in the main view may still use original geometry in some RT effects.
- **WWMI mod loading and texture matching:** Use an existing WWMI tree with `d3dx.ini`, `Core/WWMI/` and `Mods/`. Route 3 uses texture structure and visual evidence to help recover matches after resource-pack or game updates. A23 enables supported `[Filter]` / `dHash` matching and WWMI 1.2.2 texture queries; it is on by default. Mods that depend on DX11-specific behavior can still need changes.
- **In-game controls:** `Home` opens ReShade; find **WWMI-DX12** in the add-ons panel. `F6` toggles A1 (bypass the add-on with RT off, disable mods with RT on). `F10` reloads mod definitions. **A4 Decensor** disables the close-camera fade on supported draws, including stock and modded characters. Since v1.0.10 it works with RT on or off; it is not a blur or mosaic filter.
- **External install and updates:** Setup mounts the paired `dxgi.dll` and a `ReShade.ini` redirect in `Client/Binaries/Win64/`. Add-ons, caches and diagnostic logs normally live in the external runtime folder. From v1.0.10, setup can also add the LOD0 helper in `Client/Config/UserEngine.ini` if the key is absent. It preserves an existing value and only reverts its own tracked change. The game plug-ins do not check for updates; Setup optionally checks GitHub, verifies the archive and can roll back when a previous slot or mount is available.

## Prerequisites

1. Run the game in **DirectX 12** mode. Leave **Launch with DX11** off and omit `-dx11`.
2. Use your existing WWMI folder, or create one with **Init Skeleton** in Setup (Linux CLI: `install --init-missing-wwmi`). For a new folder, copy `Core/` from [WWMI-Package](https://github.com/SpectrumQT/WWMI-Package) and put your skins in `Mods/`. If your mods need RabbitFX, use a single copy under `Mods/`.

## Texture Pack & Graphics Settings Compatibility

| Setting | What to expect |
|---|---|
| **UHD / HD** | Keep the resource pack you actually have installed. Use `-krqlv=uhd` only for an installed UHD pack. Known hashes can match directly; unmatched textures may be resolved by Route 3 or fall back to the game's textures. |
| **SD / low character detail** | Compatibility varies. Mods that target high-detail meshes may fail to match when the game switches to lower LODs. Keep character detail high when troubleshooting. |
| **RT / DLSS Frame Generation** | Use the game's graphics options. Availability and frame-generation modes depend on your game, GPU, driver and Proton version; the mod runtime does not unlock them. No custom DLSS environment variables are needed for mod loading. |

v1.0.11 fixes a first-load issue that could leave character mods invisible with RT on. Local tests on Linux/Proton with DX12, UHD and RT covered 11 mods on the character screen and front and back views of 9 of them in the open world. The Windows retest for Carlotta is tracked in [Issue #3](https://github.com/Bud-Open/wwmi-dx12-rt/issues/3). Mod compatibility can change with game updates, mod revisions and the scene or character form being drawn.

## Quick Start & Uninstall

Close the game before installing, updating, rolling back or uninstalling. Download and fully extract the portable archive from **[GitHub Releases](https://github.com/Bud-Open/wwmi-dx12-rt/releases)**:
- Windows: `WWMI-DX12-RT-win64.zip`
- Linux / SteamOS / Steam Deck: `WWMI-DX12-RT-linux.tar.gz`

### 1. Windows (Official Kuro Launcher & Steam)

1. Extract `WWMI-DX12-RT-win64.zip` to a fixed folder **outside** the game directory (for example `D:\Tools\WWMI-DX12-RT`—never extract directly into `Client\Binaries\Win64`).
2. Run **`WWMI-DX12-RT-Setup.exe`** from the extracted folder, alongside the packaged runtime files:
   - Auto-detects *Wuthering Waves* across the official Kuro Launcher and Steam libraries (click **Browse** for custom paths).
   - Confirm the detected WWMI folder (commonly `%AppData%\XXMI Launcher\WWMI`), or choose it manually. For a fresh folder, click **Init Skeleton** and copy `Core/` from WWMI-Package.
   - Click **Install & Enable**, then close the window once it reports success.
3. **Play**: Open the official **Kuro Launcher** or **Steam** as usual and start the game in **DirectX 12** mode.
4. **In-App Update, Side-by-Side Upgrade, Rollback & Uninstall**:
   - **In-App Seamless Update (`v1.0.5+`)**: Simply open `WWMI-DX12-RT-Setup.exe`; when a newer release is available, click **Update Now** on the banner (or run `WWMI-DX12-RT-Setup.exe --cli update`) to download, verify SHA-256, and switch version slots in place without moving folders or shortcuts.
   - **Side-by-Side Upgrade (incl. from `v1.0.2`–`v1.0.4`)**: Extract the new ZIP into a separate folder and run its `WWMI-DX12-RT-Setup.exe` to migrate eligible settings, caches and add-ons from the verified previous mount. The old folder stays in place.
   - **One-Click Rollback & Uninstall**: Use **More → Roll Back** (`--cli rollback`) if a previous version is available, or click **Uninstall** to remove the tracked mount files. Uninstall before moving to a different game install folder.

### 2. Linux / SteamOS / Steam Deck (Proton)

1. Extract `WWMI-DX12-RT-linux.tar.gz` to a fixed folder (for example `~/Tools/WWMI-DX12-RT`):
   ```bash
   # GUI wizard
   ./wwmi-dx12-setup gui

   # Or use the terminal instead of the GUI:
   ./wwmi-dx12-setup doctor
   ./wwmi-dx12-setup install
   ```
   For a fresh WWMI folder, add `--init-missing-wwmi` to `install`, then populate `Core/` and `Mods/`. Run `./wwmi-dx12-setup --help` for separate commands such as `check-update`, `update`, `rollback`, `uninstall` and `desktop-entry`.
2. **One-Time Steam Launch Options** (**Steam → Wuthering Waves → Properties → Launch Options**):
   - ASCII mod folder names:
     ```text
     WINEDLLOVERRIDES="dxgi=n,b" %command%
     ```
   - Non-ASCII / Chinese mod folder names: run `./wwmi-dx12-setup gui --proton-utf8-guard` (or pass `--proton-utf8-guard` to `install`) and copy the printed string into Steam Launch Options. Use the options generated for your install; keep the paths used by the optional `LD_PRELOAD` shim free of spaces and colons.
3. **Flatpak Steam Note**: Run `./wwmi-dx12-setup doctor`—if your external folder or `WWMI` tree lies outside Flatpak Steam's sandbox, `doctor` prints the exact `flatpak override --user --filesystem=...` command to grant access.
4. **Play**: Click **Play** directly in Steam.

---

## Troubleshooting & FAQ

- **Mods are missing:** Use DX12 and turn off any DX11 launch option. On Proton, check the `dxgi` override. Open the ReShade overlay with `Home`, find **WWMI-DX12**, confirm **A1** is unchecked and check the active-mod count. The green `DX12 Ray Tracing + Hybrid Raster active` line is expected only when the RT pack is active; mods also run with RT off. Verify that the selected WWMI folder contains `d3dx.ini`, `Core/WWMI/WuWa-Model-Importer.ini` and your `Mods/` directory.
- **An entire mod disappears only with RT on:** Close the game completely, update to v1.0.11 or later and restart with the same RT preset. If the mod is still missing, capture a startup log as described below.
- **A4 makes no difference:** Use v1.0.10 or later. Move the camera close enough for the stock fade to appear with A4 off, then switch A4 on in the same spot. The DX12 control is the **A4** checkbox, not RabbitFX's DX11 backslash shortcut. If the difference is still missing or the body disappears, follow the reporting steps below.
- **Some pieces look vanilla only with RT on:** If you changed the hybrid skinning mode to `exact`, first try `skin_mode=base` under `[wwmi-dx12]` in the active `wwmi_dx12.ini` and restart the game. With `exact`, a draw can keep the game's appearance when the required deformation data is unavailable. This is separate from A4.
- **Setup refuses to overwrite `dxgi.dll` or `ReShade.ini`:** Uninstall a previous mount through its original setup if available. Otherwise identify and back up the existing files before moving them. Keep the project's paired `dxgi.dll`; a stock ReShade DLL is not a drop-in replacement. Other `*.addon64` plug-ins can be placed in the external `reshade-addons/` folder, but compatibility varies. Temporarily disable them when isolating a conflict.
- **Some textures are wrong after a game or resource-pack update:** Route 3 can learn updated matches during gameplay. See [texture migration and seed tools](./tools/README.md) when the match stays wrong.
- **Logs and updates:** With a release install, look in the active external runtime root under `runtime/logs/` and `runtime/cache/`. On Linux, use `./wwmi-dx12-setup doctor` to identify the active mount. The game add-ons do not check for updates; Setup's GitHub checks can be turned off in **More → Auto-check updates on launch**, or with `./wwmi-dx12-setup auto-check off`.

When [reporting an issue](https://github.com/Bud-Open/wwmi-dx12-rt/issues), include the release version, Windows or Proton version, launcher, RT preset and frame-generation settings, resource pack, and whether the problem occurs on a stock or modded character. For mods, include the mod name and link if shareable.

**Capture a rendering log:** Enable **A2** and set **A3** to **1**. For RT-only problems, keep the affected preset and restart the game to capture mesh discovery from startup. Reproduce once, exit normally and attach the newest `wwmi_dx12_candidate-*.log` from `runtime/logs/`. You can redact personal paths.

Starting with **v1.0.11**, the paired add-ons include RT mesh discovery and match failures in that log even when ReShade logging is off. On **v1.0.10**, if a maintainer also asks for `ReShade.log`, close the game and temporarily set `Logging=1` under `[INSTALL]` in the **external installation folder's** `ReShade.ini` (not the game's `Win64` folder). After reproducing and exiting, collect `ReShade.log` next to that INI and the candidate log from the same run before launching again, then restore the original setting.

---

## Repository Layout & Module Licensing

```text
wwmi-dx12-rt/
├── source/
│   ├── host/            # [BSD-3-Clause] Derived from ReShade: D3D12 AS/slot tracking, copy-merge, compute forwarding & sorted add-on loader
│   ├── main/            # [GPL-3.0] Derived from wwmi-dx12 + 3Dmigoto: external BasePath bootstrap, RT hybrid raster gate, Route 3 visual matcher
│   ├── client/          # [GPL-3.0] zz_wwmi_rt_pack DXR + hybrid raster consumer backend
│   ├── include/         # [GPL-3.0] Decoupled pure-POD ABI headers between host, main addon, and RT consumer
│   ├── shaders/rt_pack/ # [GPL-3.0] HLSL compute shaders for DXR skinning, SBT patching, and runtime discovery
│   └── linux/           # [GPL-3.0] Linux Wine UTF-8 filename preload shim (wine-filename-utf8.c)
├── tools/               # [GPL-3.0] Ledger installer core, Win32 GUI setup, Route 3 seed & hash-free migration tools
├── scripts/             # Build, packaging, upstream dependency bootstrap (bootstrap_deps.py), and Linux setup/dev scripts
├── tests/               # Unit tests & Wine Win32 installer smoke test
├── payload/licenses/    # Complete verbatim upstream and third-party license texts bundled with releases
├── LICENSE              # Repository-wide license (GNU GPL-3.0)
└── THIRD-PARTY-NOTICES.md # Full upstream provenance, change summary, and community credits
```

---

## Building from Source & Testing

This repository includes a self-contained `CMake + Ninja` build chain with zero proprietary `.obj` dependencies, supporting native Windows builds (see [the CI workflow](./.github/workflows/ci-build.yml)) and Linux cross-compilation:

- **Prerequisites**:
  - **Windows (Native)**: Visual Studio / MSVC Build Tools (with `ClangCL`), `CMake >= 3.23`, `Ninja`, `Python >= 3.10`.
  - **Linux (Cross-Compile)**: `clang-cl`, `lld-link`, `llvm-rc`, xwin Windows SDK (`cmake/toolchains/linux-clang-cl-xwin.cmake`), `CMake >= 3.23`, `Ninja`, `Python >= 3.10`.

```bash
# 1. Fetch pinned public upstream repositories into gitignored third_party/
#    (crosire/reshade @ 05c95f4a, lekarsenten/wwmi-dx12 @ ec837ef8, DirectXShaderCompiler v1.8.2502)
python3 scripts/bootstrap_deps.py

# 2. Build all targets from source:
#    - ReShade64-game-forward.dll (paired D3D12/DXGI host)
#    - wwmi_dx12.addon64          (main addon + migoto_engine; zero Nektra linkage)
#    - zz_wwmi_rt_pack.addon64    (DXR + hybrid raster consumer backend)
#    - WWMI-DX12-RT-Setup.exe     (zero-dependency native Win32 installer)
#    - lib/wine-filename-utf8.so  (Linux Wine UTF-8 preload shim; built automatically on Linux hosts)
python3 scripts/build.py

# 3. Run unit tests (including host C++ tests) and assemble portable archives + SHA256SUMS.txt + update-manifest.json
python3 -m unittest discover -s tests -v
python3 scripts/package_release.py --version vX.Y.Z # auto: win64+linux on Linux, win64 on Windows
python3 scripts/package_release.py --target win64   # or --target linux / --target all
```

### Shader & Reproducibility Notes

- `zz_wwmi_rt_pack` ships only the 10 compute shaders built from `source/shaders/rt_pack/*.hlsl` (compiled via pinned DXC on Windows; matching `.cso` used for Linux cross-builds). The 3 upstream base shaders (`Bc7Half`, `BufCopy`, `IbVbHash`) and PCRE2 10.30 (BSD) have their full matching source code in the pinned upstream checkout.
- The packages do not include game-captured DXIL. Packaged texture seed data can help initial matching; Route 3 also learns from textures observed during gameplay. When an RT replacement cannot be selected safely, the corresponding native work is retained.
- GLAD compiles from checked-in generated sources by default (no Jinja2 required); pass `-DWWMI_REGENERATE_GLAD=ON` with Jinja2 installed to regenerate.
- Every release archive embeds `BUILD-PROVENANCE.json` verified against `build-manifest.json`, recording the exact repository commit, clean-tree status, and pinned upstream revisions.

---

## License & Credits

- **Overall License**: This repository, all project-authored modules, and combined binary releases are licensed under the **[GNU General Public License v3.0 (`GPL-3.0`)](./LICENSE)**.
- **Upstream Component Licenses**:
  - `source/main/` is derived from [`lekarsenten/wwmi-dx12`](https://github.com/lekarsenten/wwmi-dx12) (`2026.10.4`) and [`SpectrumQT/3Dmigoto`](https://github.com/SpectrumQT/3Dmigoto) (XXMI branch) under `GPL-3.0`.
  - `source/host/` is derived from [`crosire/reshade`](https://github.com/crosire/reshade) under `BSD-3-Clause` (with project extensions under `GPL-3.0`).
  - All other modules added by this project (`source/client/`, `source/include/`, `source/shaders/`, `source/linux/`, `tools/`, `tests/`) are licensed under **`GPL-3.0`**; third-party files (`crc32c`, `bcdec`, ReShade headers, etc.) retain their compatible upstream licenses.
- **Full Notices & Acknowledgments**: See **[`THIRD-PARTY-NOTICES.md`](./THIRD-PARTY-NOTICES.md)**. Special thanks to **lekarsenten** (`wwmi-dx12`), **Patrick Mours / crosire** (`ReShade`), **SpectrumQT & SinsOfSeven** (`WWMI` / `XXMI`), **Chiri / Bo3b / DarkStarSword / SilentNightSound / Nurarihyon** (`3Dmigoto`), and **caverabbit** (`RabbitFX`).
