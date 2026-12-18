#!/usr/bin/env python3
"""
ZVE10-Plugin 人像姿势引导包（.zppose / ZPPOS01）打包、抠线、实拍抽线与内置头文件导出工具。

支持两条高精工作流：
  - 路线 1（高质量线稿双层保留）：保留外轮廓主线(val=2 + 1px微暗描边 val=1) 与 内部细结构线(val=3，不加粗不包黑边)，
    并支持 --portrait auto|on|off 自动将竖图 90° 铺满 640x480 竖拍画布。
  - 路线 3（--from-photo 实拍人像照片直接抽引导线）：优先调用 rembg(若已安装) 或内置焦平面清晰度+色彩显著性
    分割主体，提取平滑封闭外轮廓(val=2+1) + 保边滤波内部 3D 结构折痕(val=3)，屏蔽杂乱背景。

用法示例：
  1. 批量打包线稿目录为 .zppose（默认双层立体 + 自动竖拍满屏）：
     uv run --python 3.12 --with pillow --with numpy python tools/pack_pose_bundle.py pack <dir> -o poses.zppose
  2. 批量从实拍人像照片抽取引导线并打包为 .zppose：
     uv run --python 3.12 --with pillow --with numpy python tools/pack_pose_bundle.py pack <photo_dir> -o photo_poses.zppose --from-photo
     (如需复杂杂乱背景 AI 级抠图，加 --with rembg --with onnxruntime 即可自动启用)
  3. 单图预览（可同时导出叠加原图对比图 --compare）：
     uv run --python 3.12 --with pillow --with numpy python tools/pack_pose_bundle.py preview <img.jpg> -o guide.png --from-photo --compare overlay.jpg
  4. 从精选原创/3D/实拍目录一键导出固件内置 include/zvp_pose_builtin.h：
     uv run --python 3.12 --with pillow --with numpy python tools/pack_pose_bundle.py export-builtin <dir> -o include/zvp_pose_builtin.h
  5. 校验 .zppose 包结构、CRC32 与导出预览：
     uv run --python 3.12 --with pillow python tools/pack_pose_bundle.py verify <bundle.zppose> [--dump-dir <dir>]
"""

from __future__ import annotations

import argparse
import pathlib
import struct
import sys
import zlib
from collections import deque
from typing import Sequence

from PIL import Image, ImageChops, ImageFilter, ImageOps

try:
    import numpy as np  # type: ignore
except ImportError:  # pragma: no cover
    np = None

ZVP_POSE_MAGIC = b"ZPPOS01\x00"
ZVP_POSE_VERSION = 1
ZVP_POSE_W = 640
ZVP_POSE_H = 480
ZVP_POSE_PIXELS = ZVP_POSE_W * ZVP_POSE_H
ZVP_POSE_MASK_BYTES = ZVP_POSE_PIXELS // 4  # 76800 B (75 KiB)
ZVP_POSE_HEADER_SIZE = 32
ZVP_POSE_ENTRY_SIZE = 48
ZVP_POSE_MAX_ITEMS = 255

ZVP_POSE_FLAG_PORTRAIT_SRC = 1 << 0

# 分类枚举，必须与 include/zvp_pose.h 严格一致
CAT_FULL = 0
CAT_HALF = 1
CAT_SIT = 2
CAT_CLOSEUP = 3
CAT_COUPLE = 4
CAT_CUSTOM = 5

CAT_NAMES = {
    CAT_FULL: "全身",
    CAT_HALF: "半身",
    CAT_SIT: "坐姿",
    CAT_CLOSEUP: "特写",
    CAT_COUPLE: "双人",
    CAT_CUSTOM: "自定义",
}

# 视角枚举，必须与 include/zvp_pose.h 严格一致（顺序：正面 -> 斜侧 -> 侧面 -> 俯视 -> 仰视 -> 背面）
ANGLE_NONE = 0
ANGLE_FRONT = 1
ANGLE_DIAG = 2
ANGLE_SIDE = 3
ANGLE_HIGH = 4
ANGLE_LOW = 5
ANGLE_BACK = 6

ANGLE_NAMES = {
    ANGLE_NONE: "单视角",
    ANGLE_FRONT: "正面",
    ANGLE_DIAG: "斜侧",
    ANGLE_SIDE: "侧面",
    ANGLE_HIGH: "俯视",
    ANGLE_LOW: "仰视",
    ANGLE_BACK: "背面",
}

ANGLE_SORT_RANK = {
    ANGLE_FRONT: 0,
    ANGLE_DIAG: 1,
    ANGLE_SIDE: 2,
    ANGLE_HIGH: 3,
    ANGLE_LOW: 4,
    ANGLE_BACK: 5,
    ANGLE_NONE: 6,
}

_ANGLE_SUFFIXES = (
    ("three_quarter", ANGLE_DIAG),
    ("profile", ANGLE_SIDE),
    ("bottom", ANGLE_LOW),
    ("front", ANGLE_FRONT),
    ("above", ANGLE_HIGH),
    ("below", ANGLE_LOW),
    ("diag", ANGLE_DIAG),
    ("side", ANGLE_SIDE),
    ("high", ANGLE_HIGH),
    ("back", ANGLE_BACK),
    ("rear", ANGLE_BACK),
    ("low", ANGLE_LOW),
    ("top", ANGLE_HIGH),
    ("3q", ANGLE_DIAG),
)


def parse_group_and_angle(stem: str) -> tuple[str, int]:
    """从文件名 stem 解析 (套组名, 视角枚举)，如 upper80v2_P014_front -> ('upper80v2_P014', ANGLE_FRONT)。"""
    low = stem.lower()
    for suf, ang in _ANGLE_SUFFIXES:
        for sep in ("_", "-"):
            tail = sep + suf
            if low.endswith(tail) and len(stem) > len(tail):
                return stem[: -len(tail)], ang
    return stem, ANGLE_NONE

SUPPORTED_EXTS = {".png", ".jpg", ".jpeg", ".webp", ".bmp"}


def utf8_truncate(text: str, max_bytes: int) -> bytes:
    """将 UTF-8 字符串截断至 max_bytes - 1 字节以内并 NUL 填充，绝不截断半个字符。"""
    raw = text.encode("utf-8", errors="ignore")
    if len(raw) >= max_bytes:
        raw = raw[: max_bytes - 1]
        while raw and (raw[-1] & 0xC0) == 0x80:
            raw = raw[:-1]
    return raw.ljust(max_bytes, b"\x00")


def infer_category(rel_path: pathlib.Path) -> int:
    """根据相对路径或文件名前缀自动匹配姿势分类。"""
    joined = rel_path.as_posix().lower()
    stem = rel_path.stem.lower()
    checks = (
        (("couple", "pair", "two", "double", "双人", "情侣", "亲子", "闺蜜"), CAT_COUPLE),
        (("closeup", "close", "head", "face", "portrait_head", "特写", "大头", "头肩", "回眸", "证件"), CAT_CLOSEUP),
        (("sit", "sitting", "seat", "chair", "坐姿", "坐着"), CAT_SIT),
        (("half", "upper", "waist", "bust", "半身"), CAT_HALF),
        (("full", "stand", "standing", "body", "全身", "站姿"), CAT_FULL),
    )
    for keywords, cat in checks:
        if any(k in joined or k in stem for k in keywords):
            return cat
    return CAT_CUSTOM


def pack_2bit_mask(pixels: bytes) -> bytes:
    """将 307200 像素 (0..3) 每 4 像素小端打包为 76800 字节 (mask[idx >> 2] bit[2*(idx&3)..+1])。"""
    if len(pixels) != ZVP_POSE_PIXELS:
        raise ValueError(f"期望 {ZVP_POSE_PIXELS} 像素，实际 {len(pixels)}")
    if np is not None:
        arr = np.frombuffer(pixels, dtype=np.uint8)
        if arr.max() > 3:
            raise ValueError("非法像素值 (仅允许 0..3)")
        q = arr.reshape(-1, 4)
        packed = q[:, 0] | (q[:, 1] << 2) | (q[:, 2] << 4) | (q[:, 3] << 6)
        return packed.tobytes()
    packed_b = bytearray(ZVP_POSE_MASK_BYTES)
    for bi in range(ZVP_POSE_MASK_BYTES):
        base = bi * 4
        p0, p1, p2, p3 = pixels[base], pixels[base + 1], pixels[base + 2], pixels[base + 3]
        if (p0 | p1 | p2 | p3) > 3:
            raise ValueError("非法像素值 (仅允许 0..3)")
        packed_b[bi] = p0 | (p1 << 2) | (p2 << 4) | (p3 << 6)
    return bytes(packed_b)


