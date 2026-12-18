# 安装与开发者说明

[返回首页](../README.md) · [English](developer-guide.en.md) · [使用指南](user-guide.md)

> 现阶段通过电脑 USB 连接相机部署到 `/log/libzve10plugin.so`，由原生 `dmode=3p`（`preload`）引导加载。由于零售机 `2.02 / 2.03` 默认的 `warm.mode=2` 暖启动会跳过 `bootin.elf` 导致重启后不生效，如需开机约 1 秒持久生效插件，可使用工具链提供的 `--enable-coldboot`（先备份 `/setting/kemco.txt` 再安全切为 `warm.mode=0`），随时可一键还原。

> [!WARNING]
> **Windows 连机驱动与屏幕提示必读**：
> 1. **首次连接请安装双 PID `libusbK` 驱动**：下载 [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe)，相机开机且 USB 模式设为 **大容量存储 (Mass Storage)**（若为 MTP / PC 遥控 `0x0994` 请先改回大容量存储）后接上电脑；在 Zadig 勾选 `Options -> List All Devices`，为 **`054C:0D95`** 与 Sony 服务模式 **`054C:0336`** 安装 **`libusbK`** 驱动。
> 2. **切勿拔掉数据线**：通信期间相机屏幕弹出 **「请检查所连接的设备」** 属正常现象，**绝对不能拔线**。
> 3. **仅兼容固件 `2.02 / 2.03`**（`2.01` 及更早旧固件偏移校验不通过，请先通过 Sony 官方升级器升至 `2.02 / 2.03`）：脚本统一通过 Jiritsu (`/tmp/jiritsu/`) 通道且单次运行复用同一 USB 服务会话，自动绕开 `2.03` 禁用的 `0xff01` 通道与机端缺失的 `od` 工具。

---

## 1. 环境准备

