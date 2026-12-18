#!/usr/bin/env python3
# /// script
# dependencies = ["pyusb>=1.2.1", "libusb-package>=1.0.26.2", "pycryptodomex>=3.19.0"]
# ///
"""
ZV-E10 机内多色温 24-Coef 硬件遥测采集与离线校验工具：
1. --probe-once                    单次连机读取物理 SHM (0x04720000)，校验前置条件并打印实时快照
2. capture --out <json>            交互式 7 点手动白平衡遥测采集向导，输出 docs/zve10_wb_telemetry.json
3. verify <json>                   离线数学自检（24-Coef 公式误差 <= 2 LSB、w1*blend > 0 满秩检查与汇总表）

通道自动选择（--transport auto）：
- 优先检测 PC Remote (054C:0D97)：相机保持实时取景画面可调参数，通过 PTP 0x9F08 毫秒级直读 SHM；
- 兼容大容量存储 MSC (054C:0D95 / 0x0336)：通过 Jiritsu /dev/mem 读取（注意 MSC 连接态会暂停实时取景）。
"""
from __future__ import annotations

import argparse
import datetime
import json
import math
import os
import posixpath
import shlex
import struct
import sys
import tempfile
import time
from dataclasses import dataclass
from typing import Any, Callable

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(TOOLS_DIR, ".."))
DEFAULT_OUT_JSON = os.path.join(REPO_ROOT, "docs", "zve10_wb_telemetry.json")

if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import probe_zve10_runtime as rt  # noqa: E402

# 与 include/zvp_color_shm.h 严格一致的物理地址、魔数与字段偏移
ZVP_COLOR_SHM_PA = 0x04720000
ZVP_COLOR_SHM_SIZE = 7620
ZVP_COLOR_DD_BS = 4096
ZVP_COLOR_DD_SKIP = ZVP_COLOR_SHM_PA // ZVP_COLOR_DD_BS  # 18208
ZVP_COLOR_DD_COUNT = (ZVP_COLOR_SHM_SIZE + ZVP_COLOR_DD_BS - 1) // ZVP_COLOR_DD_BS  # 2 (8192B)

ZVP_COLOR_MAGIC = 0x5A50434C
ZVP_COLOR_PROTO_VER = 1
ZVP_COLOR_MODE_BYPASS = 0
ZVP_COLOR_MODE_ACTIVE = 1

OFF_MAGIC = 0
OFF_PROTO_VER = 4
OFF_MODE = 8
OFF_ACTIVE_BANK = 12
OFF_GENERATION = 16
OFF_CAP_HITS = 392
OFF_LIVE_HITS = 396
OFF_SAMPLED_STOCK_MAT = 436
OFF_SAMPLED_STOCK_COEF = 454
OFF_SAMPLED_STOCK_LUT_PTR = 472
OFF_SAMPLED_STOCK_LUT_EN = 476
OFF_SAMPLED_CHROMA_CORR = 7568
OFF_SAMPLED_CHROMA_WEIGHTS = 7584
OFF_DYN_CHROMA_RESERVED = 7594
OFF_SAMPLED_DYN_COEF = 7596
OFF_DYN_CHROMA_WRITES = 7612
OFF_DYN_CHROMA_FALLBACK = 7616

# 与 src/zvp_lut.c 严格一致的原厂 Standard 24-Coef 常量
K_STOCK_COEF8_6500K: tuple[int, ...] = (-30, -45, -107, 11, 95, 90, 141, 89)
K_ST_CHROMA_D1: tuple[int, ...] = (-20, 21, -33, 26, 1, -22, -5, -3)
K_ST_CHROMA_D2: tuple[int, ...] = (-34, 22, -11, -18, 20, -33, 6, -11)
K_ST_DYN_REF_6500K: tuple[int, ...] = (-59, -5, -76, 2, 129, 99, 121, 124)

DEFAULT_VERIFY_MAX_ERR_LSB = 2
DEFAULT_MAX_COND_NUMBER = 1000.0

SONY_VID = 0x054C
PID_PC_REMOTE = 0x0D97
PID_MSC = 0x0D95
PID_SENSER = 0x0336

PTP_TYPE_CMD = 1
PTP_TYPE_DATA = 2
PTP_TYPE_RESP = 3
PTP_OP_GET_DEVICE_INFO = 0x1001
PTP_RESP_OK = 0x2001
ZVP_OP_COLOR_SHM = 0x9F08

_ACTIVE_TRANSPORT = "auto"


@dataclass(frozen=True)
class WbPointSpec:
    name: str
    kelvin: int
    gm_shift: int
    instruction: str


