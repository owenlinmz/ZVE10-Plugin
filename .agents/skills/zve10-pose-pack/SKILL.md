---
name: zve10-pose-pack
description: >-
  Portrait pose guide asset creation (AI text-to-image generation, AI redraw from
  real reference photos, local algorithmic photo-to-lineart extraction, or
  existing line-art conversion), multi-angle 5-view naming, .zppose (ZPPOS01)
  bundle packing, and visual CRC32 verification skill for Sony ZV-E10 (Gen 1).
  Use when a user asks to generate, redraw from photos, extract, pack, verify,
  or troubleshoot portrait pose line-art packs for ZVE10-Plugin's live overlay.
---

# ZVE10-Plugin 人像姿势素材生成与 `.zppose` 打包 Skill

本 Skill 指导 AI Agent 为 **ZVE10-Plugin** 获取并制作高质量人像姿势线稿（支持 **AI 从零文生图**、**AI 基于真实照片转绘线稿并扩展 5 视角**、**本地算法照片抽线** 以及 **现成线稿转换**）、规范多视角归组命名、打包并校验紧凑 2-bit RLE `.zppose`（`ZPPOS01`）姿势包，确保在 ZV-E10 主拍摄界面实现 **16:9 无遮挡叠加**、**`2×3` 多预览图库缩略图** 与 **`< 5ms` 整包 RAM 秒切**。

---

## 1. 宿主环境与依赖

- 统一使用 `uv run` 运行 `tools/pack_pose_bundle.py`：
  - 常规线稿打包/预览依赖：`--with pillow --with numpy`
  - 复杂背景实拍照片离线 AI 抠图（可选）：追加 `--with rembg --with onnxruntime`
  - **Windows 常见坑**：
    - PowerShell 中文输出：`[Console]::OutputEncoding=[Text.Encoding]::UTF8`
    - `uv` 证书错误：`$env:UV_SYSTEM_CERTS="1"`
    - `uv` 报 `os error 448`（Junction 装入点受信任错误）：`$env:UV_PYTHON="C:\Users\$env:USERNAME\AppData\Roaming\uv\python\cpython-3.12.16-windows-x86_64-none\python.exe"`

---

## 2. 目标线稿视觉规范（所有生成/转化路线的共同验收标准）

相机内部将每张姿势压缩为 `640×480` 的 **2-bit 语义掩码**（`75 KiB` 未压缩，RLE 压缩后约 `10–18 KB/张`）：
- `0` = 全透明背景
- `1` = 仅贴紧主轮廓 4 邻域的 1px 柔和暗描边（高反差背景防看不清）
- `2` = **粗黑主轮廓线**（按所选琥珀/纯白/翠绿/青蓝全亮度渲染）
- `3` = **浅灰内部 3D 结构细线**（半透明无黑边，用于表达透视、关节环、头部朝向十字与躯干中轴）

无论通过 AI 生成、实拍重绘还是 3D 导出，最终送入 `pack_pose_bundle.py` 的线稿图都应满足：
1. **纯白无噪点底色**（或透明底 PNG，RGB 接近 `#FFFFFF`），严禁纸纹、渐变阴影、大面积灰黑涂色、地面投影或文字水印（否则会被误判为内部结构线导致画面发脏、RLE 体积暴涨）。
2. **双层灰度层级清晰**：
   - **人物外轮廓与关键肢体边界**：纯黑粗线（线宽约短边 `0.4%–0.6%`，如 `900×1200` 图约 `4–6 px`）；
   - **内部 3D 结构线**（头部十字准线、肩/肘/腕/髋/膝关节椭圆环、躯干中心线）：中浅灰细线（亮度约 `130–190`，线宽约 `2–3 px`），与外轮廓拉出明显灰度差，打包器即可精准拆成 `val=2` 与 `val=3`。
3. **画幅比例与安全边距**：
   - 推荐竖版人像 **`900×1200`（3:4）**（或横版 `1200×900`），人物上下左右保留 **6%–10% 安全留白**；
   - 打包器默认 `--portrait auto` 自动将高>宽的竖版图顺时针 90° 铺满 `640×480` 并标记 `ZVP_POSE_FLAG_PORTRAIT_SRC`；相机渲染时默认居中拟合 **16:9 取景区（`y=34..393`）** 避让底部参数栏，并在 `2×3` 图库缩略图中自动转正为立式预览。

---

## 3. 四条上游素材获取路线（按场景选用）

并非只能从现成线稿转化——当用户只有文字想法、样片照片或现成素材时，AI Agent 按以下四条路线协助产出：

### 路线 A：AI 文生图从零生成姿势线稿（Text-to-Image）

适合用户描述拍摄题材（如「咖啡馆坐姿」「街头回眸半身」「双人牵手站姿」），直接调用具备图像生成能力的 AI 模型（如 Gemini / GPT-Image / Flux 等）生成双层 3D 人偶线稿：

