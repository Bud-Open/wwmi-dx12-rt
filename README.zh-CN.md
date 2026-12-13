# WWMI-DX12-RT

[English](./README.md) | **简体中文**

[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](./LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%2F%20SteamOS-informational)](#快速安装与卸载指南)
[![Graphics API](https://img.shields.io/badge/API-DirectX%2012%20%2B%20DXR-success)](#画质档位与游戏设置兼容性说明)

面向《鸣潮》的开源 WWMI 兼容运行时和安装器，基于 [wwmi-dx12](https://github.com/lekarsenten/wwmi-dx12) 与 [ReShade](https://github.com/crosire/reshade)。支持在开启或关闭硬件光追时加载兼容的 WWMI 角色 Mod。**必须使用 DX12；光追、帧生成和 UHD 都是可选项。** 本项目只提供运行组件和安装工具，游戏资产和角色 Mod 需另外准备。

当前发行版：[v1.0.11](https://github.com/Bud-Open/wwmi-dx12-rt/releases/tag/v1.0.11)。

## 核心特性

- **DX12 光栅与硬件光追**：光追组件为符合条件的 Mod 绘制提供混合光栅与 DXR 支持。某个渲染环节无法可靠替换时，可以保留游戏原本的绘制；主画面里的 Mod 正常，部分光追效果仍可能使用原版模型。
- **WWMI Mod 与贴图匹配**：可读取现有的 WWMI 目录，包括 `d3dx.ini`、`Core/WWMI/` 和 `Mods/`。切换画质包或游戏更新后，Route 3 会结合纹理结构与视觉特征尝试找回贴图匹配。A23 默认开启，提供已支持的 `[Filter]`、`dHash` 匹配和 WWMI 1.2.2 贴图查询。依赖 DX11 特有行为的 Mod 可能需要适配。
- **游戏内操作**：按 `Home` 打开 ReShade，在插件面板找到 **WWMI-DX12**。`F6` 切换 A1（关光追时旁路插件，开光追时关闭 Mod），`F10` 重新读取 Mod 定义。**A4 Decensor** 用来关闭拉近镜头时的角色淡出，从 v1.0.10 起覆盖光追开关两种模式，适用于原版和 Mod 角色；它不处理模糊或马赛克。
- **外部挂载与更新**：安装器在 `Client/Binaries/Win64/` 放置配套的 `dxgi.dll` 和用于跳转的 `ReShade.ini`；插件、缓存、诊断日志通常放在外部运行目录。从 v1.0.10 起，安装器还会在 `Client/Config/UserEngine.ini` 缺少 LOD0 参数时补上该项，已有值会保留，还原时只处理安装器自己记录的改动。游戏插件自身不检查更新；安装器可选检查 GitHub、校验下载包，并在有旧槽位或旧挂载时回滚。

## 使用前准备

1. 以 **DirectX 12** 模式启动游戏。不要勾选「使用 DX11 启动」或传入 `-dx11`。
2. 选择现有 WWMI 目录，或在安装器点「新建骨架」（Linux CLI：`install --init-missing-wwmi`）。新目录需要从 [WWMI-Package](https://github.com/SpectrumQT/WWMI-Package) 复制 `Core/`，再把皮肤放进 `Mods/`。如皮肤需要 RabbitFX，在 `Mods/` 下保留一份即可。

## 画质档位与游戏设置兼容性说明

| 设置 | 使用建议 |
|---|---|
| **UHD / HD** | 保持已安装的资源包；仅在已安装 UHD 包时使用 `-krqlv=uhd`。哈希匹配时可直接替换；不匹配的贴图会尝试 Route 3，也可能保留游戏原贴图。 |
| **SD / 低角色精细度** | 兼容情况因 Mod 而异。只针对高细节网格制作的 Mod，在游戏切到低细节网格后可能失效。排查时先把角色精细度调高。 |
| **光追 / DLSS 帧生成** | 在游戏内调节。可用功能和倍率由游戏、GPU、驱动和 Proton 版本决定，Mod 运行时不会解锁这些功能。加载 Mod 无需额外设置 DLSS 环境变量。 |

v1.0.11 修复了部分角色 Mod 首次在光追模式下加载时不显示的问题。本机在 Linux/Proton、DX12、UHD、开启光追的环境下验证了 11 套皮肤的角色界面，其中 9 套还检查了大世界正反面。Windows 官方启动器下的珂莱塔复测见 [Issue #3](https://github.com/Bud-Open/wwmi-dx12-rt/issues/3)。皮肤表现会随游戏补丁、Mod 版本、场景和角色形态变化。

## 快速安装与卸载指南

安装、升级、回滚或卸载前先退出游戏。到 **[GitHub Releases](https://github.com/Bud-Open/wwmi-dx12-rt/releases)** 下载并完整解压对应平台的压缩包：
- Windows：`WWMI-DX12-RT-win64.zip`
- Linux / SteamOS / Steam Deck：`WWMI-DX12-RT-linux.tar.gz`

### 一、Windows 用户（官方启动器 / Steam 通用）

1. 将 `WWMI-DX12-RT-win64.zip` 解压到**游戏目录之外**的任意固定文件夹（例如 `D:\Tools\WWMI-DX12-RT`，切勿解压进游戏 `Win64` 目录）。
2. 从解压后的文件夹运行 **`WWMI-DX12-RT-Setup.exe`**，把它和同包的运行文件放在一起：
   - 自动探测库洛官方启动器与 Steam 跨盘库中的《鸣潮》目录（自定义路径点「浏览」选择即可）；
   - 确认安装器检测到的 WWMI 目录（常见位置为 `%AppData%\XXMI Launcher\WWMI`），也可手动选择。新目录点「新建骨架」后放入 WWMI-Package 的 `Core/`；
   - 点击 **【一键安装启用】**，提示成功后关闭即可。
3. **开始游玩**：按日常习惯打开 **库洛官方启动器** 或 **Steam**，以 **DirectX 12 模式**点击「开始游戏」。
4. **应用内升级、并排升级、回滚与彻底卸载**：
   - **应用内一键升级（`v1.0.5+` 推荐）**：直接打开 `WWMI-DX12-RT-Setup.exe`，顶部/底部出现新版本横幅时点击 **【一键升级】**（或命令行执行 `WWMI-DX12-RT-Setup.exe --cli update`），即可在原目录内自动下载、SHA-256 校验并无感切换版本槽，无需重新解压或修改路径。
   - **并排升级（支持从 `v1.0.2`–`v1.0.4` 老版迁移）**：将新版压缩包解压到新目录并运行新版安装器，核验旧挂载后会迁移适用的设置、缓存与第三方插件，并保留旧目录。
   - **一键回滚与彻底卸载**：有旧版本可回退时，使用 **「更多操作 → 回滚至旧版」**（或 `--cli rollback`）；点击 **【卸载】** 会撤下安装器账本所管理的挂载文件（更换游戏安装目录前请先卸载旧挂载）。

### 二、Linux / SteamOS / Steam Deck 用户（Proton）

1. 解压 `WWMI-DX12-RT-linux.tar.gz` 到固定目录（例如 `~/Tools/WWMI-DX12-RT`）：
   ```bash
   # 图形向导
   ./wwmi-dx12-setup gui

   # 或改用命令行
   ./wwmi-dx12-setup doctor
   ./wwmi-dx12-setup install
   ```
   新建 WWMI 目录时可给 `install` 加上 `--init-missing-wwmi`，之后放入 `Core/` 和 `Mods/`。`./wwmi-dx12-setup --help` 可查看查更新、升级、回滚、卸载和创建菜单快捷方式等独立命令。
2. **首次配置 Steam 启动选项**（**Steam → Wuthering Waves → 属性 → 启动选项**）：
   - 纯英文 Mod 目录名：
     ```text
     WINEDLLOVERRIDES="dxgi=n,b" %command%
     ```
   - 含中文文件夹名的 Mod：运行 `./wwmi-dx12-setup gui --proton-utf8-guard`（或 `install --proton-utf8-guard`），将输出复制到 Steam 启动选项。使用安装器给当前安装生成的选项。若启用可选的 `LD_PRELOAD` 垫片，其路径不要带空格或冒号。
3. **Flatpak Steam 提示**：运行 `./wwmi-dx12-setup doctor`，若外部挂载目录或 `WWMI` 位于 Flatpak 沙箱不可见路径，工具会自动给出精确的 `flatpak override --user --filesystem=...` 授权命令。
4. **开始游玩**：直接在 Steam 点击「开始游戏」即可。

---

## 常见问题排查（FAQ）

- **进游戏还是原版皮肤**：确认使用 DX12，去掉 DX11 启动选项。Proton 用户检查 `dxgi` 覆盖。游戏内按 `Home`，找到 **WWMI-DX12**，确认 **A1** 未勾选并查看已加载 Mod 数量。绿色的 `DX12 Ray Tracing + Hybrid Raster active` 只在光追组件启用时出现；关光追照样可以用 Mod。检查安装器选中的 WWMI 目录是否包含 `d3dx.ini`、`Core/WWMI/WuWa-Model-Importer.ini` 和你的 `Mods/`。
- **关光追正常，开光追后整套皮肤不显示**：先将游戏完全退出，更新到 v1.0.11 或更新版，再以相同光追档位启动。若仍不显示，按下方步骤采集启动日志。
- **A4 开关没区别**：请用 v1.0.10 或更新版。先关闭 A4，把镜头拉近到角色会淡出的位置，再原地打开 A4 对照。DX12 用面板上的 **A4**，不是 RabbitFX 在 DX11 下用的反斜杠快捷键。如果开着仍会淡出，或出现身体消失，按下方步骤反馈。
- **只在开光追时局部变回原皮**：如果改过混合蒙皮模式，先在当前生效的 `wwmi_dx12.ini` 里把 `[wwmi-dx12]` 下的 `skin_mode` 设回 `base`，再重启游戏。在缺少精确形变数据时，`exact` 会让部分绘制保留原版外观。这跟 A4 的镜头淡出是两回事。
- **安装器拒绝覆盖 `dxgi.dll` 或 `ReShade.ini`**：有旧挂载时优先用原来的安装器卸载；否则先辨认并备份现有文件，再移动。项目使用配套的 `dxgi.dll`，原版 ReShade DLL 不能直接替换。其他 `*.addon64` 可放在外部 `reshade-addons/`，但兼容性因插件而异。出现冲突时先暂时停用第三方插件做对照。
- **更新游戏或更换画质包后贴图错位**：Route 3 可以在游戏运行时重新学习匹配。若持续错位，参考[贴图迁移和种子工具](./tools/README.md)。
- **日志、缓存和更新**：发行包安装后，日志和缓存分别在当前生效的外部运行目录下的 `runtime/logs/` 和 `runtime/cache/`。Linux 可用 `./wwmi-dx12-setup doctor` 查看当前挂载。游戏插件自身不检查更新；安装器的 GitHub 检查可在「更多操作 → 启动时自动检查更新」或用 `./wwmi-dx12-setup auto-check off` 关闭。

[提交 Issue](https://github.com/Bud-Open/wwmi-dx12-rt/issues) 时请注明项目版本、Windows 或 Proton 版本、启动器、光追档位和帧生成设置、资源包，以及异常出现在原版角色还是 Mod 角色。涉及 Mod 时，请附上名称和能公开的链接。

**采集渲染日志**：打开 **A2**，将 **A3** 设为 **1**。如果只在开光追时出错，保留出问题的光追档位，重启游戏以记录启动时的网格识别过程。复现一次，正常退出，附上 `runtime/logs/` 下最新的 `wwmi_dx12_candidate-*.log`。个人路径可先打码。

从 **v1.0.11** 起，配套插件会把光追网格发现和匹配失败原因写入同一份日志，无需开启 ReShade 日志。使用 **v1.0.10** 时，若维护者还需要 `ReShade.log`，请先退出游戏，将**外部安装目录**（不是游戏 `Win64`）下 `ReShade.ini` 的 `[INSTALL]` → `Logging` 临时设为 `1`。复现并退出后，在下次启动前取出同目录的 `ReShade.log` 和同一次运行的主日志，再恢复原设置。

---

## 仓库目录结构与模块归属

```text
wwmi-dx12-rt/
├── source/
│   ├── host/            # [BSD-3-Clause] 衍生自 ReShade：D3D12 加速结构槽位追踪、拷贝合并、Compute 转发与排序 Addon 加载宿主
│   ├── main/            # [GPL-3.0] 衍生自 wwmi-dx12 + 3Dmigoto：外部 BasePath 自举、光追混合光栅门控、Route 3 视觉自适配
│   ├── client/          # [GPL-3.0] zz_wwmi_rt_pack 硬件光追（DXR）与混合光栅消费后端
│   ├── include/         # [GPL-3.0] 宿主/主插件/光追后端解耦纯 POD ABI 契约头文件
│   ├── shaders/rt_pack/ # [GPL-3.0] DXR 光追材质/蒙皮/SBT/自动发现 HLSL 着色器源码
│   └── linux/           # [GPL-3.0] Linux Wine 中文路径 UTF-8 预加载垫片（wine-filename-utf8.c）
├── tools/               # [GPL-3.0] 跨平台账本安装核心、Win32 GUI 安装器、离线免哈希迁移与种子工具
├── scripts/             # 构建、打包、上游依赖拉取（bootstrap_deps.py）与 Linux 配置/开发脚本
├── tests/               # 自动化单元测试套件与 Wine Win32 安装器冒烟测试
├── payload/licenses/    # 随包分发的完整上游与第三方组件许可证原文
├── LICENSE              # 仓库整体开源许可证（GNU GPL-3.0）
└── THIRD-PARTY-NOTICES.md # 完整上游血统溯源、修改清单与社区致谢
```

---

## 开发者从源码构建与测试

本项目提供独立自包含的 `CMake + Ninja` 源码构建链（零私有 `.obj` 依赖，支持 Windows 原生构建 [`.github/workflows/ci-build.yml`](./.github/workflows/ci-build.yml) 与 Linux 交叉编译）：

- **构建前置环境**：
  - **Windows 原生**：Visual Studio / MSVC Build Tools（含 `ClangCL`）、`CMake >= 3.23`、`Ninja`、`Python >= 3.10`。
  - **Linux 交叉编译**：`clang-cl`、`lld-link`、`llvm-rc`、xwin Windows SDK（`cmake/toolchains/linux-clang-cl-xwin.cmake`）、`CMake >= 3.23`、`Ninja`、`Python >= 3.10`。

```bash
# 1. 自动拉取锁定版本的公开上游基座至 gitignored 的 third_party/
#    (crosire/reshade @ 05c95f4a, lekarsenten/wwmi-dx12 @ ec837ef8, DirectXShaderCompiler v1.8.2502)
python3 scripts/bootstrap_deps.py

# 2. 编译全部核心目标：
#    - ReShade64-game-forward.dll (配对 D3D12/DXGI 宿主)
#    - wwmi_dx12.addon64          (主插件 + migoto_engine；零 Nektra 链接)
#    - zz_wwmi_rt_pack.addon64    (硬件光追 DXR 与混合光栅消费后端)
#    - WWMI-DX12-RT-Setup.exe     (零依赖原生 Win32 安装配置器)
#    - lib/wine-filename-utf8.so  (Linux Wine UTF-8 路径垫片，Linux 主机自动构建)
python3 scripts/build.py

# 3. 运行单元测试套件（含宿主 C++ 单测）并组装便携发行包、SHA256SUMS.txt 与 update-manifest.json
python3 -m unittest discover -s tests -v
python3 scripts/package_release.py --version vX.Y.Z # 默认：Linux 产出 win64+linux，Windows 产出 win64
python3 scripts/package_release.py --target win64   # 或 --target linux / --target all
```

### 着色器与可复现说明

- `zz_wwmi_rt_pack` 只分发本仓 `source/shaders/rt_pack/*.hlsl` 对应的 10 个计算着色器（Windows 用锁定 DXC 重编，Linux 交叉构建使用仓内对应 `.cso`）；3 个基础主插件 `.cso`（`Bc7Half`/`BufCopy`/`IbVbHash`）与 PCRE2 10.30（BSD）在锁定上游中均包含完整源码。
- 发行包不包含捕获自游戏的 DXIL。随包贴图种子可帮助初次匹配，Route 3 也会从游戏中观察到的贴图学习。无法可靠选出光追替换时，保留对应的原版渲染。
- GLAD 默认直接编译仓内生成代码（无需 Jinja2），需重新生成时传入 `-DWWMI_REGENERATE_GLAD=ON`。
- 发行包根目录均内嵌经 `build-manifest.json` 哈希校验的 `BUILD-PROVENANCE.json`，记录精确提交哈希、干净工作树状态与锁定上游版本。

---

## 开源许可证与致谢（License & Credits）

- **整体许可证**：本仓库、全部本项目新增模块及联合二进制发行包统一遵循 **[GNU General Public License v3.0 (`GPL-3.0`)](./LICENSE)**。
- **上游与第三方组件许可**：
  - `source/main/` 基于 [`lekarsenten/wwmi-dx12`](https://github.com/lekarsenten/wwmi-dx12)（`2026.10.4`）及 [`SpectrumQT/3Dmigoto`](https://github.com/SpectrumQT/3Dmigoto)（XXMI 分支）修改与扩展，遵循 `GPL-3.0`；
  - `source/host/` 基于 [`crosire/reshade`](https://github.com/crosire/reshade) 修改，上游原文件保留 `BSD-3-Clause`，本项目新增扩展遵循 `GPL-3.0`；
  - 本项目新增的全部模块（`source/client/`、`source/include/`、`source/shaders/`、`source/linux/`、`tools/`、`tests/`）均遵循 **`GPL-3.0`**；内含第三方文件（`crc32c`、`bcdec`、ReShade 头文件等）保留各自兼容的上游许可证。
- **完整第三方声明与致谢**：详见 **[`THIRD-PARTY-NOTICES.md`](./THIRD-PARTY-NOTICES.md)**。衷心感谢 **lekarsenten**（`wwmi-dx12`）、**Patrick Mours / crosire**（`ReShade`）、**SpectrumQT & SinsOfSeven**（`WWMI` / `XXMI`）、**Chiri / Bo3b / DarkStarSword / SilentNightSound / Nurarihyon**（`3Dmigoto`）以及 **caverabbit**（`RabbitFX`）的卓越开源贡献。