WB_CALIBRATION_POINTS: tuple[WbPointSpec, ...] = (
    WbPointSpec("3200K", 3200, 0, "请将相机白平衡设为 [色温/滤光片] -> 3200K, 微调 A-B=0, G-M=0"),
    WbPointSpec("4300K", 4300, 0, "请将相机白平衡设为 [色温/滤光片] -> 4300K, 微调 A-B=0, G-M=0"),
    WbPointSpec("5500K", 5500, 0, "请将相机白平衡设为 [色温/滤光片] -> 5500K, 微调 A-B=0, G-M=0"),
    WbPointSpec("6500K", 6500, 0, "请将相机白平衡设为 [色温/滤光片] -> 6500K, 微调 A-B=0, G-M=0（基准锚点）"),
    WbPointSpec("8000K", 8000, 0, "请将相机白平衡设为 [色温/滤光片] -> 8000K, 微调 A-B=0, G-M=0"),
    WbPointSpec("FL_WarmWhite", 3000, 0, "请将相机白平衡设为内置预设 [荧光灯：暖白 (-1)]（激发混合 w1/blend 分量）"),
    WbPointSpec("FL_CoolWhite", 4200, 0, "请将相机白平衡设为内置预设 [荧光灯：冷白 (0)]（满格激发 w1=256, blend=256）"),
)


@dataclass(frozen=True)
class ShmSnapshot:
    magic: int
    proto_ver: int
    mode: int
    active_bank: int
    generation: int
    cap_hits: int
    live_hits: int
    sampled_stock_mat: list[int]
    sampled_stock_coef: list[int]
    sampled_stock_lut_ptr: int
    sampled_stock_lut_en: int
    sampled_chroma_corr: list[int]
    sampled_chroma_weights: list[int]
    sampled_dyn_coef: list[int]
    dyn_chroma_writes: int
    dyn_chroma_fallback: int


class PreconditionError(RuntimeError):
    """SHM 前置校验失败（如未开启非黑白滤镜或处于 BYPASS）。"""


def parse_shm_bytes(raw: bytes) -> ShmSnapshot:
    """按 include/zvp_color_shm.h ARM 32-bit ABI 偏移解析 zvp_color_shm_t 二进制镜像。"""
    if len(raw) < ZVP_COLOR_SHM_SIZE:
        raise ValueError(
            f"SHM 镜像字节不足: 期望至少 {ZVP_COLOR_SHM_SIZE} 字节，实际 {len(raw)} 字节"
        )

    magic, proto_ver, mode, active_bank, generation = struct.unpack_from("<5I", raw, OFF_MAGIC)
    cap_hits, live_hits = struct.unpack_from("<2I", raw, OFF_CAP_HITS)
    sampled_stock_mat = list(struct.unpack_from("<9h", raw, OFF_SAMPLED_STOCK_MAT))
    sampled_stock_coef = list(struct.unpack_from("<8h", raw, OFF_SAMPLED_STOCK_COEF))
    sampled_stock_lut_ptr = struct.unpack_from("<I", raw, OFF_SAMPLED_STOCK_LUT_PTR)[0]
    sampled_stock_lut_en = struct.unpack_from("<B", raw, OFF_SAMPLED_STOCK_LUT_EN)[0]
    sampled_chroma_corr = list(struct.unpack_from("<8h", raw, OFF_SAMPLED_CHROMA_CORR))
    sampled_chroma_weights = list(struct.unpack_from("<5H", raw, OFF_SAMPLED_CHROMA_WEIGHTS))
    sampled_dyn_coef = list(struct.unpack_from("<8h", raw, OFF_SAMPLED_DYN_COEF))
    dyn_chroma_writes, dyn_chroma_fallback = struct.unpack_from("<2I", raw, OFF_DYN_CHROMA_WRITES)

    return ShmSnapshot(
        magic=magic,
        proto_ver=proto_ver,
        mode=mode,
        active_bank=active_bank,
        generation=generation,
        cap_hits=cap_hits,
        live_hits=live_hits,
        sampled_stock_mat=sampled_stock_mat,
        sampled_stock_coef=sampled_stock_coef,
        sampled_stock_lut_ptr=sampled_stock_lut_ptr,
        sampled_stock_lut_en=sampled_stock_lut_en,
        sampled_chroma_corr=sampled_chroma_corr,
        sampled_chroma_weights=sampled_chroma_weights,
        sampled_dyn_coef=sampled_dyn_coef,
        dyn_chroma_writes=dyn_chroma_writes,
        dyn_chroma_fallback=dyn_chroma_fallback,
    )


def validate_shm_preconditions(snap: ShmSnapshot) -> None:
    """校验 SHM magic、ACTIVE 状态与 24-Coef 遥测写入计数。"""
    if snap.magic != ZVP_COLOR_MAGIC:
        raise PreconditionError(
            f"SHM magic 无效: 0x{snap.magic:08X} (期望 0x{ZVP_COLOR_MAGIC:08X})。\n"
            "请确认插件已注入并完成初始化，且相机已进入实时取景态。"
        )
    if snap.mode != ZVP_COLOR_MODE_ACTIVE or snap.dyn_chroma_writes == 0:
        if snap.mode == ZVP_COLOR_MODE_ACTIVE:
            mode_name = "ACTIVE"
        elif snap.mode == ZVP_COLOR_MODE_BYPASS:
            mode_name = "BYPASS"
        else:
            mode_name = f"UNKNOWN({snap.mode})"
        raise PreconditionError(
            f"前置条件不满足: mode={mode_name}, dyn_chroma_writes={snap.dyn_chroma_writes}, "
            f"live_hits={snap.live_hits}。\n"
            "请在相机上开启任意一个非黑白滤镜（例如 ST），确认相机处于实时取景画面，\n"
            "并确认原厂创意风格设为 [Creative Style = Standard]（标准）。"
        )