def unpack_2bit_mask(packed: bytes) -> bytes:
    """将 76800 字节 2-bit 掩码展开为 307200 像素 (0..3) 便于校验/预览。"""
    if len(packed) != ZVP_POSE_MASK_BYTES:
        raise ValueError(f"掩码字节数错误: {len(packed)} != {ZVP_POSE_MASK_BYTES}")
    if np is not None:
        arr = np.frombuffer(packed, dtype=np.uint8)
        out = np.empty((ZVP_POSE_MASK_BYTES, 4), dtype=np.uint8)
        out[:, 0] = arr & 0x03
        out[:, 1] = (arr >> 2) & 0x03
        out[:, 2] = (arr >> 4) & 0x03
        out[:, 3] = (arr >> 6) & 0x03
        return out.reshape(-1).tobytes()
    out_b = bytearray(ZVP_POSE_PIXELS)
    for bi, b in enumerate(packed):
        base = bi * 4
        out_b[base] = b & 0x03
        out_b[base + 1] = (b >> 2) & 0x03
        out_b[base + 2] = (b >> 4) & 0x03
        out_b[base + 3] = (b >> 6) & 0x03
    return bytes(out_b)


def rle_encode_2bit(pixels: bytes) -> bytes:
    """
    先打包为 76800 B 2-bit 掩码，再按字节级 RLE 压缩（兼容 Cortex-A5 高速 memset/memcpy 解码）：
      - 00xxxxxx (1 B): 连续 (x+1) 个 0x00 字节 [1..64]
      - 01xxxxxx lo (2 B): 连续 (((x<<8)|lo)+1) 个 0x00 字节 [1..16384]
      - 10xxxxxx val (2 B): 重复 val 字节 (x+2) 次 [2..65]
      - 11xxxxxx + (x+1) B: 原样拷贝 (x+1) 字节 [1..64]
    """
    raw = pack_2bit_mask(pixels)
    n = len(raw)
    out = bytearray()
    i = 0
    lit = bytearray()

    def flush_lit() -> None:
        nonlocal lit
        pos = 0
        while pos < len(lit):
            chunk = lit[pos : pos + 64]
            out.append(0xC0 | (len(chunk) - 1))
            out.extend(chunk)
            pos += len(chunk)
        lit.clear()

    while i < n:
        b = raw[i]
        if b == 0:
            run = 1
            limit = min(n, i + 16384)
            while i + run < limit and raw[i + run] == 0:
                run += 1
            if run >= 2 or not lit:
                flush_lit()
                rm1 = run - 1
                if run <= 64:
                    out.append(rm1)
                else:
                    out.append(0x40 | (rm1 >> 8))
                    out.append(rm1 & 0xFF)
                i += run
                continue

        run = 1
        limit = min(n, i + 65)
        while i + run < limit and raw[i + run] == b:
            run += 1
        if run >= 3:
            flush_lit()
            out.append(0x80 | (run - 2))
            out.append(b)
            i += run
        else:
            lit.append(b)
            i += 1
            if len(lit) >= 64:
                flush_lit()

    flush_lit()
    return bytes(out)


def rle_decode_2bit(data: bytes, expected_pixels: int = ZVP_POSE_PIXELS) -> bytes:
    """解码字节级 RLE 流并展开为每像素 1 字节 (值 0..3) 便于校验。"""
    expected_bytes = expected_pixels // 4
    out = bytearray()
    pos = 0
    total = len(data)
    while pos < total:
        tag = data[pos]
        pos += 1
        op = (tag >> 6) & 0x03
        arg = tag & 0x3F
        if op == 0:
            run = arg + 1
            if len(out) + run > expected_bytes:
                raise ValueError("RLE 短零行程溢出")
            out.extend(b"\x00" * run)
        elif op == 1:
            if pos >= total:
                raise ValueError("RLE 长零行程截断")
            lo = data[pos]
            pos += 1
            run = ((arg << 8) | lo) + 1
            if len(out) + run > expected_bytes:
                raise ValueError("RLE 长零行程溢出")
            out.extend(b"\x00" * run)
        elif op == 2:
            if pos >= total:
                raise ValueError("RLE 重复行程截断")
            val = data[pos]
            pos += 1
            run = arg + 2
            if len(out) + run > expected_bytes:
                raise ValueError("RLE 重复行程溢出")
            out.extend(bytes([val]) * run)
        else:
            run = arg + 1
            if pos + run > total or len(out) + run > expected_bytes:
                raise ValueError("RLE 字面量段越界")
            out.extend(data[pos : pos + run])
            pos += run

    if len(out) != expected_bytes:
        raise ValueError(f"RLE 解码字节数不足: {len(out)} != {expected_bytes}")
    return unpack_2bit_mask(bytes(out))


def add_1px_outline_and_aa(
    core_mask: Image.Image,
    aa_alpha: Image.Image | None = None,
    core_thresh: int = 140,
    detail_thresh: int = 58,
) -> bytes:
    """
    由主轮廓层 (core_mask) 与次级细线/AA 层 (aa_alpha) 生成 640x480 2-bit 掩码：
      - val=2: 主轮廓核心像素（实线高亮）
      - val=1: 仅紧贴主轮廓外围 1px 的柔和暗描边（次级细线不包黑边，保留立体轻盈感）
      - val=3: 内部 3D 结构细线 / 半透明抗锯齿边缘
      - val=0: 全透明
    """
    w, h = ZVP_POSE_W, ZVP_POSE_H
    if core_mask.size != (w, h):
        raise ValueError(f"掩码尺寸错误: {core_mask.size}")

    core_l = core_mask.convert("L")
    # 4-邻域十字膨胀生成更纤细干净的 1px 外描边（避免 8-邻域在斜线拐角堆积黑坨）
    if np is not None:
        c = np.asarray(core_l, dtype=np.uint8)
        d_src = np.asarray(aa_alpha.convert("L"), dtype=np.uint8) if aa_alpha is not None else c
        is_core = c >= core_thresh
        dil4 = is_core.copy()
        dil4[1:, :] |= is_core[:-1, :]
        dil4[:-1, :] |= is_core[1:, :]
        dil4[:, 1:] |= is_core[:, :-1]
        dil4[:, :-1] |= is_core[:, 1:]
        out = np.zeros((h, w), dtype=np.uint8)
        out[d_src >= detail_thresh] = 3
        out[dil4 & ~is_core] = 1
        out[is_core] = 2
        return out.reshape(-1).tobytes()

    dilated = core_l.filter(ImageFilter.MaxFilter(3))
    core_px = core_l.tobytes()
    dil_px = dilated.tobytes()
    aa_px = aa_alpha.convert("L").tobytes() if aa_alpha is not None else core_px

    out_b = bytearray(w * h)
    for idx in range(w * h):
        cv = core_px[idx]
        if cv >= core_thresh:
            out_b[idx] = 2
        elif dil_px[idx] >= core_thresh:
            out_b[idx] = 1
        elif aa_px[idx] >= detail_thresh:
            out_b[idx] = 3
        else:
            out_b[idx] = 0
    return bytes(out_b)


def resolve_portrait_decision(img_w: int, img_h: int, portrait_mode: str | bool) -> bool:
    """解析 portrait 参数（支持 bool 或 'auto'/'on'/'off'）。"""
    if isinstance(portrait_mode, bool):
        return portrait_mode
    m = str(portrait_mode).strip().lower()
    if m in ("on", "true", "1", "yes"):
        return True
    if m in ("off", "false", "0", "no"):
        return False
    # auto: 竖版人像图 (h > w * 1.08) 自动逆时针旋转 90° 铺满 640x480
    return img_h > int(img_w * 1.08)