- **单图生成提示词模板（英文通常最稳，可替换 `{POSE_DESC}` 与 `{SHOT_FRAMING}`）**：
  ```text
  Minimalist 3D wooden/anatomical artist mannequin in {SHOT_FRAMING}, {POSE_DESC},
  front eye-level camera view.
  Pure flat solid white background (#FFFFFF), zero shadows, no floor, no props, no text, no watermark.
  Clean dual-layer technical line art ONLY:
  - Bold solid black outer contour lines defining the body silhouette and limbs;
  - Subtle light-gray (#A8A8A8) thinner internal 3D construction lines (head face crosshairs, torso centerline, shoulder/elbow/wrist/hip/knee joint rings).
  Unshaded flat white interior, crisp anti-aliased strokes, 3:4 vertical framing (900x1200) with 8% margin around the figure.
  ```
- **基于已生成的正面图扩展同套 5 视角（保持动作完全一致）**：
  将已生成的 `*_front.png` 作为参考图喂给多模态生图/改图模型，依次替换机位描述并保存为 `_diag` / `_side` / `_high` / `_low`：
  ```text
  Keep the EXACT same mannequin pose, limb positions, and dual-layer black-contour + light-gray-construction line-art style on a pure #FFFFFF white background (no shadows, no floor, no text).
  Only rotate the virtual camera to a {ANGLE_DESC} view:
  - _diag:  45-degree three-quarter diagonal view
  - _side:  90-degree side profile view
  - _high:  elevated 30-degree high-angle view looking slightly down
  - _low:   low-angle view looking slightly upward
  Maintain identical 3:4 vertical framing with 8% margin.
  ```

### 路线 B：AI 图生图根据真实照片重绘线稿（Photo-to-Lineart via AI，最推荐的「真图转姿势」）

适合用户提供一张真实人像参考照片（如样片、客片、杂志图，往往背景杂乱、衣物复杂或带大面积阴影——直接用传统边缘检测容易脏乱）。用多模态 AI 改图/生图模型将照片精准抽象为干净的 3D 素体双层线稿，并可一键补全其余机位：

- **真实照片 → 双层 3D 素体线稿提示词模板**：
  ```text
  Convert the person in this reference photo into a minimalist 3D anatomical mannequin pose guide, matching the EXACT body posture, head tilt, shoulder angle, hand gestures, leg stance, and framing/scale.
  Remove all background, clothing folds, hair details, facial features, lighting, and cast shadows completely.
  Output ONLY clean unshaded technical line art on a pure flat white (#FFFFFF) background:
  - Bold solid black outer contour lines for the mannequin silhouette and limbs;
  - Subtle light-gray (#A8A8A8) thinner internal 3D construction lines showing head crosshairs, neck/torso centerline, and joint rings.
  3:4 vertical aspect ratio (900x1200) with clean margin, no text, no watermark.
  ```
- **进阶（单张真实照片生成整套 5 视角姿势包）**：先用上述提示词产出 `*_front.png`（或按原片实际机位命名），再衔接路线 A 的「扩展 5 视角」提示词生成其余 4 个机位，即可把单张灵感照片升级为完整 5 视角 `.zppose` 套组。

### 路线 C：本地离线算法直接从真实照片抽线（`--from-photo`，零 AI 成本批量处理）

适合背景干净、纯色墙、大光圈虚化或需离线批量提取的真实人像照片，直接调用 `tools/pack_pose_bundle.py --from-photo`：
- **先单图试参再批量**：跑 `preview --compare` 观察叠加效果，调节 `--detail`（`0.0` 极简外轮廓 .. `1.0` 丰富折痕，默认 `0.5`；杂纹多时降到 `0.25–0.35`）与 `--style`（`dual` / `crisp` / `bold`）：
  ```powershell
  # 1) 使用 rembg 本地 AI 抠图（复杂背景推荐）并导出叠加对比图
  uv run --with pillow --with numpy --with rembg --with onnxruntime python tools/pack_pose_bundle.py preview `
    photo.jpg -o preview_guide.png --from-photo --detail 0.5 --compare preview_overlay.jpg

  # 2) 纯内置焦平面+色彩分割（无 rembg 依赖，适合背景干净/大光圈照片）
  uv run --with pillow --with numpy python tools/pack_pose_bundle.py preview `
    photo.jpg -o preview_guide.png --from-photo --no-rembg --detail 0.4 --compare preview_overlay.jpg
  ```
  - `--thicken 0|1|2` 控制高分缩图防断线等级；单图抠图偏差时可用 `--mask fg_mask.png` 传入自定义二值掩码。

### 路线 D：现成线稿图 / 3D 软件直接导出转化

已有符合第 2 节视觉规范的 PNG / JPG 线稿，或从 Blender Freestyle / Clip Studio Paint / DesignDoll 导出的白底双层线稿图，直接按第 4 节命名并进入 `pack_pose_bundle.py pack` 即可。

---

## 4. 多视角命名规范与分包容量红线

### 多视角自动归组命名
同一套姿势的多个机位必须共享**完全相同的前缀**，并在末尾附加标准视角后缀（支持 `_` 或 `-` 分隔，大小写不敏感）：