def _build_ptp_cmd(opcode: int, tid: int, *params: int) -> bytes:
    total_len = 12 + 4 * len(params)
    pkt = bytearray(total_len)
    struct.pack_into("<IHHI", pkt, 0, total_len, PTP_TYPE_CMD, opcode, tid)
    for i, val in enumerate(params):
        struct.pack_into("<I", pkt, 12 + i * 4, val & 0xFFFFFFFF)
    return bytes(pkt)


def _read_ptp_container(dev: Any, ep_in: int, read_block: int, timeout_ms: int) -> tuple[int, int, int, int, bytes]:
    first = bytes(dev.read(ep_in, read_block, timeout=timeout_ms))
    if len(first) < 12:
        raise RuntimeError(f"PTP 容器头过短: {len(first)} B")
    total_len, ctype, code, tid = struct.unpack_from("<IHHI", first, 0)
    if total_len < 12:
        raise RuntimeError(f"非法 PTP 容器长度: {total_len}")
    buf = bytearray(first)
    while len(buf) < total_len:
        chunk = dev.read(ep_in, read_block, timeout=timeout_ms)
        if not chunk:
            break
        buf.extend(chunk)
    if len(buf) < total_len:
        raise RuntimeError(f"PTP 容器截断: 期望 {total_len} B, 实收 {len(buf)} B")
    return total_len, ctype, code, tid, bytes(buf[:total_len])


def fetch_color_shm_over_ptp(dev: Any, ep_out: int, ep_in: int, tid: int, timeout_ms: int = 5000) -> ShmSnapshot:
    """在已打开的 PC Remote (054C:0D97) 接口上发送 0x9F08 读取 zvp_color_shm_t。"""
    dev.write(ep_out, _build_ptp_cmd(ZVP_OP_COLOR_SHM, tid), timeout=timeout_ms)
    total_len, ctype, code, _dtid, payload = _read_ptp_container(dev, ep_in, 65536, timeout_ms)
    if ctype == PTP_TYPE_RESP:
        raise RuntimeError(
            f"相机返回 PTP 响应码 0x{code:04X}（未返回 0x9F08 数据）。\n"
            "相机当前运行的插件可能尚未包含 ZVP_USB_REC_OP_COLOR_SHM (0x9F08)，\n"
            "请先将相机切到 [大容量存储] 推送新版 build-arm/libzve10plugin.so 并重启后再切回 [电脑遥控]。"
        )
    if ctype != PTP_TYPE_DATA or total_len < 12 + ZVP_COLOR_SHM_SIZE:
        raise RuntimeError(f"0x9F08 返回格式异常: type={ctype}, code=0x{code:04X}, len={total_len}")

    _rlen, rtype, rcode, _rtid, _ = _read_ptp_container(dev, ep_in, 1024, timeout_ms)
    if rtype != PTP_TYPE_RESP or rcode != PTP_RESP_OK:
        raise RuntimeError(f"0x9F08 响应异常: type={rtype}, code=0x{rcode:04X}")

    return parse_shm_bytes(payload[12 : 12 + ZVP_COLOR_SHM_SIZE])


def read_camera_shm_pair_ptp(sample_gap_sec: float = 0.06, timeout_ms: int = 5000) -> tuple[ShmSnapshot, ShmSnapshot]:
    """通过 PC Remote (054C:0D97) PTP Vendor Opcode 0x9F08 连续两次读取 SHM。"""
    import usb.core  # 延迟导入，保证离线 verify 零依赖
    import usb.util
    import libusb_package

    backend = libusb_package.get_libusb1_backend()
    dev = usb.core.find(idVendor=SONY_VID, idProduct=PID_PC_REMOTE, backend=backend)
    if dev is None:
        raise RuntimeError(
            "未检测到 PC Remote 设备 (054C:0D97)。\n"
            "请在相机菜单 [设置 -> USB连接] 选择 [电脑遥控 (PC Remote)] 并连接 USB。"
        )

    cfg = dev.get_active_configuration()
    target_intf = None
    for intf in cfg:
        if intf.bInterfaceClass == 6:
            target_intf = intf
            break
    if target_intf is None:
        target_intf = cfg[(0, 0)]

    ep_in = None
    ep_out = None
    for ep in target_intf:
        direction = usb.util.endpoint_direction(ep.bEndpointAddress)
        ep_type = usb.util.endpoint_type(ep.bmAttributes)
        if ep_type == usb.util.ENDPOINT_TYPE_BULK:
            if direction == usb.util.ENDPOINT_IN and ep_in is None:
                ep_in = ep.bEndpointAddress
            elif direction == usb.util.ENDPOINT_OUT and ep_out is None:
                ep_out = ep.bEndpointAddress
    if ep_in is None or ep_out is None:
        raise RuntimeError("未能在 054C:0D97 接口中找到 Bulk IN/OUT 端点")

    intf_num = target_intf.bInterfaceNumber
    usb.util.claim_interface(dev, intf_num)
    try:
        # 标准 GetDeviceInfo (0x1001) 确保 libptp.so 会话进入就绪状态
        dev.write(ep_out, _build_ptp_cmd(PTP_OP_GET_DEVICE_INFO, 1), timeout=timeout_ms)
        _read_ptp_container(dev, ep_in, 65536, timeout_ms)
        _read_ptp_container(dev, ep_in, 1024, timeout_ms)

        snap1 = fetch_color_shm_over_ptp(dev, ep_out, ep_in, tid=2, timeout_ms=timeout_ms)
        time.sleep(sample_gap_sec)
        snap2 = fetch_color_shm_over_ptp(dev, ep_out, ep_in, tid=3, timeout_ms=timeout_ms)
        return snap1, snap2
    except usb.core.USBTimeoutError as exc:
        raise RuntimeError(
            "0x9F08 PTP 通信超时：相机当前可能尚未加载新版 zvp_usb_rec 钩子，"
            "请先在 [大容量存储] 模式下推送新版 build-arm/libzve10plugin.so 并重启相机。"
        ) from exc
    finally:
        try:
            usb.util.release_interface(dev, intf_num)
        except Exception:
            pass
        try:
            usb.util.dispose_resources(dev)
        except Exception:
            pass