- **直接下载官方预编译包推机（无需编译器）**：安装 [`uv`](https://docs.astral.sh/uv/)，并使用 `git clone --recursive`（或 `git submodule update --init third_party/camtool third_party/pmca`）获取内置调试与认证子模块；随后从 **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** 下载对应产物（或从 **Actions -> Custom Plugin Build** 网页勾选 16 项开关定制构建）：
  - **完整版（`full`）**：`libzve10plugin-full-{zh,en,vi,ja,th}.so`（全功能模块开启，`.zip` 包内文件名为 `libzve10plugin.so`）
  - **精简版（`lite`）**：`libzve10plugin-lite-{zh,en,vi,ja,th}.so`（核心底座 + LUT V2/V1 双包 + 屏幕校色 + 原厂菜单/Fn 触控，不接管 `Fn` 物理键）
- **自行修改源码并编译**（可选）：
  - 主机单测：Linux / WSL2（`cmake`、`gcc`）
  - 交叉编译：`arm-linux-gnueabi-gcc` / `arm-linux-gnueabi-g++`
  - 拉取全部子模块（LVGL `v9.2.2` + Camtool + PMCA）：`git submodule update --init --recursive`

---

## 2. 主机单元测试、字库生成与交叉编译

```bash
# 1. 拉取 LVGL 等全部子模块（仅从源码编译需要）
git submodule update --init --recursive

# 2. 运行主机端单元测试
cmake -S . -B build-host -DZVP_BUILD_HOST_TESTS=ON
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure

# 3. 交叉编译适用于 ZV-E10 的 ARMv7 软浮点库（可用 -DZVP_PROFILE=FULL|LITE|CUSTOM 与 -DZVP_FEAT_*=ON|OFF 裁剪）
# 中文完整版（默认）:
cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake
cmake --build build-arm -j

# 英文版:
cmake -S . -B build-arm-en -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_EN=ON
cmake --build build-arm-en -j

# 越南语版:
cmake -S . -B build-arm-vi -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_VI=ON
cmake --build build-arm-vi -j

# 日语版:
cmake -S . -B build-arm-ja -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_JA=ON
cmake --build build-arm-ja -j

# 泰语版:
cmake -S . -B build-arm-th -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_TH=ON
cmake --build build-arm-th -j
```

```powershell
# 若修改了 UI 文案，先重新生成多语言字库子集（zh/en/ja/th）
uv run --with pillow python tools/gen_zh_font.py

# 校验 ELF 与 glibc 2.11.2 兼容性（推机前必跑）
uv run --with pyelftools python tools/verify_elf_abi.py build-arm/libzve10plugin.so
uv run --with pyelftools python tools/verify_elf_abi.py build-arm-en/libzve10plugin.so
```

---

## 3. 通过电脑 USB 连接相机部署与卸载

部署脚本支持 `--so <文件路径>`（推荐直接指定从 GitHub Releases / Actions 下载并校验通过的 `.so`），也支持 `--lang zh`（中文默认）、`--lang en`（英文）、`--lang vi`（越南语）、`--lang ja`（日语）与 `--lang th`（泰语），自动按顺序探测本地 `build-arm*` 与 `build-release/` 目录，并自动调用 `third_party/camtool/cam.py`（可用 `--cam-py` / `ZVP_CAM_PY` 覆盖）。

> **重要**：严禁同时并发运行多个 `camtool` / USB 命令，推送、重启与拉取日志必须严格串行执行。若 Windows 下 `uv` 报 `os error 448`（装入点错误），先设置 `$env:UV_PYTHON` 指向实际小版本 `cpython-3.12.x\python.exe`。

```powershell
# 1. 检查相机连接状态、warm.mode 与固件校验字节（只读，兼容 2.02/2.03）
uv run python tools/probe_zve10_runtime.py --check

# 2. 查看当前 preload、warm.mode 与开机看门狗状态（只读）
uv run python tools/probe_zve10_runtime.py --preload-status

# 3. 清理机端旧文件与日志，并上传插件到 /log/libzve10plugin.so（下载的 Release 包请用 --so 指定路径）
uv run python tools/probe_zve10_runtime.py --so build-release/libzve10plugin-full-zh.so --stage-tmp
# 若本地已交叉编译 build-arm*，可直接按语言自动查找：
# uv run python tools/probe_zve10_runtime.py --lang zh --stage-tmp

# 4. 启用原生 preload 引导（重启相机后生效）
uv run python tools/probe_zve10_runtime.py --enable-preload

# 5. （可选，2.02/2.03 开启约 1 秒冷启持久化）备份 /setting/kemco.txt 并切为 warm.mode=0
uv run python tools/probe_zve10_runtime.py --enable-coldboot

# 6. 重启相机并等待重新连线
uv run python tools/probe_zve10_runtime.py --reboot

# 7. 查看运行日志（若触发看门狗熔断，先跑 --reset-boot-guard 清理计数）
uv run python tools/probe_zve10_runtime.py --logs

# 8. 仅停用注入（保留 LUT/校色等私有配置）：
uv run python tools/probe_zve10_runtime.py --disable-preload

# 9. 彻底卸载（若曾启用 5GHz Wi-Fi 或拨杆重映射，先在机内点「安全复位」或在 SD 卡放 ZVP_UNINSTALL 空文件开机一次回滚 NVRAM）：
uv run python tools/probe_zve10_runtime.py --uninstall
uv run python tools/probe_zve10_runtime.py --restore-warmboot
uv run python tools/probe_zve10_runtime.py --reboot
# 若卸载前 .so 仍在运行映射，重启后再跑一次 --clean 删除 /log/libzve10plugin.so 本体：
uv run python tools/probe_zve10_runtime.py --clean
```

---

## 4. 仓库目录结构

```text
ZVE10-Plugin/
├── .agents/skills/
│   ├── zve10-plugin-install/    # 真机安装、校验与排错 Skill
│   ├── zve10-look-train/        # 自定义滤镜训练与 .zplook 打包 Skill
│   └── zve10-pose-pack/         # 姿势线稿生成/重绘与 .zppose 打包 Skill
├── assets/
│   ├── lut/                     # 内置双版本 .zplook 滤镜包 (V2 + V1)
│   └── sounds/                  # 示例 WAV 快门音效与说明
├── cmake/                       # 交叉编译工具链与 GLIBC 符号桩
├── docs/
│   ├── user-guide.md            # 使用指南（中文 / user-guide.en.md）
│   ├── developer-guide.md       # 安装与开发者说明（中文 / developer-guide.en.md）
│   ├── virtual-mode-dial.md     # 虚拟模式拨盘设计与模拟器说明
│   ├── fw203-snapshot-exit-macos-notes.md
│   ├── zve10_calibrated_response.json
│   ├── zve10_wb_telemetry.json
│   └── zve10_color_pipeline_map.md
├── include/                     # 核心头文件
├── liro/                        # 色彩管线纯内存钩子工程与链接脚本
├── src/                         # 核心逻辑、HAL (hal/)、界面模块 (ui/) 与生成字库
├── tests/                       # 宿主单元测试
├── third_party/                 # camtool / lvgl (v9.2.2) / pmca (Git Submodules)
├── tools/                       # 滤镜训练/打包、姿势打包、WB 遥测、字库、ABI 校验、推机与标定图
├── AGENTS.md                    # AI Agent 全局路由与安全守则
├── DESIGN.md                    # 640×480 / RGBA4444 UI/UX 设计规范
└── CMakeLists.txt
```