| 后缀（及兼容别名） | 机内显示名 | 自动排序位次 |
| :--- | :---: | :---: |
| `_front` | 正面 | 1 |
| `_diag` / `_three_quarter` / `_3q` | 斜侧 | 2 |
| `_side` / `_profile` | 侧面 | 3 |
| `_high` / `_top` / `_above` | 俯视 | 4 |
| `_low` / `_bottom` / `_below` | 仰视 | 5 |
| `_back` / `_rear` | 背面 | 6 |
| 无后缀 | 单视角 | 7 |

示例目录（自动归为 2 套姿势、每套 5 视角）：
```text
full_single_P047_front.png   full_single_P047_diag.png   full_single_P047_side.png
full_single_P047_high.png    full_single_P047_low.png
upper80v2_P014_front.png     upper80v2_P014_diag.png     upper80v2_P014_side.png
upper80v2_P014_high.png      upper80v2_P014_low.png
```
> 机内 `2×3` 姿势库卡片会自动对长套组名取末尾编号（如 `full_single_P047` -> `P047 · 5角`），建议在前缀末尾带上简短编号（如 `_P014`、`_S03`）。

### 分包策略与容量红线（关键）
- **文件名即机内分类名**：机内底部浮窗栏第 1 键直接显示 `.zppose` 文件名（去掉 `.zppose` 后缀）并在不同包之间切换，因此建议按题材分包并起简短清晰的名字（如 `站姿全身.zppose`、`半身人像.zppose`、`坐姿咖啡.zppose`、`双人情侣.zppose`；英文界面建议 ASCII 简名如 `full.zppose`、`half.zppose`、`sit.zppose`）。
- **单包 `<= 512 KiB` RAM 缓存红线**：相机开启姿势引导时，对 **`<= 512 KiB`** 的 `.zppose` 包会一次性整包常驻 RAM，实现切姿势、切角度与打开 `2×3` 缩略图库**零 SD 卡 I/O（`< 5ms`）**。
  - 按每张约 `12–15 KB` 估算，单包放 **5–7 套 5 视角姿势（25–35 张）** 刚好控制在 `350–480 KiB`；
  - 超过 `512 KiB` 仍可正常读取（单包上限 `2 MiB` / `255` 条目），但会退回按条目从 SD 卡读取，建议优先拆分多包。

---

## 5. 标准打包、校验与可视化抽检流程

1. **批量打包为 `.zppose`**：
   ```powershell
   # 路线 A/B/D（AI 生成、AI 照片重绘或现成双层线稿目录）
   uv run --with pillow --with numpy python tools/pack_pose_bundle.py pack `
     <input_dir> -o <pack_name>.zppose

   # 路线 C（本地算法从真实人像照片直接抽线打包）
   uv run --with pillow --with numpy python tools/pack_pose_bundle.py pack `
     <photo_dir> -o <pack_name>.zppose --from-photo --detail 0.45
   ```
2. **强制执行完整性、CRC32 与可视化抽检**：
   ```powershell
   uv run --with pillow python tools/pack_pose_bundle.py verify `
     <pack_name>.zppose --dump-dir <tmp_verify_dir> --upright
   ```
3. **AI Agent 验收清单（全部通过才可交付上机）**：
   - [ ] `verify` 输出 `[verify] PASS`，全部条目 CRC32 通过；
   - [ ] 核对输出文件体积：尽量 `<= 524,288 B`（`512 KiB`），若超出则提醒用户按题材拆分；
   - [ ] 核对条目顺序：同套姿势按 `正面 → 斜侧 → 侧面 → 俯视 → 仰视` 连续聚拢，无拼写错漏导致拆散为单视角；
   - [ ] 核对抽检 PNG（`--upright`）：外轮廓连续无断线、内部 3D 细线层次清晰、背景干净无杂点/无残影。

---

## 6. SD 卡部署与机内操作速查

1. 将一个或多个 `.zppose` 文件复制到 SD 卡 **`/ZVP/POSES/`** 目录（注意清理旧测试包或多余散图 PNG，避免切包混乱）。
2. 在 ZV-E10 主拍摄界面 **右边缘向内左滑**（需保持 `操控 -> 右滑姿势引导` 为开启状态，或在 `显示 -> 姿势引导` 点按开启）：
   - **顶部浮窗栏**：`< 上姿` | `正面 1/5`（点按切视角）| `下姿 >` | `图库 1/N`（弹出 `2×3` 多预览悬浮窗，含 `姿势库` / `本套视角` 双页签）| `关闭`；
   - **底部浮窗栏**：`<包名>`（点按切换 `/ZVP/POSES/` 下不同 `.zppose` 包或 `SD图库`）| `镜像` | `旋转`（`0°/90°/180°/270°`）| `配色`（琥珀/纯白/翠绿/青蓝）| `透明`（`25%/40%/60%/85%`）；
   - 再次 **右边缘内滑** 或点 **`关闭`** 立即关闭并释放 RAM 缓冲（冷启动零常驻内存，且自动与双重曝光鬼影互斥）。