def read_camera_shm_pair_jiritsu() -> tuple[ShmSnapshot, ShmSnapshot]:
    """在单次 USB shell 往返中连续两次通过 Jiritsu 读取物理 SHM (0x04720000)。"""
    stage_remote = f"/tmp/jiritsu/_zvp_shm_pair_{os.getpid()}.bin"
    q_stage = shlex.quote(stage_remote)
    dd_cmd = (
        f"dd if=/dev/mem bs={ZVP_COLOR_DD_BS} skip={ZVP_COLOR_DD_SKIP} count={ZVP_COLOR_DD_COUNT} 2>/dev/null; "
        f"dd if=/dev/mem bs={ZVP_COLOR_DD_BS} skip={ZVP_COLOR_DD_SKIP} count={ZVP_COLOR_DD_COUNT} 2>/dev/null"
    )
    cmd = f"({dd_cmd}) > {q_stage}"
    res_sh = rt.run_cam(["sh", cmd], timeout=60.0)
    if res_sh.returncode != 0:
        rt.print_usb_diagnostics(res_sh.stdout + "\n" + res_sh.stderr)
        raise RuntimeError(f"读取机端 /dev/mem 失败:\n{res_sh.stdout}\n{res_sh.stderr}".strip())

    fd, local_tmp = tempfile.mkstemp(prefix="zvp_shm_", suffix=".bin")
    os.close(fd)
    try:
        res_get = rt.run_cam(["get", stage_remote, local_tmp], timeout=60.0)
        if res_get.returncode != 0:
            raise RuntimeError(f"拉取 {stage_remote} 失败:\n{res_get.stdout}\n{res_get.stderr}".strip())
        with open(local_tmp, "rb") as f:
            blob = f.read()
    finally:
        rt.run_cam(["sh", f"rm -f {q_stage}"], timeout=45.0)
        try:
            os.remove(local_tmp)
        except OSError:
            pass

    chunk = ZVP_COLOR_DD_BS * ZVP_COLOR_DD_COUNT
    if len(blob) < 2 * chunk:
        raise RuntimeError(f"SHM 双份采样尺寸不足: 期望 {2 * chunk}B, 实际 {len(blob)}B")

    return parse_shm_bytes(blob[:chunk]), parse_shm_bytes(blob[chunk : 2 * chunk])


def detect_preferred_transport() -> str:
    """自动检测当前 USB 通道：优先 PC Remote (0x0D97)，其次 MSC/Senser (0x0D95/0x0336)。"""
    try:
        import usb.core
        import libusb_package

        backend = libusb_package.get_libusb1_backend()
        if usb.core.find(idVendor=SONY_VID, idProduct=PID_PC_REMOTE, backend=backend) is not None:
            return "ptp"
        if (
            usb.core.find(idVendor=SONY_VID, idProduct=PID_MSC, backend=backend) is not None
            or usb.core.find(idVendor=SONY_VID, idProduct=PID_SENSER, backend=backend) is not None
        ):
            return "jiritsu"
    except Exception:
        pass
    return "jiritsu"


def read_camera_shm_pair() -> tuple[ShmSnapshot, ShmSnapshot]:
    """根据传输策略读取一对连续的 SHM 快照。"""
    mode = _ACTIVE_TRANSPORT
    if mode == "auto":
        mode = detect_preferred_transport()
    if mode == "ptp":
        return read_camera_shm_pair_ptp()
    return read_camera_shm_pair_jiritsu()