def _fit_to_640x480(gray: Image.Image) -> Image.Image:
    """等比居中缩放至 640x480 画布（保持完整构图不裁切）。"""
    iw, ih = gray.size
    ratio = min(ZVP_POSE_W / max(1, iw), ZVP_POSE_H / max(1, ih))
    nw = max(1, min(ZVP_POSE_W, int(round(iw * ratio))))
    nh = max(1, min(ZVP_POSE_H, int(round(ih * ratio))))
    resized = gray.resize((nw, nh), Image.Resampling.LANCZOS)
    canvas = Image.new("L", (ZVP_POSE_W, ZVP_POSE_H), 0)
    canvas.paste(resized, ((ZVP_POSE_W - nw) // 2, (ZVP_POSE_H - nh) // 2))
    return canvas


def _suppress_isolated_speckles(gray: Image.Image, thresh: int = 160) -> Image.Image:
    """抑制孤立 1px JPEG 振铃噪点而不损伤真实细线。"""
    if np is not None:
        arr = np.asarray(gray, dtype=np.uint8).copy()
        nz = (arr > 0).astype(np.uint8)
        nb = np.zeros_like(nz)
        nb[1:, :] += nz[:-1, :]
        nb[:-1, :] += nz[1:, :]
        nb[:, 1:] += nz[:, :-1]
        nb[:, :-1] += nz[:, 1:]
        nb[1:, 1:] += nz[:-1, :-1]
        nb[1:, :-1] += nz[:-1, 1:]
        nb[:-1, 1:] += nz[1:, :-1]
        nb[:-1, :-1] += nz[1:, 1:]
        arr[(nb == 0) & (arr < thresh)] = 0
        return Image.fromarray(arr, mode="L")
    c_raw = bytearray(gray.tobytes())
    med = gray.filter(ImageFilter.MaxFilter(3)).tobytes()
    blur = gray.filter(ImageFilter.BoxBlur(1)).tobytes()
    for i in range(len(c_raw)):
        if c_raw[i] > 0 and blur[i] < 20 and med[i] == c_raw[i] and c_raw[i] < thresh:
            c_raw[i] = 0
    return Image.frombytes("L", gray.size, bytes(c_raw))


# ============================================================================
# 路线 1：高质量线稿双层保留转换 (外粗主轮廓 + 内部细结构线)
# ============================================================================

def image_to_pose_mask(
    img: Image.Image,
    portrait: str | bool = "auto",
    thicken: int = 1,
    style: str = "dual",
) -> tuple[bytes, int]:
    """
    将任意 PNG / JPG / WebP 线稿转换为 640x480 2-bit 立体双层掩码。
    返回 (pixels_0_3_bytes, flags)。

    style:
      - "dual"  (默认): 深色主轮廓 -> val=2(+1px柔和描边), 浅灰/细结构线 -> val=3(无黑边不加粗)
      - "crisp" : 极细锐利，不额外加粗
      - "bold"  : 户外强光加粗
    """
    img = ImageOps.exif_transpose(img)
    use_portrait = resolve_portrait_decision(img.width, img.height, portrait)
    flags = ZVP_POSE_FLAG_PORTRAIT_SRC if use_portrait else 0
    if use_portrait:
        # 顺时针旋转 90 度：右手握持手柄/快门朝上竖拍时 (x=639 为上方)，人像头朝右缘直接垂直站立
        img = img.rotate(-90, expand=True)

    # 1. 提取前景强度灰度图 (0=背景, 255=最深主线)
    has_alpha = False
    if img.mode in ("RGBA", "LA", "PA"):
        rgba = img.convert("RGBA")
        alpha_band = rgba.getchannel("A")
        hist = alpha_band.histogram()
        trans_count = sum(hist[:128])
        if trans_count > (rgba.width * rgba.height) // 20:
            has_alpha = True
            # 若 RGB 通道内部也有深浅层次（例如黑线主轮廓 + 灰线细结构），结合亮度权重保留层次
            if np is not None:
                a_arr = np.asarray(alpha_band, dtype=np.float32)
                lum = np.asarray(rgba.convert("L"), dtype=np.float32)
                fg_mask = a_arr > 40.0
                if np.any(fg_mask):
                    # 判断是否为暗色线条（均亮 < 128）或亮色线条（均亮 >= 128）
                    med_lum = float(np.median(lum[fg_mask]))
                    if med_lum < 128.0:
                        tone = np.clip((255.0 - lum) / 255.0, 0.35, 1.0)
                    else:
                        tone = np.clip(lum / 255.0, 0.35, 1.0)
                    fg_gray = Image.fromarray(np.clip(a_arr * tone, 0, 255).astype(np.uint8), mode="L")
                else:
                    fg_gray = alpha_band
            else:
                fg_gray = alpha_band

    if not has_alpha:
        gray = img.convert("L")
        iw, ih = gray.size
        samples: list[int] = []
        cw = min(12, iw)
        ch = min(12, ih)
        for bx in (0, max(0, iw - cw)):
            for by in (0, max(0, ih - ch)):
                samples.extend(gray.crop((bx, by, bx + cw, by + ch)).tobytes())
        samples.sort()
        bg_luma = samples[len(samples) // 2] if samples else 255
        if np is not None:
            raw = np.asarray(gray, dtype=np.int32)
            diff = (bg_luma - raw) if bg_luma >= 128 else (raw - bg_luma)
            denom = max(64, (bg_luma - 18) if bg_luma >= 128 else (238 - bg_luma))
            fg = np.where(diff <= 20, 0, np.clip((diff * 255) // denom, 0, 255)).astype(np.uint8)
            fg_gray = Image.fromarray(fg, mode="L")
        else:
            raw_b = gray.tobytes()
            fg_b = bytearray(len(raw_b))
            denom = max(64, (bg_luma - 18) if bg_luma >= 128 else (238 - bg_luma))
            if bg_luma >= 128:
                for i, p in enumerate(raw_b):
                    d = bg_luma - p
                    fg_b[i] = 0 if d <= 20 else min(255, int(d * 255 / denom))
            else:
                for i, p in enumerate(raw_b):
                    d = p - bg_luma
                    fg_b[i] = 0 if d <= 20 else min(255, int(d * 255 / denom))
            fg_gray = Image.frombytes("L", (iw, ih), bytes(fg_b))

    # 归一化峰值（保留强/弱对比，避免灰蒙蒙图整体偏弱）
    if np is not None:
        arr = np.asarray(fg_gray, dtype=np.uint8)
        nz = arr[arr > 24]
        if nz.size > 0:
            p98 = float(np.percentile(nz, 98))
            if 36.0 < p98 < 225.0:
                arr = np.clip(arr.astype(np.float32) * (255.0 / p98), 0, 255).astype(np.uint8)
                fg_gray = Image.fromarray(arr, mode="L")
    else:
        mx = max(fg_gray.tobytes()) if fg_gray.width * fg_gray.height > 0 else 0
        if 36 < mx < 220:
            fg_gray = fg_gray.point(lambda x: min(255, int(x * 255.0 / mx)))

    iw, ih = fg_gray.size
    ratio = min(ZVP_POSE_W / max(1, iw), ZVP_POSE_H / max(1, ih))

    # 高分辨率细线在大幅缩小时容易变淡，温和保真而不糊成粗条：
    # 仅对主线保护 1px（取 60% MaxFilter + 40% 原图混合，保留细线灰度差）
    if style != "crisp" and thicken > 0 and ratio < 0.65:
        dil = fg_gray.filter(ImageFilter.MaxFilter(3))
        if style == "bold" or thicken >= 2:
            fg_gray = dil
        else:
            # dual 模式：高强度主线适度防断线，细灰线保持原有轻盈度
            if np is not None:
                a0 = np.asarray(fg_gray, dtype=np.float32)
                ad = np.asarray(dil, dtype=np.float32)
                boost = np.where(ad >= 170.0, np.maximum(a0, ad * 0.85), np.maximum(a0, ad * 0.52))
                fg_gray = Image.fromarray(np.clip(boost, 0, 255).astype(np.uint8), mode="L")
            else:
                fg_gray = ImageChops.blend(fg_gray, dil, 0.55)

    canvas = _suppress_isolated_speckles(_fit_to_640x480(fg_gray))

    if style == "bold" or thicken >= 2:
        core = canvas.filter(ImageFilter.MaxFilter(3))
        detail = ImageChops.lighter(canvas, core.point(lambda x: x // 2))
        return add_1px_outline_and_aa(core, detail, core_thresh=135, detail_thresh=64), flags

    if style == "crisp":
        return add_1px_outline_and_aa(canvas, canvas, core_thresh=165, detail_thresh=55), flags

    # 默认 dual 双层模式：
    # - 强主轮廓 (val=2 + 1px 微暗描边 val=1): >= 152
    # - 次级细结构 / 3D 辅助线 (val=3, 无黑边): 48..151
    return add_1px_outline_and_aa(canvas, canvas, core_thresh=152, detail_thresh=48), flags


# ============================================================================
# 路线 3：实拍人像照片直接抽引导线 (--from-photo)
# ============================================================================

def _box_blur_f32(arr: "np.ndarray", radius: int) -> "np.ndarray":
    """纯 NumPy 可分离 O(1) 盒式平滑，用于快速计算焦点能量与显著性。"""
    if radius <= 0:
        return arr.copy()
    k = 2 * radius + 1
    # 横向
    p = np.pad(arr, ((0, 0), (radius, radius)), mode="edge")
    cs = np.cumsum(np.pad(p, ((0, 0), (1, 0)), mode="constant"), axis=1)
    tmp = (cs[:, k:] - cs[:, :-k]) / float(k)
    # 纵向
    p2 = np.pad(tmp, ((radius, radius), (0, 0)), mode="edge")
    cs2 = np.cumsum(np.pad(p2, ((1, 0), (0, 0)), mode="constant"), axis=0)
    return (cs2[k:, :] - cs2[:-k, :]) / float(k)


def _bilateral_smooth_luma(luma: "np.ndarray", radius: int = 3, sigma_r: float = 22.0) -> "np.ndarray":
    """纯 NumPy 保边双边滤波：抹平皮肤纹理/衣物噪点，同时锐利保留下颌/肩颈/肢体遮挡边界。"""
    h, w = luma.shape
    padded = np.pad(luma, ((radius, radius), (radius, radius)), mode="edge")
    num = np.zeros((h, w), dtype=np.float32)
    den = np.zeros((h, w), dtype=np.float32)
    inv_2sr2 = -0.5 / (sigma_r * sigma_r)
    inv_2ss2 = -0.5 / ((radius * 0.85) ** 2 + 1e-6)
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            ws = float(np.exp((dx * dx + dy * dy) * inv_2ss2))
            shifted = padded[radius + dy : radius + dy + h, radius + dx : radius + dx + w]
            diff = shifted - luma
            wr = np.exp((diff * diff) * inv_2sr2)
            w_tot = ws * wr
            num += w_tot * shifted
            den += w_tot
    return num / np.maximum(den, 1e-6)


def _morph_dilate(mask: "np.ndarray", r: int) -> "np.ndarray":
    out = mask.copy()
    for _ in range(r):
        p = np.pad(out, 1, mode="edge")
        out = (
            p[1:-1, 1:-1]
            | p[:-2, 1:-1]
            | p[2:, 1:-1]
            | p[1:-1, :-2]
            | p[1:-1, 2:]
            | p[:-2, :-2]
            | p[:-2, 2:]
            | p[2:, :-2]
            | p[2:, 2:]
        )
    return out


def _morph_erode(mask: "np.ndarray", r: int) -> "np.ndarray":
    return ~_morph_dilate(~mask, r)


def _keep_largest_component(mask: "np.ndarray", min_ratio: float = 0.03) -> "np.ndarray":
    """保留面积最大（偏居中优先）的前景连通域，并填充内部空洞。"""
    h, w = mask.shape
    visited = np.zeros((h, w), dtype=np.uint8)
    best_pixels: list[tuple[int, int]] = []
    best_score = -1.0
    cy0, cx0 = h * 0.52, w * 0.50

    ys, xs = np.nonzero(mask)
    for sy, sx in zip(ys.tolist(), xs.tolist()):
        if visited[sy, sx]:
            continue
        q = deque([(sy, sx)])
        visited[sy, sx] = 1
        comp: list[tuple[int, int]] = []
        sum_y = 0
        sum_x = 0
        while q:
            y, x = q.popleft()
            comp.append((y, x))
            sum_y += y
            sum_x += x
            for ny, nx in ((y - 1, x), (y + 1, x), (y, x - 1), (y, x + 1)):
                if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not visited[ny, nx]:
                    visited[ny, nx] = 1
                    q.append((ny, nx))
        area = len(comp)
        if area < int(h * w * min_ratio):
            continue
        my = sum_y / area
        mx = sum_x / area
        # 居中加权得分：避免把画面边缘大块纯色物体误当主角
        dist = ((mx - cx0) / (w * 0.5)) ** 2 + ((my - cy0) / (h * 0.5)) ** 2
        score = area * (1.0 / (1.0 + 0.65 * dist))
        if score > best_score:
            best_score = score
            best_pixels = comp

    out = np.zeros((h, w), dtype=bool)
    if best_pixels:
        py, px = zip(*best_pixels)
        out[np.array(py), np.array(px)] = True

    # 从四边洪水填充背景，自动闭合主体内部空洞
    bg = np.zeros((h, w), dtype=bool)
    q = deque()
    for x in range(w):
        if not out[0, x]:
            bg[0, x] = True
            q.append((0, x))
        if not out[h - 1, x]:
            bg[h - 1, x] = True
            q.append((h - 1, x))
    for y in range(h):
        if not out[y, 0] and not bg[y, 0]:
            bg[y, 0] = True
            q.append((y, 0))
        if not out[y, w - 1] and not bg[y, w - 1]:
            bg[y, w - 1] = True
            q.append((y, w - 1))
    while q:
        y, x = q.popleft()
        for ny, nx in ((y - 1, x), (y + 1, x), (y, x - 1), (y, x + 1)):
            if 0 <= ny < h and 0 <= nx < w and not out[ny, nx] and not bg[ny, nx]:
                bg[ny, nx] = True
                q.append((ny, nx))
    return ~bg


def _estimate_subject_mask_builtin(rgb_img: Image.Image) -> "np.ndarray":
    """
    零大模型内置人像主体分割（纯 NumPy + Pillow）：
    结合 [背景边界色彩差异] + [大光圈焦点清晰度能量] + [中心人像先验] 做两轮前景/背景颜色聚类迭代。
    """
    # 在 320 宽工作分辨率上快速分割再平滑上采样
    w0, h0 = rgb_img.size
    scale = min(1.0, 320.0 / max(w0, h0))
    sw = max(64, int(round(w0 * scale)))
    sh = max(64, int(round(h0 * scale)))
    small = rgb_img.resize((sw, sh), Image.Resampling.LANCZOS)
    rgb = np.asarray(small, dtype=np.float32)  # (sh, sw, 3)

    # 1. 近似 Lab/YCbCr 感知色彩空间
    y_ch = 0.299 * rgb[:, :, 0] + 0.587 * rgb[:, :, 1] + 0.114 * rgb[:, :, 2]
    cb = (rgb[:, :, 2] - y_ch) * 0.564
    cr = (rgb[:, :, 0] - y_ch) * 0.713
    feat = np.stack([y_ch * 0.75, cb * 1.4, cr * 1.4], axis=-1)

    # 2. 四边边界采样构建背景调色板（取上/左/右三边，底部往往有人像躯干/衣摆）
    bw = max(4, sw // 16)
    bh = max(4, sh // 16)
    border_pts = np.concatenate(
        [
            feat[:bh, :, :].reshape(-1, 3),
            feat[:, :bw, :].reshape(-1, 3),
            feat[:, sw - bw :, :].reshape(-1, 3),
        ],
        axis=0,
    )
    # 简易 6 簇背景代表色（均匀分位采样 + 3 轮 k-means）
    step = max(1, len(border_pts) // 6)
    bg_centers = border_pts[::step][:6].copy()
    for _ in range(4):
        d2 = np.sum((border_pts[:, None, :] - bg_centers[None, :, :]) ** 2, axis=2)
        lbl = np.argmin(d2, axis=1)
        for k in range(len(bg_centers)):
            pts = border_pts[lbl == k]
            if len(pts) > 0:
                bg_centers[k] = pts.mean(axis=0)

    flat = feat.reshape(-1, 3)
    d2_bg = np.min(np.sum((flat[:, None, :] - bg_centers[None, :, :]) ** 2, axis=2), axis=1)
    color_sal = np.sqrt(d2_bg).reshape(sh, sw)
    color_sal /= max(15.0, float(np.percentile(color_sal, 95)))
    color_sal = np.clip(color_sal, 0.0, 1.5)

    # 3. 局部清晰度能量图（人像照常见浅景深：主体锐利，背景虚化）
    p = np.pad(y_ch, 1, mode="edge")
    lap = np.abs(4.0 * y_ch - p[:-2, 1:-1] - p[2:, 1:-1] - p[1:-1, :-2] - p[1:-1, 2:])
    focus_map = _box_blur_f32(lap, radius=max(4, min(sw, sh) // 28))
    focus_map /= max(4.0, float(np.percentile(focus_map, 95)))
    focus_map = np.clip(focus_map, 0.0, 1.4)

    # 4. 柔化人像构图空间先验（允许偏三分线，底部可延展至下边缘）
    yy, xx = np.mgrid[0:sh, 0:sw].astype(np.float32)
    nx = (xx / max(1, sw - 1) - 0.5) / 0.44
    ny = (yy / max(1, sh - 1) - 0.58) / 0.52
    prior = np.exp(-0.5 * (nx * nx + ny * ny))

    score = (0.58 * color_sal + 0.42 * focus_map) * (0.45 + 0.55 * prior)
    score = _box_blur_f32(score, radius=3)

    # 自适应初值门限 + 2 轮前景/背景色彩模型精化
    th = max(0.32, float(np.percentile(score, 58)))
    fg = score >= th

    for _ in range(2):
        if fg.sum() < 40 or (~fg).sum() < 40:
            break
        fg_pts = flat[fg.reshape(-1)]
        bg_pts = flat[(~fg).reshape(-1)]
        fg_step = max(1, len(fg_pts) // 5)
        fg_c = fg_pts[::fg_step][:5].copy()
        for _ in range(3):
            d2f = np.sum((fg_pts[:, None, :] - fg_c[None, :, :]) ** 2, axis=2)
            lf = np.argmin(d2f, axis=1)
            for k in range(len(fg_c)):
                pts = fg_pts[lf == k]
                if len(pts) > 0:
                    fg_c[k] = pts.mean(axis=0)
        bg_step = max(1, len(bg_pts) // 6)
        bg_c = bg_pts[::bg_step][:6].copy()
        for _ in range(3):
            d2b = np.sum((bg_pts[:, None, :] - bg_c[None, :, :]) ** 2, axis=2)
            lb = np.argmin(d2b, axis=1)
            for k in range(len(bg_c)):
                pts = bg_pts[lb == k]
                if len(pts) > 0:
                    bg_c[k] = pts.mean(axis=0)

        df = np.sqrt(np.min(np.sum((flat[:, None, :] - fg_c[None, :, :]) ** 2, axis=2), axis=1)).reshape(sh, sw)
        db = np.sqrt(np.min(np.sum((flat[:, None, :] - bg_c[None, :, :]) ** 2, axis=2), axis=1)).reshape(sh, sw)
        prob = (db / (df + db + 1e-3)) * 0.72 + np.clip(focus_map, 0, 1) * 0.16 + prior * 0.12
        prob = _box_blur_f32(prob, radius=2)
        fg = prob >= 0.50

    fg = _morph_erode(_morph_dilate(fg, 2), 2)
    fg = _keep_largest_component(fg, min_ratio=0.025)
    # 轻度平滑轮廓边界
    mask_im = Image.fromarray((fg.astype(np.uint8) * 255), mode="L")
    mask_im = mask_im.resize((w0, h0), Image.Resampling.BILINEAR).filter(ImageFilter.GaussianBlur(1.2))
    return np.asarray(mask_im, dtype=np.uint8) >= 128


def _extract_subject_mask(
    rgb_img: Image.Image,
    mask_path: pathlib.Path | None = None,
    use_rembg: bool = True,
) -> tuple["np.ndarray", str]:
    """获取主体二值掩码，返回 (bool_mask_HxW, backend_tag)。"""
    if mask_path is not None:
        with Image.open(mask_path) as m:
            m = ImageOps.exif_transpose(m)
            if m.mode in ("RGBA", "LA"):
                m = m.getchannel("A")
            else:
                m = m.convert("L")
            if m.size != rgb_img.size:
                m = m.resize(rgb_img.size, Image.Resampling.BILINEAR)
            return np.asarray(m, dtype=np.uint8) >= 128, "custom_mask"

    if use_rembg:
        try:
            from rembg import remove as rembg_remove  # type: ignore

            m_im = rembg_remove(rgb_img, only_mask=True)
            m_arr = np.asarray(m_im.convert("L"), dtype=np.uint8)
            if m_arr.shape != (rgb_img.height, rgb_img.width):
                m_im = m_im.convert("L").resize(rgb_img.size, Image.Resampling.BILINEAR)
                m_arr = np.asarray(m_im, dtype=np.uint8)
            return m_arr >= 128, "rembg"
        except Exception:
            pass

    return _estimate_subject_mask_builtin(rgb_img), "builtin_focus_color"


def _prune_short_edge_components(edge_mask: "np.ndarray", min_pixels: int = 16) -> "np.ndarray":
    """剔除内部边缘中的细碎噪点短段，只保留连贯的立体结构曲线。"""
    h, w = edge_mask.shape
    visited = np.zeros((h, w), dtype=np.uint8)
    out = np.zeros((h, w), dtype=bool)
    ys, xs = np.nonzero(edge_mask)
    for sy, sx in zip(ys.tolist(), xs.tolist()):
        if visited[sy, sx]:
            continue
        q = deque([(sy, sx)])
        visited[sy, sx] = 1
        comp: list[tuple[int, int]] = []
        while q:
            y, x = q.popleft()
            comp.append((y, x))
            for dy in (-1, 0, 1):
                ny = y + dy
                if ny < 0 or ny >= h:
                    continue
                for dx in (-1, 0, 1):
                    if dy == 0 and dx == 0:
                        continue
                    nx = x + dx
                    if 0 <= nx < w and edge_mask[ny, nx] and not visited[ny, nx]:
                        visited[ny, nx] = 1
                        q.append((ny, nx))
        if len(comp) >= min_pixels:
            py, px = zip(*comp)
            out[np.array(py), np.array(px)] = True
    return out


def _extract_internal_structure_edges(
    rgb_canvas: "np.ndarray",
    inner_mask: "np.ndarray",
    detail_level: float = 0.5,
) -> "np.ndarray":
    """
    在主体掩码内部提取立体 3D 结构线（下颌/肩颈/手臂遮挡/衣褶）：
    保边双边平滑 -> 彩色通道联合 Sobel -> 非极大值抑制(NMS) -> 滞后双阈值 -> 剔除短碎噪点。
    """
    if not np.any(inner_mask):
        return np.zeros(inner_mask.shape, dtype=bool)

    luma = (
        0.299 * rgb_canvas[:, :, 0]
        + 0.587 * rgb_canvas[:, :, 1]
        + 0.114 * rgb_canvas[:, :, 2]
    ).astype(np.float32)

    # 保边滤波抹平皮肤纹理与碎花，保留结构转折
    smooth_y = _bilateral_smooth_luma(luma, radius=3, sigma_r=24.0)
    # 同步利用色度边界（例如皮肤与浅色衣服/头发边界亮度相近但色相不同）
    cb = _box_blur_f32((rgb_canvas[:, :, 2].astype(np.float32) - luma) * 0.564, 2)
    cr = _box_blur_f32((rgb_canvas[:, :, 0].astype(np.float32) - luma) * 0.713, 2)

    def sobel(ch: "np.ndarray") -> tuple["np.ndarray", "np.ndarray"]:
        p = np.pad(ch, 1, mode="edge")
        gx = (
            -p[:-2, :-2]
            + p[:-2, 2:]
            - 2.0 * p[1:-1, :-2]
            + 2.0 * p[1:-1, 2:]
            - p[2:, :-2]
            + p[2:, 2:]
        ) * 0.25
        gy = (
            -p[:-2, :-2]
            - 2.0 * p[:-2, 1:-1]
            - p[:-2, 2:]
            + p[2:, :-2]
            + 2.0 * p[2:, 1:-1]
            + p[2:, 2:]
        ) * 0.25
        return gx, gy

    gx_y, gy_y = sobel(smooth_y)
    gx_cb, gy_cb = sobel(cb)
    gx_cr, gy_cr = sobel(cr)

    mag_y = np.hypot(gx_y, gy_y)
    mag_c = np.hypot(gx_cb, gy_cb) + np.hypot(gx_cr, gy_cr)
    mag = np.maximum(mag_y, mag_c * 1.15)
    mag = np.where(inner_mask, mag, 0.0)

    # 非极大值抑制 (4 方向量化) -> 干净的 1px 骨架细线
    ang = (np.degrees(np.arctan2(gy_y, gx_y)) + 180.0) % 180.0
    pm = np.pad(mag, 1, mode="constant")
    nms = np.zeros_like(mag)

    # 0 deg (水平梯度 -> 比较左右)
    m0 = (ang < 22.5) | (ang >= 157.5)
    nms[m0] = np.where(
        (mag[m0] >= pm[1:-1, :-2][m0]) & (mag[m0] >= pm[1:-1, 2:][m0]), mag[m0], 0.0
    )
    # 45 deg
    m45 = (ang >= 22.5) & (ang < 67.5)
    nms[m45] = np.where(
        (mag[m45] >= pm[:-2, 2:][m45]) & (mag[m45] >= pm[2:, :-2][m45]), mag[m45], 0.0
    )
    # 90 deg (垂直梯度 -> 比较上下)
    m90 = (ang >= 67.5) & (ang < 112.5)
    nms[m90] = np.where(
        (mag[m90] >= pm[:-2, 1:-1][m90]) & (mag[m90] >= pm[2:, 1:-1][m90]), mag[m90], 0.0
    )
    # 135 deg
    m135 = (ang >= 112.5) & (ang < 157.5)
    nms[m135] = np.where(
        (mag[m135] >= pm[:-2, :-2][m135]) & (mag[m135] >= pm[2:, 2:][m135]), mag[m135], 0.0
    )

    # 按主体内部梯度分布自适应设定滞后双阈值
    detail_clamped = max(0.0, min(1.0, float(detail_level)))
    nz = nms[nms > 2.0]
    if nz.size < 20:
        return np.zeros(inner_mask.shape, dtype=bool)
    # detail 越高，阈值越低，保留更多内部结构线
    hi_pct = 90.0 - detail_clamped * 24.0  # 0.5 -> 78th percentile
    hi_th = max(7.5, float(np.percentile(nz, hi_pct)))
    lo_th = hi_th * 0.48

    strong = nms >= hi_th
    weak = (nms >= lo_th) & ~strong

    # 滞后连接：从强边缘出发追踪弱边缘
    h, w = nms.shape
    edges = strong.copy()
    q = deque(zip(*np.nonzero(strong)))
    while q:
        y, x = q.popleft()
        for dy in (-1, 0, 1):
            ny = y + dy
            if ny < 0 or ny >= h:
                continue
            for dx in (-1, 0, 1):
                if dy == 0 and dx == 0:
                    continue
                nx = x + dx
                if 0 <= nx < w and weak[ny, nx] and not edges[ny, nx]:
                    edges[ny, nx] = True
                    q.append((ny, nx))

    min_len = int(round(24 - detail_clamped * 12))  # 0.5 -> 18px
    return _prune_short_edge_components(edges, min_pixels=max(10, min_len))


def photo_to_pose_mask(
    img: Image.Image,
    portrait: str | bool = "auto",
    detail: float = 0.5,
    mask_path: pathlib.Path | None = None,
    use_rembg: bool = True,
) -> tuple[bytes, int, str]:
    """
    路线 3：从真实人像照片抽取 640x480 2-bit 立体姿势引导线。
    返回 (pixels_0_3_bytes, flags, seg_backend)。
    """
    if np is None:
        raise RuntimeError("--from-photo 需要安装 numpy（请使用 uv run --with pillow --with numpy）")

    img = ImageOps.exif_transpose(img).convert("RGB")
    use_portrait = resolve_portrait_decision(img.width, img.height, portrait)
    flags = ZVP_POSE_FLAG_PORTRAIT_SRC if use_portrait else 0
    if use_portrait:
        img = img.rotate(-90, expand=True)

    # 先等比居中贴入 640x480 工作画布，保持与最终输出严格像素对齐
    iw, ih = img.size
    ratio = min(ZVP_POSE_W / max(1, iw), ZVP_POSE_H / max(1, ih))
    nw = max(1, min(ZVP_POSE_W, int(round(iw * ratio))))
    nh = max(1, min(ZVP_POSE_H, int(round(ih * ratio))))
    ox = (ZVP_POSE_W - nw) // 2
    oy = (ZVP_POSE_H - nh) // 2

    resized_rgb = img.resize((nw, nh), Image.Resampling.LANCZOS)
    fg_sub, backend = _extract_subject_mask(resized_rgb, mask_path=mask_path, use_rembg=use_rembg)

    canvas_rgb = np.zeros((ZVP_POSE_H, ZVP_POSE_W, 3), dtype=np.uint8)
    canvas_rgb[oy : oy + nh, ox : ox + nw] = np.asarray(resized_rgb, dtype=np.uint8)
    fg_mask = np.zeros((ZVP_POSE_H, ZVP_POSE_W), dtype=bool)
    fg_mask[oy : oy + nh, ox : ox + nw] = fg_sub

    # 1. 外轮廓主线（2px 平滑封闭轮廓 -> val=2，并加 1px 柔和黑描边 val=1）
    #    避免贴画布最边缘产生假框线：先把贴边外扩，仅保留主体与背景的真实边界
    eroded = _morph_erode(fg_mask, 2)
    outer_contour = fg_mask & ~eroded
    # 去掉紧贴图片有效区域下/左右裁切边框的直线假边缘（仅当主体本身顶到画面底边时，不在底边画封口横线）
    outer_contour[oy, :] = False
    outer_contour[oy + nh - 1, :] = False
    outer_contour[:, ox] = False
    outer_contour[:, ox + nw - 1] = False

    # 2. 内部 3D 结构线（严格限制在主体内部，不包黑边 -> val=3）
    inner_region = _morph_erode(fg_mask, 3)
    inner_edges = _extract_internal_structure_edges(canvas_rgb, inner_region, detail_level=detail)

    core_img = Image.fromarray((outer_contour.astype(np.uint8) * 255), mode="L")
    detail_img = Image.fromarray((inner_edges.astype(np.uint8) * 128), mode="L")
    pixels = add_1px_outline_and_aa(core_img, detail_img, core_thresh=140, detail_thresh=64)
    return pixels, flags, backend


# ============================================================================
# .zppose 打包、校验、可视化预览与内置 C 头文件导出
# ============================================================================

def build_zppose_bundle(entries: Sequence[tuple]) -> bytes:
    """
    将 [(name, category, flags, pixels) 或 (name, category, flags, pixels, angle), ...]
    自动按套组聚拢并按 正面->斜侧->侧面->俯视->仰视 排序，打包为标准 ZPPOS01 二进制流。
    """
    if not (1 <= len(entries) <= ZVP_POSE_MAX_ITEMS):
        raise ValueError(f"条目数必须在 1..{ZVP_POSE_MAX_ITEMS} 之间，当前 {len(entries)}")

    norm_entries: list[tuple[str, str, int, int, int, bytes]] = []
    for item in entries:
        if len(item) == 5:
            name, cat, flg, pix, ang = item
            gname, parsed_ang = parse_group_and_angle(name)
            if not ang:
                ang = parsed_ang
        else:
            name, cat, flg, pix = item
            gname, ang = parse_group_and_angle(name)
        norm_entries.append((gname, name, cat, flg, ang, pix))

    norm_entries.sort(key=lambda e: (e[0].lower(), ANGLE_SORT_RANK.get(e[4], 6), e[1].lower()))

    count = len(norm_entries)
    payload_start = ZVP_POSE_HEADER_SIZE + count * ZVP_POSE_ENTRY_SIZE

    index_buf = bytearray()
    payload_buf = bytearray()
    cur_off = payload_start

    for _gname, name, cat, flg, ang, pix in norm_entries:
        comp = rle_encode_2bit(pix)
        dec = rle_decode_2bit(comp)
        if dec != pix:
            raise AssertionError(f"条目 {name} RLE 往返不一致")

        dcrc = zlib.crc32(comp) & 0xFFFFFFFF
        eb = struct.pack(
            "<32sBBBBIII",
            utf8_truncate(name, 32),
            cat & 0xFF,
            flg & 0xFF,
            ang & 0xFF,
            0,
            cur_off,
            len(comp),
            dcrc,
        )
        assert len(eb) == ZVP_POSE_ENTRY_SIZE
        index_buf.extend(eb)
        payload_buf.extend(comp)
        cur_off += len(comp)

    hdr_no_crc = struct.pack(
        "<8sIHHHHII",
        ZVP_POSE_MAGIC,
        ZVP_POSE_VERSION,
        count,
        ZVP_POSE_W,
        ZVP_POSE_H,
        0,
        0,
        0,
    )
    hcrc = zlib.crc32(hdr_no_crc) & 0xFFFFFFFF
    hdr = hdr_no_crc + struct.pack("<I", hcrc)
    assert len(hdr) == ZVP_POSE_HEADER_SIZE
    return hdr + bytes(index_buf) + bytes(payload_buf)


def verify_zppose_bundle(raw: bytes) -> list[dict]:
    """严格解析并校验 .zppose 文件，返回条目信息字典列表。"""
    if len(raw) < ZVP_POSE_HEADER_SIZE:
        raise ValueError("文件小于 32B Header")
    magic, ver, count, w, h, _res0, flags, _res1, hcrc = struct.unpack(
        "<8sIHHHHIII", raw[:ZVP_POSE_HEADER_SIZE]
    )
    if magic != ZVP_POSE_MAGIC:
        raise ValueError(f"Magic 不匹配: {magic!r}")
    if ver != ZVP_POSE_VERSION:
        raise ValueError(f"版本不支持: {ver}")
    if w != ZVP_POSE_W or h != ZVP_POSE_H:
        raise ValueError(f"尺寸不支持: {w}x{h}")
    if not (1 <= count <= ZVP_POSE_MAX_ITEMS):
        raise ValueError(f"条目数非法: {count}")
    calc_hcrc = zlib.crc32(raw[:28]) & 0xFFFFFFFF
    if calc_hcrc != hcrc:
        raise ValueError(f"Header CRC 错误: 0x{calc_hcrc:08X} != 0x{hcrc:08X}")

    tbl_end = ZVP_POSE_HEADER_SIZE + count * ZVP_POSE_ENTRY_SIZE
    if len(raw) < tbl_end:
        raise ValueError("索引表截断")

    results = []
    for i in range(count):
        off = ZVP_POSE_HEADER_SIZE + i * ZVP_POSE_ENTRY_SIZE
        name_b, cat, eflags, eangle, _r1, d_off, d_len, d_crc = struct.unpack(
            "<32sBBBBIII", raw[off : off + ZVP_POSE_ENTRY_SIZE]
        )
        if d_off < tbl_end or d_off + d_len > len(raw) or d_len == 0:
            raise ValueError(f"条目 {i} 数据范围越界: off={d_off} len={d_len}")
        chunk = raw[d_off : d_off + d_len]
        calc_dcrc = zlib.crc32(chunk) & 0xFFFFFFFF
        if calc_dcrc != d_crc:
            raise ValueError(f"条目 {i} Data CRC 错误: 0x{calc_dcrc:08X} != 0x{d_crc:08X}")
        dec = rle_decode_2bit(chunk)
        name = name_b.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        gname, parsed_ang = parse_group_and_angle(name)
        eff_ang = eangle if eangle else parsed_ang
        results.append(
            {
                "index": i,
                "name": name,
                "group": gname,
                "angle": eff_ang,
                "category": cat,
                "flags": eflags,
                "data_len": d_len,
                "data_crc32": d_crc,
                "pixels": dec,
            }
        )
    return results


def render_preview_rgba(
    pixels: bytes,
    color: tuple[int, int, int] = (255, 170, 0),
    rotate_upright: bool = False,
) -> Image.Image:
    """将 2-bit 掩码转为 RGBA 预览图（匹配升级后的相机渲染层次：柔和黑描边 + 轻盈内结构线）。"""
    r, g, b = color
    lut = (
        bytes((0, 0, 0, 0)),
        bytes((0, 0, 0, 110)),   # 柔和 1px 暗描边
        bytes((r, g, b, 235)),   # 主轮廓
        bytes((r, g, b, 115)),   # 内部 3D 细结构线
    )
    rgba = bytearray(ZVP_POSE_PIXELS * 4)
    for i, v in enumerate(pixels):
        j = i * 4
        rgba[j : j + 4] = lut[v]
    im = Image.frombytes("RGBA", (ZVP_POSE_W, ZVP_POSE_H), bytes(rgba))
    if rotate_upright:
        im = im.rotate(90, expand=True)
    return im


def render_compare_overlay(src_img: Image.Image, pixels: bytes, flags: int) -> Image.Image:
    """将生成的引导线半透明叠加回原图，方便肉眼检验对齐与立体感。"""
    src = ImageOps.exif_transpose(src_img).convert("RGB")
    is_port = (flags & ZVP_POSE_FLAG_PORTRAIT_SRC) != 0
    if is_port:
        src = src.rotate(-90, expand=True)
    iw, ih = src.size
    ratio = min(ZVP_POSE_W / max(1, iw), ZVP_POSE_H / max(1, ih))
    nw = max(1, min(ZVP_POSE_W, int(round(iw * ratio))))
    nh = max(1, min(ZVP_POSE_H, int(round(ih * ratio))))
    ox = (ZVP_POSE_W - nw) // 2
    oy = (ZVP_POSE_H - nh) // 2
    base = Image.new("RGBA", (ZVP_POSE_W, ZVP_POSE_H), (24, 24, 24, 255))
    base.paste(src.resize((nw, nh), Image.Resampling.LANCZOS).convert("RGBA"), (ox, oy))
    ov = render_preview_rgba(pixels)
    comp = Image.alpha_composite(base, ov).convert("RGB")
    if is_port:
        comp = comp.rotate(90, expand=True)
    return comp


def emit_builtin_c_header(
    blob: bytes,
    out_path: pathlib.Path,
    entries_info: list[dict],
    source_desc: str = "tools/pack_pose_bundle.py export-builtin",
) -> None:
    """将校验通过的 ZPPOS01 包导出为 include/zvp_pose_builtin.h。"""
    lines: list[str] = [
        f"/* 自动生成文件，请勿手工修改；由 {source_desc} 生成 */",
        "#ifndef ZVP_POSE_BUILTIN_H",
        "#define ZVP_POSE_BUILTIN_H",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        f"#define ZVP_POSE_BUILTIN_COUNT {len(entries_info)}u",
        f"#define ZVP_POSE_BUILTIN_BYTES {len(blob)}u",
        "",
        f"/* 内置 {len(entries_info)} 套姿势引导包 (ZPPOS01):",
    ]
    for it in entries_info:
        cname = CAT_NAMES.get(it["category"], "自定义")
        lines.append(
            f" *  [{it['index']:02d}] {it['name']} ({cname}, flags=0x{it['flags']:02X}, {it['data_len']}B)"
        )
    lines.append(" */")
    lines.append("static const uint8_t k_zvp_pose_builtin_zppose[ZVP_POSE_BUILTIN_BYTES] = {")
    for i in range(0, len(blob), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in blob[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* ZVP_POSE_BUILTIN_H */")
    lines.append("")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def collect_input_images(input_dir: pathlib.Path) -> list[pathlib.Path]:
    files: list[pathlib.Path] = []
    for p in sorted(input_dir.rglob("*")):
        if p.is_file() and p.suffix.lower() in SUPPORTED_EXTS:
            files.append(p)
    return files[:ZVP_POSE_MAX_ITEMS]


def _convert_single(
    fp: pathlib.Path,
    portrait: str,
    thicken: int,
    style: str,
    from_photo: bool,
    detail: float,
    mask_path: pathlib.Path | None,
    no_rembg: bool,
) -> tuple[bytes, int, str]:
    with Image.open(fp) as im:
        if from_photo:
            return photo_to_pose_mask(
                im,
                portrait=portrait,
                detail=detail,
                mask_path=mask_path,
                use_rembg=not no_rembg,
            )
        pix, flg = image_to_pose_mask(im, portrait=portrait, thicken=thicken, style=style)
        return pix, flg, f"lineart:{style}"


def cmd_pack(args: argparse.Namespace) -> int:
    in_dir = pathlib.Path(args.input_dir)
    if not in_dir.is_dir():
        print(f"错误: 目录不存在: {in_dir}", file=sys.stderr)
        return 1
    files = collect_input_images(in_dir)
    if not files:
        print(f"错误: 目录内未找到 PNG/JPG/WebP 图片: {in_dir}", file=sys.stderr)
        return 1

    entries: list[tuple[str, int, int, bytes]] = []
    backends: list[str] = []
    for fp in files:
        rel = fp.relative_to(in_dir)
        cat = infer_category(rel)
        pix, flg, btag = _convert_single(
            fp,
            portrait=args.portrait,
            thicken=args.thicken,
            style=args.style,
            from_photo=args.from_photo,
            detail=args.detail,
            mask_path=None,
            no_rembg=args.no_rembg,
        )
        entries.append((fp.stem, cat, flg, pix))
        backends.append(btag)

    blob = build_zppose_bundle(entries)
    out_path = pathlib.Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)

    verified = verify_zppose_bundle(blob)
    raw_total = len(verified) * (ZVP_POSE_PIXELS // 4)
    ratio = (len(blob) / raw_total) * 100.0
    print(
        f"[pack] 生成 {out_path} ({len(blob)} B, 原始2-bit {raw_total} B, 体积率 {ratio:.1f}%, {len(verified)} 条目)"
    )
    for it in verified:
        cname = CAT_NAMES.get(it["category"], "自定义")
        aname = ANGLE_NAMES.get(it["angle"], "单视角")
        pflag = " [竖拍满屏]" if (it["flags"] & ZVP_POSE_FLAG_PORTRAIT_SRC) else ""
        print(
            f"  #{it['index']:02d} {it['group']:<18} [{aname}] 分类={cname}{pflag} RLE={it['data_len']}B CRC=0x{it['data_crc32']:08X}"
        )
    return 0


def cmd_export_builtin(args: argparse.Namespace) -> int:
    in_dir = pathlib.Path(args.input_dir)
    if not in_dir.is_dir():
        print(f"错误: 目录不存在: {in_dir}", file=sys.stderr)
        return 1
    files = collect_input_images(in_dir)[: args.max_items]
    if not files:
        print(f"错误: 目录内未找到 PNG/JPG/WebP 图片: {in_dir}", file=sys.stderr)
        return 1

    entries: list[tuple[str, int, int, bytes]] = []
    for fp in files:
        rel = fp.relative_to(in_dir)
        cat = infer_category(rel)
        pix, flg, _ = _convert_single(
            fp,
            portrait=args.portrait,
            thicken=args.thicken,
            style=args.style,
            from_photo=args.from_photo,
            detail=args.detail,
            mask_path=None,
            no_rembg=args.no_rembg,
        )
        entries.append((fp.stem, cat, flg, pix))

    blob = build_zppose_bundle(entries)
    verified = verify_zppose_bundle(blob)
    out_h = pathlib.Path(args.output)
    emit_builtin_c_header(blob, out_h, verified)
    raw_total = len(verified) * (ZVP_POSE_PIXELS // 4)
    print(
        f"[export-builtin] 生成 {out_h}: {len(verified)} 套, {len(blob)} B "
        f"({len(blob)/1024.0:.2f} KiB, 压缩率 {len(blob)/raw_total*100:.1f}%)"
    )
    if args.dump_dir:
        dd = pathlib.Path(args.dump_dir)
        dd.mkdir(parents=True, exist_ok=True)
        for it in verified:
            is_p = (it["flags"] & ZVP_POSE_FLAG_PORTRAIT_SRC) != 0
            render_preview_rgba(it["pixels"], rotate_upright=is_p).save(
                dd / f"{it['index']:02d}_{it['name']}.png"
            )
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    bpath = pathlib.Path(args.bundle)
    raw = bpath.read_bytes()
    items = verify_zppose_bundle(raw)
    raw_total = len(items) * (ZVP_POSE_PIXELS // 4)
    print(
        f"[verify] PASS: {bpath} ({len(raw)} B, {len(items)} 条目, 相对75KiB/张压缩率 {len(raw)/raw_total*100:.1f}%)"
    )
    dump_dir = pathlib.Path(args.dump_dir) if args.dump_dir else None
    if dump_dir:
        dump_dir.mkdir(parents=True, exist_ok=True)
    for it in items:
        cname = CAT_NAMES.get(it["category"], "自定义")
        is_p = (it["flags"] & ZVP_POSE_FLAG_PORTRAIT_SRC) != 0
        print(
            f"  #{it['index']:02d} {it['name']:<20} cat={cname} flags={it['flags']} rle={it['data_len']}B crc=0x{it['data_crc32']:08X}"
        )
        if dump_dir:
            im = render_preview_rgba(it["pixels"], rotate_upright=is_p and args.upright)
            im.save(dump_dir / f"{it['index']:02d}_{it['name']}.png")
    return 0


def cmd_preview(args: argparse.Namespace) -> int:
    fp = pathlib.Path(args.image)
    mask_path = pathlib.Path(args.mask) if args.mask else None
    pix, flg, btag = _convert_single(
        fp,
        portrait=args.portrait,
        thicken=args.thicken,
        style=args.style,
        from_photo=args.from_photo,
        detail=args.detail,
        mask_path=mask_path,
        no_rembg=args.no_rembg,
    )
    is_p = (flg & ZVP_POSE_FLAG_PORTRAIT_SRC) != 0
    out = render_preview_rgba(pix, rotate_upright=is_p and not args.raw_lcd)
    out_p = pathlib.Path(args.output)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    out.save(out_p)
    if args.compare:
        with Image.open(fp) as src_im:
            comp = render_compare_overlay(src_im, pix, flg)
            cp = pathlib.Path(args.compare)
            cp.parent.mkdir(parents=True, exist_ok=True)
            comp.save(cp, quality=92)
    print(
        f"[preview] 保存 {out_p} (backend={btag}, flags=0x{flg:02X}, RLE={len(rle_encode_2bit(pix))}B)"
    )
    return 0


def _add_common_convert_args(p: argparse.ArgumentParser) -> None:
    p.add_argument(
        "--portrait",
        nargs="?",
        const="on",
        default="auto",
        choices=("auto", "on", "off"),
        help="竖拍适配: auto(默认，高>宽自动90°满屏) / on(强制90°) / off(保持横屏)",
    )
    p.add_argument(
        "--style",
        default="dual",
        choices=("dual", "crisp", "bold"),
        help="线稿转换风格: dual(默认外粗内细双层) / crisp(极细) / bold(强光加粗)",
    )
    p.add_argument("--thicken", type=int, default=1, choices=(0, 1, 2), help="高分辨率防断线等级")
    p.add_argument(
        "--from-photo",
        action="store_true",
        help="路线 3：输入为真实人像照片（自动主体抠图 + 外轮廓与内部 3D 结构线提取）",
    )
    p.add_argument(
        "--detail",
        type=float,
        default=0.5,
        help="--from-photo 内部结构线灵敏度 (0.0=极简剪影 .. 1.0=丰富折痕，默认 0.5)",
    )
    p.add_argument(
        "--no-rembg",
        action="store_true",
        help="--from-photo 强制使用内置焦平面+色彩分割，不调用 rembg",
    )


def main(argv: Sequence[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="ZPPOS01 人像姿势引导包打包/抽线/校验工具")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_pack = sub.add_parser("pack", help="将线稿或实拍照片目录打包为 .zppose")
    p_pack.add_argument("input_dir")
    p_pack.add_argument("-o", "--output", required=True)
    _add_common_convert_args(p_pack)
    p_pack.set_defaults(func=cmd_pack)

    p_exp = sub.add_parser("export-builtin", help="从高精线稿/照片目录一键生成 include/zvp_pose_builtin.h")
    p_exp.add_argument("input_dir")
    p_exp.add_argument("-o", "--output", required=True)
    p_exp.add_argument("--max-items", type=int, default=16, help="内置包最多收录条目数（默认 16）")
    p_exp.add_argument("--dump-dir", default="", help="可选同步导出立式 PNG 预览目录")
    _add_common_convert_args(p_exp)
    p_exp.set_defaults(func=cmd_export_builtin)

    p_ver = sub.add_parser("verify", help="校验 .zppose 包完整性和 CRC32")
    p_ver.add_argument("bundle")
    p_ver.add_argument("--dump-dir", default="", help="可选导出 PNG 校验图目录")
    p_ver.add_argument("--upright", action="store_true", help="导出预览时将竖拍条目转正方便电脑查看")
    p_ver.set_defaults(func=cmd_verify)

    p_pre = sub.add_parser("preview", help="单图抠线/照片抽线并导出预览图")
    p_pre.add_argument("image")
    p_pre.add_argument("-o", "--output", required=True)
    p_pre.add_argument("--compare", default="", help="可选导出叠加回原图的对比 JPG")
    p_pre.add_argument("--mask", default="", help="--from-photo 可选自定义前景掩码 PNG")
    p_pre.add_argument("--raw-lcd", action="store_true", help="不转正，直接输出 640x480 LCD 原始方向")
    _add_common_convert_args(p_pre)
    p_pre.set_defaults(func=cmd_preview)

    ns = ap.parse_args(argv)
    return ns.func(ns)


if __name__ == "__main__":
    raise SystemExit(main())
