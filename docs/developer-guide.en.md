# Installation & Developer Guide

[Back to README](../README.en.md) · [简体中文](developer-guide.md) · [User Guide](user-guide.en.md)

> Deployment stages the library over USB to `/log/libzve10plugin.so` and loads it via stock `dmode=3p` (`preload`). Because retail `2.02 / 2.03` firmware defaults to warm-boot (`warm.mode=2`), which skips `bootin.elf` across reboots, run `--enable-coldboot` (which backs up `/setting/kemco.txt` locally first and safely flips `warm.mode` to `0` with SHA-256 verification) for ~1s persistent cold-boot loading, and revert anytime with `--restore-warmboot`.

> [!WARNING]
> **Windows USB Driver & On-Camera Prompt Notice**:
> 1. **Install `libusbK` for Both USB PIDs via Zadig**: Download [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe), set the camera USB Connection to **Mass Storage** (if in MTP / PC Remote `0x0994`, switch back to Mass Storage first), enable `Options -> List All Devices` in Zadig, and install **`libusbK`** for both **`054C:0D95`** and Sony Service Mode **`054C:0336`**.
> 2. **Do NOT Unplug the Cable**: Seeing **"Check the connected device"** (**「请检查所连接的设备」**) on the camera LCD during USB communication is normal—keep the cable connected.
> 3. **Firmware `2.02 / 2.03` Only** (`2.01` and older firmware fail byte-anchor checks — upgrade via Sony's official updater first): Staging uses the Jiritsu (`/tmp/jiritsu/`) channel and reuses a single USB service session per run, avoiding `0xff01` (disabled on `2.03`) and on-camera `od`.

---

## 1. Prerequisites

- **Direct Camera Loading via Releases (No Compiler Needed)**: Install [`uv`](https://docs.astral.sh/uv/) and clone with `--recursive` (or run `git submodule update --init third_party/camtool third_party/pmca`), then download a prebuilt binary from **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** (or build a customized 16-toggle bundle via **Actions -> Custom Plugin Build**):
  - **Full Edition (`full`)**: `libzve10plugin-full-{zh,en,vi,ja,th}.so` (all feature modules enabled; `.zip` bundles contain `libzve10plugin.so`)
  - **Lite Edition (`lite`)**: `libzve10plugin-lite-{zh,en,vi,ja,th}.so` (core + LUT V2/V1 drawer + LCD calibration + native touch, `Fn` stock passthrough)
- **Building from Source (Optional)**:
  - Host unit tests: Linux / WSL2 (`cmake`, `gcc`)
  - ARM cross-build: `arm-linux-gnueabi-gcc` / `arm-linux-gnueabi-g++`
  - Fetch all submodules (LVGL `v9.2.2` + Camtool + PMCA): `git submodule update --init --recursive`

---

## 2. Build, Font Generation & ABI Verification

```bash
# 1. Fetch LVGL and other submodules (required only when building from source)
git submodule update --init --recursive

# 2. Run host unit tests
cmake -S . -B build-host -DZVP_BUILD_HOST_TESTS=ON
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure

# 3. Cross-compile for ZV-E10 (ARMv7 soft-float; pass -DZVP_PROFILE=FULL|LITE|CUSTOM & -DZVP_FEAT_*=ON|OFF to customize)
# English UI:
cmake -S . -B build-arm-en -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_EN=ON
cmake --build build-arm-en -j

# Chinese UI (default):
cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake
cmake --build build-arm -j

# Vietnamese UI:
cmake -S . -B build-arm-vi -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_VI=ON
cmake --build build-arm-vi -j

# Japanese UI:
cmake -S . -B build-arm-ja -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_JA=ON
cmake --build build-arm-ja -j

# Thai UI:
cmake -S . -B build-arm-th -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_TH=ON
cmake --build build-arm-th -j
```

```powershell
# Regenerate ZH, EN, JA & TH subset fonts whenever UI strings are modified
uv run --with pillow python tools/gen_zh_font.py

# Mandatory ELF & glibc 2.11.2 ABI check before staging
uv run --with pyelftools python tools/verify_elf_abi.py build-arm-en/libzve10plugin.so
uv run --with pyelftools python tools/verify_elf_abi.py build-arm/libzve10plugin.so
```

> **Vietnamese font regeneration (optional)**: The generated Vietnamese fonts are checked in; to regenerate them, pass [Barlow Semi Condensed Regular](https://github.com/google/fonts/blob/a04e6ec99c9aed70c07bcefd8ef4de8b17673cdc/ofl/barlowsemicondensed/BarlowSemiCondensed-Regular.ttf) to `python tools/gen_zh_font.py --vi-font PATH_TO_TTF`. Select the local build with `--lang vi`.

---

## 3. Load onto Camera via USB

The helper script supports `--so <path>` (recommended for binaries downloaded from GitHub Releases / Actions) as well as `--lang en`, `--lang zh` (default), `--lang vi`, `--lang ja`, and `--lang th`, probing local `build-arm*` outputs and `build-release/` automatically via `third_party/camtool/cam.py` (overridable with `--cam-py` / `ZVP_CAM_PY`).

> **Important**: Never run multiple `camtool` / USB commands concurrently. Always serialize stage, reboot, and log commands. On Windows, if `uv` fails with `os error 448` on a junction, point `$env:UV_PYTHON` to the concrete managed `cpython-3.12.x\python.exe`.

```powershell
# 1. Check connection, warm.mode, and firmware bytes (read-only, 2.02/2.03 safe)
uv run python tools/probe_zve10_runtime.py --check

# 2. Check current preload, warm.mode, and boot guard counters (read-only)
uv run python tools/probe_zve10_runtime.py --preload-status

# 3. Clean stale files/logs and stage plugin to /log/libzve10plugin.so (pass --so for downloaded Release binaries)
uv run python tools/probe_zve10_runtime.py --so build-release/libzve10plugin-full-en.so --stage-tmp
# Or auto-detect local build-arm* / build-release/ outputs by language:
# uv run python tools/probe_zve10_runtime.py --lang en --stage-tmp

# 4. Enable preload (takes effect after reboot)
uv run python tools/probe_zve10_runtime.py --enable-preload

# 5. (Optional, ~1s persistent cold-boot on retail 2.02/2.03) Back up /setting/kemco.txt & switch warm.mode=0
uv run python tools/probe_zve10_runtime.py --enable-coldboot

# 6. Reboot camera and wait for reconnection
uv run python tools/probe_zve10_runtime.py --reboot

# 7. View runtime logs (use --reset-boot-guard if watchdog tripped during testing)
uv run python tools/probe_zve10_runtime.py --logs

# 8. Disable preload (keep user LUT/cal configs):
uv run python tools/probe_zve10_runtime.py --disable-preload

# 9. Full uninstall (if 5GHz Wi-Fi or zoom remap was enabled, run Safe Reset in menu first or place an empty ZVP_UNINSTALL file on SD card & boot once to revert Backup NVRAM keys):
uv run python tools/probe_zve10_runtime.py --uninstall
uv run python tools/probe_zve10_runtime.py --restore-warmboot
uv run python tools/probe_zve10_runtime.py --reboot
# If /log/libzve10plugin.so was still mapped during --uninstall, run --clean once after reboot:
uv run python tools/probe_zve10_runtime.py --clean
```

---

## 4. Repository Structure

```text
ZVE10-Plugin/
├── .agents/skills/
│   ├── zve10-plugin-install/    # Guided camera install, verification & troubleshooting skill
│   ├── zve10-look-train/        # Custom filter training & .zplook packing skill
│   └── zve10-pose-pack/         # Pose line-art generation/redraw & .zppose packing skill
├── assets/
│   ├── lut/                     # Dual built-in .zplook bundles (V2 + V1)
│   └── sounds/                  # Sample WAV shutter sounds & placement guide
├── cmake/                       # Cross-build toolchain & GLIBC symbol stubs
├── docs/
│   ├── user-guide.en.md         # Detailed User Guide (English / user-guide.md)
│   ├── developer-guide.en.md    # Installation & Developer Guide (English / developer-guide.md)
│   ├── virtual-mode-dial.md     # Virtual Mode Dial architecture & simulator guide
│   ├── fw203-snapshot-exit-macos-notes.md
│   ├── zve10_calibrated_response.json
│   ├── zve10_wb_telemetry.json
│   └── zve10_color_pipeline_map.md
├── include/                     # Core headers
├── liro/                        # Color pipeline in-memory hook assembly & linker scripts
├── src/                         # Core logic, HAL (hal/), UI modules (ui/) & generated fonts
├── tests/                       # Host unit tests
├── third_party/                 # camtool / lvgl (v9.2.2) / pmca (Git Submodules)
├── tools/                       # Filter trainer/packer, pose packer, WB telemetry, fonts, ABI & deploy tools
├── AGENTS.md                    # AI Agent routing & safety guardrails
├── DESIGN.md                    # 640×480 / RGBA4444 UI/UX design spec
└── CMakeLists.txt
```