def read_camera_shm_once() -> ShmSnapshot:
    """单次读取物理 SHM。"""
    stage_remote = f"/tmp/jiritsu/_zvp_shm_once_{os.getpid()}.bin"
    q_stage = shlex.quote(stage_remote)
    cmd = (
        f"dd if=/dev/mem bs={ZVP_COLOR_DD_BS} skip={ZVP_COLOR_DD_SKIP} "
        f"count={ZVP_COLOR_DD_COUNT} of={q_stage} 2>/dev/null"
    )
    res_sh = rt.run_cam(["sh", cmd], timeout=60.0)
    if res_sh.returncode != 0:
        rt.print_usb_diagnostics(res_sh.stdout + "\n" + res_sh.stderr)
        raise RuntimeError(f"读取机端 /dev/mem 失败:\n{res_sh.stdout}\n{res_sh.stderr}".strip())

    fd, local_tmp = tempfile.mkstemp(prefix="zvp_shm_once_", suffix=".bin")
    os.close(fd)
    try:
        res_get = rt.run_cam(["get", stage_remote, local_tmp], timeout=60.0)
        if res_get.returncode != 0:
            raise RuntimeError(f"拉取 {stage_remote} 失败:\n{res_get.stdout}\n{res_get.stderr}".strip())
        with open(local_tmp, "rb") as f:
            blob = f.read()
    finally:
        rt.run_cam(["sh", f"rm -f {q_stage}"], timeout=45.0)
        try:
            os.remove(local_tmp)
        except OSError:
            pass

    return parse_shm_bytes(blob)


def is_snapshot_stable(first: ShmSnapshot, second: ShmSnapshot) -> tuple[bool, str]:
    """检查两次采样中 live_hits 递增且全部标定相关数组一致。"""
    if second.live_hits <= first.live_hits:
        return (
            False,
            f"live_hits 未递增 (first={first.live_hits}, second={second.live_hits})，"
            "相机可能未处于实时取景刷新态或采样间隔落在同一帧内",
        )
    fields = (
        ("sampled_stock_mat", first.sampled_stock_mat, second.sampled_stock_mat),
        ("sampled_stock_coef", first.sampled_stock_coef, second.sampled_stock_coef),
        ("sampled_chroma_weights", first.sampled_chroma_weights, second.sampled_chroma_weights),
        ("sampled_chroma_corr", first.sampled_chroma_corr, second.sampled_chroma_corr),
        ("sampled_dyn_coef", first.sampled_dyn_coef, second.sampled_dyn_coef),
    )
    for name, a, b in fields:
        if a != b:
            return False, f"两次采样间 {name} 发生变化: {a} -> {b}"
    return True, "ok"


def sample_stable_point(
    spec: WbPointSpec,
    reader_fn: Callable[[], tuple[ShmSnapshot, ShmSnapshot]] | None = None,
    max_attempts: int = 4,
) -> dict[str, Any]:
    """连续采样并确认前置条件、live_hits 递增及数值稳定。"""
    read_pair = reader_fn or read_camera_shm_pair
    last_reason = ""
    for attempt in range(1, max_attempts + 1):
        s1, s2 = read_pair()
        validate_shm_preconditions(s1)
        validate_shm_preconditions(s2)
        ok, reason = is_snapshot_stable(s1, s2)
        if ok:
            return {
                "name": spec.name,
                "kelvin": spec.kelvin,
                "gm_shift": spec.gm_shift,
                "live_hits_pair": [s1.live_hits, s2.live_hits],
                "generation": s2.generation,
                "active_bank": s2.active_bank,
                "dyn_chroma_writes": s2.dyn_chroma_writes,
                "sampled_stock_mat": s2.sampled_stock_mat,
                "sampled_stock_coef": s2.sampled_stock_coef,
                "sampled_chroma_weights": s2.sampled_chroma_weights,
                "sampled_chroma_corr": s2.sampled_chroma_corr,
                "sampled_dyn_coef": s2.sampled_dyn_coef,
            }
        last_reason = reason
        if attempt < max_attempts:
            print(f"  [重采 {attempt}/{max_attempts - 1}] {reason}")
    raise RuntimeError(f"标定点 {spec.name} 连续 {max_attempts} 次采样未稳定: {last_reason}")


def dyn_asr8(v: int) -> int:
    """与 src/zvp_lut.c::dyn_asr8 完全一致的向零截断算术右移 8 位。"""
    if v >= 0:
        return v >> 8
    return -(((-v) + 255) >> 8)


def predict_stock_coef8(
    weights: list[int] | tuple[int, ...],
    corr: list[int] | tuple[int, ...],
    d1: tuple[int, ...] = K_ST_CHROMA_D1,
    d2: tuple[int, ...] = K_ST_CHROMA_D2,
    dyn_ref_6500k: tuple[int, ...] = K_ST_DYN_REF_6500K,
    stock_coef_6500k: tuple[int, ...] = K_STOCK_COEF8_6500K,
) -> list[int]:
    """按 src/zvp_lut.c::zvp_lut_eval_dyn_coef8 对原厂 Standard 锚点预测 coef8(T)。"""
    if len(weights) != 5 or len(corr) != 8:
        raise ValueError("weights 必须为 5 项，corr 必须为 8 项")
    r1, _w0, w1, w2, blend = weights
    out: list[int] = []
    for i in range(8):
        a_d = dyn_asr8(d1[i] * r1)
        b_d = dyn_asr8(d1[i] * w2 + d2[i] * w1)
        interp = dyn_asr8((256 - blend) * a_d + blend * b_d)
        delta = int(corr[i]) + interp - int(dyn_ref_6500k[i])
        out.append(int(stock_coef_6500k[i]) + delta)
    return out


def compute_d1_d2_design_metrics(samples: list[dict[str, Any]]) -> dict[str, Any]:
    """分析 (d1, d2) 最小二乘设计矩阵的秩、w1*blend 激励状态与条件数。"""
    rows: list[tuple[float, float]] = []
    excited_points: list[str] = []
    for pt in samples:
        r1, _w0, w1, w2, blend = pt["sampled_chroma_weights"]
        c1 = ((256.0 - blend) * r1 + blend * w2) / 65536.0
        c2 = (blend * w1) / 65536.0
        rows.append((c1, c2))
        if int(w1) * int(blend) > 0:
            excited_points.append(str(pt.get("name", "?")))

    g11 = sum(r[0] * r[0] for r in rows)
    g12 = sum(r[0] * r[1] for r in rows)
    g22 = sum(r[1] * r[1] for r in rows)

    trace = g11 + g22
    det = g11 * g22 - g12 * g12
    disc = max(0.0, (g11 - g22) * (g11 - g22) + 4.0 * g12 * g12)
    root = math.sqrt(disc)
    lam_max = 0.5 * (trace + root)
    lam_min = 0.5 * (trace - root)

    full_rank = len(excited_points) > 0 and lam_min > 1e-12 and det > 1e-24
    if full_rank:
        cond_number = math.sqrt(lam_max / lam_min)
    else:
        cond_number = math.inf

    return {
        "rows": rows,
        "excited_points": excited_points,
        "gram": [[g11, g12], [g12, g22]],
        "lambda_max": lam_max,
        "lambda_min": lam_min,
        "full_rank": full_rank,
        "condition_number": cond_number,
    }


def evaluate_telemetry_dataset(
    payload: dict[str, Any],
    max_err_threshold: int = DEFAULT_VERIFY_MAX_ERR_LSB,
    max_cond_threshold: float = DEFAULT_MAX_COND_NUMBER,
) -> dict[str, Any]:
    """执行离线数学自检并返回详细验证报告。"""
    samples = payload.get("samples")
    if not isinstance(samples, list) or len(samples) == 0:
        raise ValueError("遥测 JSON 缺少非空 samples 数组")

    # 定位 6500K 基准（缺失时回退到源码静态基准）
    baseline_pt = next((p for p in samples if p.get("name") == "6500K"), None)
    if baseline_pt is None:
        baseline_pt = next(
            (p for p in samples if p.get("kelvin") == 6500 and int(p.get("gm_shift", 0)) == 0),
            None,
        )
    base_coef8 = list(baseline_pt["sampled_stock_coef"]) if baseline_pt else list(K_STOCK_COEF8_6500K)
    base_mat = list(baseline_pt["sampled_stock_mat"]) if baseline_pt else None

    per_point: list[dict[str, Any]] = []
    global_max_err = 0
    for pt in samples:
        weights = [int(x) for x in pt["sampled_chroma_weights"]]
        corr = [int(x) for x in pt["sampled_chroma_corr"]]
        actual_coef = [int(x) for x in pt["sampled_stock_coef"]]
        actual_mat = [int(x) for x in pt["sampled_stock_mat"]]

        pred_coef = predict_stock_coef8(weights, corr)
        abs_errs = [abs(p - a) for p, a in zip(pred_coef, actual_coef)]
        pt_max_err = max(abs_errs)
        global_max_err = max(global_max_err, pt_max_err)

        coef_delta_vs_6500k = [a - b for a, b in zip(actual_coef, base_coef8)]
        if base_mat is not None:
            mat_diffs = [abs(a - b) for a, b in zip(actual_mat, base_mat)]
            mat_max_dev = max(mat_diffs)
            mat_l2_dev = math.sqrt(sum(d * d for d in mat_diffs))
        else:
            mat_max_dev = 0
            mat_l2_dev = 0.0

        per_point.append(
            {
                "name": str(pt.get("name", f"{pt.get('kelvin')}K")),
                "kelvin": int(pt["kelvin"]),
                "gm_shift": int(pt.get("gm_shift", 0)),
                "weights": weights,
                "w1_x_blend": weights[2] * weights[4],
                "corr": corr,
                "actual_coef": actual_coef,
                "pred_coef": pred_coef,
                "abs_errs": abs_errs,
                "max_err": pt_max_err,
                "coef_delta_vs_6500k": coef_delta_vs_6500k,
                "mat_max_dev": mat_max_dev,
                "mat_l2_dev": mat_l2_dev,
            }
        )

    design = compute_d1_d2_design_metrics(samples)
    err_ok = global_max_err <= max_err_threshold
    rank_ok = bool(design["full_rank"]) and float(design["condition_number"]) <= max_cond_threshold
    passed = err_ok and rank_ok

    return {
        "passed": passed,
        "err_ok": err_ok,
        "rank_ok": rank_ok,
        "global_max_err": global_max_err,
        "max_err_threshold": max_err_threshold,
        "max_cond_threshold": max_cond_threshold,
        "baseline_source": baseline_pt.get("name", "static") if baseline_pt else "static_k_stock_6500k",
        "design": design,
        "per_point": per_point,
    }


def format_verify_report(report: dict[str, Any]) -> str:
    """格式化 7 点遥测汇总表与诊断结果。"""
    lines: list[str] = []
    design = report["design"]
    cond = design["condition_number"]
    cond_str = f"{cond:.2f}" if math.isfinite(cond) else "INF"

    lines.append("=== ZV-E10 多色温 24-Coef 遥测自检报告 ===")
    lines.append(
        f"基准对比锚点: {report['baseline_source']} | "
        f"全局最大预测误差: {report['global_max_err']} LSB (阈值 <= {report['max_err_threshold']} LSB) -> "
        f"{'PASS' if report['err_ok'] else 'FAIL'}"
    )
    lines.append(
        f"(d1, d2) 设计矩阵: full_rank={design['full_rank']} | "
        f"w1*blend>0 样本={design['excited_points'] or '无'} | "
        f"条件数={cond_str} (阈值 <= {report['max_cond_threshold']:.0f}) -> "
        f"{'PASS' if report['rank_ok'] else 'FAIL'}"
    )
    lines.append("")
    header = (
        f"{'标定点':<10} {'K':>5} {'G-M':>4} "
        f"{'weights(r1,w0,w1,w2,b)':<26} {'w1*b':>6} {'Err':>4} {'MatDev':>7} "
        f"{'Δcoef8 vs 6500K'}"
    )
    lines.append(header)
    lines.append("-" * max(len(header) + 28, 108))
    for row in report["per_point"]:
        w_str = ",".join(str(x) for x in row["weights"])
        d_str = ",".join(f"{x:+d}" for x in row["coef_delta_vs_6500k"])
        mat_str = f"{row['mat_max_dev']}/{row['mat_l2_dev']:.1f}"
        lines.append(
            f"{row['name']:<10} {row['kelvin']:>5d} {row['gm_shift']:>+4d} "
            f"{w_str:<26} {row['w1_x_blend']:>6d} {row['max_err']:>3d}  {mat_str:>7} "
            f"[{d_str}]"
        )
    lines.append("")
    lines.append(f"总结论: {'PASS（全部自检通过）' if report['passed'] else 'FAIL（存在超标误差或秩缺失）'}")
    return "\n".join(lines)


def print_probe_snapshot(snap: ShmSnapshot, snap2: ShmSnapshot | None = None) -> None:
    print("=== SHM 0x04720000 实时快照 ===")
    print(
        f"magic=0x{snap.magic:08X} ver={snap.proto_ver} "
        f"mode={'ACTIVE' if snap.mode == ZVP_COLOR_MODE_ACTIVE else 'BYPASS'} "
        f"active_bank={snap.active_bank} gen={snap.generation}"
    )
    if snap2 is not None:
        print(
            f"hits: cap={snap.cap_hits}->{snap2.cap_hits}, "
            f"live={snap.live_hits}->{snap2.live_hits}, "
            f"dyn_writes={snap.dyn_chroma_writes}->{snap2.dyn_chroma_writes}, "
            f"dyn_fallback={snap2.dyn_chroma_fallback}"
        )
        target = snap2
    else:
        print(
            f"hits: cap={snap.cap_hits}, live={snap.live_hits}, "
            f"dyn_writes={snap.dyn_chroma_writes}, dyn_fallback={snap.dyn_chroma_fallback}"
        )
        target = snap
    print(f"stock_mat[9]       : {target.sampled_stock_mat}")
    print(f"stock_coef[8]      : {target.sampled_stock_coef}")
    print(f"stock_lut          : en={target.sampled_stock_lut_en} ptr=0x{target.sampled_stock_lut_ptr:08X}")
    print(f"chroma_weights[5]  : r1={target.sampled_chroma_weights[0]} w0={target.sampled_chroma_weights[1]} "
          f"w1={target.sampled_chroma_weights[2]} w2={target.sampled_chroma_weights[3]} "
          f"blend={target.sampled_chroma_weights[4]}")
    print(f"chroma_corr[8]     : {target.sampled_chroma_corr}")
    print(f"dyn_coef[8]        : {target.sampled_dyn_coef}")
    if target.dyn_chroma_writes > 0:
        pred = predict_stock_coef8(target.sampled_chroma_weights, target.sampled_chroma_corr)
        errs = [abs(p - a) for p, a in zip(pred, target.sampled_stock_coef)]
        print(f"pred_stock_coef[8] : {pred} (max_err={max(errs)} LSB)")
    else:
        print("pred_stock_coef[8] : (待开启非黑白滤镜并进入实时取景刷新后计算)")
    sys.stdout.flush()


def cmd_probe_once() -> int:
    s1, s2 = read_camera_shm_pair()
    print_probe_snapshot(s1, s2)
    validate_shm_preconditions(s2)
    ok, reason = is_snapshot_stable(s1, s2)
    if not ok:
        print(f"[警告] 稳定性检查: {reason}")
    else:
        print("[OK] 连机读取与前置条件校验通过，可开始交互式 7 点采集。")
    return 0


def cmd_capture(out_path: str) -> int:
    print("=== ZV-E10 多色温 24-Coef 7 点交互采集向导 ===")
    print("采集前请确认：")
    print("  1) 相机处于实时取景态且屏幕常亮；")
    print("  2) 创意风格 (Creative Style) 为 [Standard / 标准]；")
    print("  3) 已启用任意非黑白滤镜（例如 ST），确保插件色彩 Hook 处于 ACTIVE。")
    print("")

    # 进入向导前先做一次连机和前置条件预检
    s1, s2 = read_camera_shm_pair()
    validate_shm_preconditions(s2)
    print(
        f"[预检通过] mode=ACTIVE, live_hits={s1.live_hits}->{s2.live_hits}, "
        f"dyn_chroma_writes={s2.dyn_chroma_writes}"
    )

    samples: list[dict[str, Any]] = []
    total = len(WB_CALIBRATION_POINTS)
    for idx, spec in enumerate(WB_CALIBRATION_POINTS, start=1):
        print(f"\n[{idx}/{total}] 标定点 {spec.name} (kelvin={spec.kelvin}, gm_shift={spec.gm_shift:+d})")
        print(f"  操作提示: {spec.instruction}")
        while True:
            ans = input("  设定完成后按 [Enter] 抓取（输入 q 退出）: ").strip().lower()
            if ans == "q":
                print("已中止采集，未覆盖输出文件。")
                return 1
            try:
                pt = sample_stable_point(spec)
                samples.append(pt)
                w = pt["sampled_chroma_weights"]
                print(
                    f"  [完成] live_hits={pt['live_hits_pair'][0]}->{pt['live_hits_pair'][1]} | "
                    f"weights=(r1={w[0]}, w0={w[1]}, w1={w[2]}, w2={w[3]}, b={w[4]}) | "
                    f"stock_coef={pt['sampled_stock_coef']}"
                )
                break
            except (PreconditionError, RuntimeError) as exc:
                print(f"  [抓取失败] {exc}")
                print("  请调整确认后按 [Enter] 重试当前点。")

    payload = {
        "schema_version": 1,
        "camera_model": "ILCE-ZV-E10",
        "shm_phys_addr": f"0x{ZVP_COLOR_SHM_PA:08X}",
        "captured_at": datetime.datetime.now(datetime.timezone.utc).astimezone().isoformat(timespec="seconds"),
        "samples": samples,
    }

    out_abs = os.path.abspath(out_path)
    out_dir = os.path.dirname(out_abs)
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    tmp_path = out_abs + ".tmp"
    with open(tmp_path, "w", encoding="utf-8") as f:
        json.dump(payload, f, ensure_ascii=False, indent=2)
        f.write("\n")
    os.replace(tmp_path, out_abs)
    print(f"\n已保存 7 点遥测数据至: {out_abs}")

    report = evaluate_telemetry_dataset(payload)
    print("")
    print(format_verify_report(report))
    return 0 if report["passed"] else 1


def cmd_verify(json_path: str) -> int:
    with open(json_path, "r", encoding="utf-8") as f:
        payload = json.load(f)
    report = evaluate_telemetry_dataset(payload)
    print(format_verify_report(report))
    return 0 if report["passed"] else 1


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="ZV-E10 机内多色温 24-Coef 硬件遥测采集与离线校验工具",
    )
    parser.add_argument(
        "--cam-py",
        default=None,
        help="可选：显式指定 camtool cam.py 路径",
    )
    parser.add_argument(
        "--transport",
        choices=("auto", "ptp", "jiritsu"),
        default="auto",
        help="可选：SHM 读取通道（auto=优先 PC Remote 0x0D97, 回退 Jiritsu 0x0D95）",
    )
    parser.add_argument(
        "--probe-once",
        action="store_true",
        help="单次连机读取 SHM (0x04720000)，校验前置条件并打印实时快照",
    )
    sub = parser.add_subparsers(dest="subcmd")

    p_cap = sub.add_parser("capture", help="交互式采集 7 点手动白平衡硬件遥测")
    p_cap.add_argument(
        "--out",
        default=DEFAULT_OUT_JSON,
        help=f"输出 JSON 文件路径（默认 {DEFAULT_OUT_JSON}）",
    )

    p_ver = sub.add_parser("verify", help="离线数学自检与 7 点汇总表输出")
    p_ver.add_argument(
        "json_path",
        nargs="?",
        default=DEFAULT_OUT_JSON,
        help=f"待校验遥测 JSON 路径（默认 {DEFAULT_OUT_JSON}）",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    global _ACTIVE_TRANSPORT
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.cam_py:
        rt._ACTIVE_CAM_PY = args.cam_py
    _ACTIVE_TRANSPORT = args.transport

    try:
        if args.probe_once:
            return cmd_probe_once()
        if args.subcmd == "capture":
            return cmd_capture(args.out)
        if args.subcmd == "verify":
            return cmd_verify(args.json_path)
        parser.print_help()
        return 2
    except PreconditionError as exc:
        print(f"[前置条件未满足]\n{exc}", file=sys.stderr)
        return 2
    except Exception as exc:
        print(f"[错误] {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
