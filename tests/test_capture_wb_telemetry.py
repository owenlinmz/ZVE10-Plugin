from __future__ import annotations

import json
import math
import os
import struct
import sys

import pytest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
TOOLS_DIR = os.path.join(REPO_ROOT, "tools")
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import capture_wb_telemetry as cwt  # noqa: E402


def build_synthetic_shm(
    *,
    magic: int = cwt.ZVP_COLOR_MAGIC,
    proto_ver: int = cwt.ZVP_COLOR_PROTO_VER,
    mode: int = cwt.ZVP_COLOR_MODE_ACTIVE,
    active_bank: int = 1,
    generation: int = 7,
    cap_hits: int = 3,
    live_hits: int = 120,
    stock_mat: list[int] | None = None,
    stock_coef: list[int] | None = None,
    stock_lut_ptr: int = 0x62801234,
    stock_lut_en: int = 1,
    chroma_corr: list[int] | None = None,
    chroma_weights: list[int] | None = None,
    dyn_coef: list[int] | None = None,
    dyn_chroma_writes: int = 42,
    dyn_chroma_fallback: int = 1,
) -> bytes:
    buf = bytearray(cwt.ZVP_COLOR_SHM_SIZE)
    mat = stock_mat or [1024, -15, 22, -8, 1018, -11, 31, -44, 1030]
    coef = stock_coef or list(cwt.K_STOCK_COEF8_6500K)
    corr = chroma_corr or [0, 0, 0, 0, 0, 0, 0, 0]
    weights = chroma_weights or [256, 128, 0, 128, 0]
    dcoef = dyn_coef or [-35, -40, -99, 15, 88, 92, 137, 81]

    struct.pack_into("<5I", buf, 0, magic, proto_ver, mode, active_bank, generation)
    struct.pack_into("<2I", buf, 392, cap_hits, live_hits)
    struct.pack_into("<9h", buf, 436, *mat)
    struct.pack_into("<8h", buf, 454, *coef)
    struct.pack_into("<I", buf, 472, stock_lut_ptr)
    struct.pack_into("<B", buf, 476, stock_lut_en)
    struct.pack_into("<8h", buf, 7568, *corr)
    struct.pack_into("<5H", buf, 7584, *weights)
    struct.pack_into("<H", buf, 7594, 0)
    struct.pack_into("<8h", buf, 7596, *dcoef)
    struct.pack_into("<2I", buf, 7612, dyn_chroma_writes, dyn_chroma_fallback)
    return bytes(buf)


def make_synthetic_7pt_payload(*, excite_g5: bool = True, inject_bad_err: int = 0) -> dict[str, object]:
    """根据 src/zvp_lut.c 真实插值模型构造 7 点标定数据集，并可注入边界异常。"""
    specs = [
        ("3200K", 3200, 0, [512, 0, 0, 256, 0], [-40, 12, -62, -14, 120, 96, 108, 130]),
        ("4300K", 4300, 0, [384, 64, 0, 192, 0], [-51, 3, -70, -6, 125, 98, 115, 126]),
        ("5500K", 5500, 0, [300, 100, 0, 156, 0], [-56, -2, -74, 0, 128, 99, 119, 125]),
        ("6500K", 6500, 0, [256, 128, 0, 128, 0], [-39, -26, -43, -24, 128, 121, 126, 127]),
        ("8000K", 8000, 0, [192, 160, 0, 96, 0], [-61, -9, -78, 5, 131, 101, 123, 122]),
        (
            "5500K_G5",
            5500,
            5,
            [300, 60, 160, 96, 192] if excite_g5 else [300, 100, 0, 156, 0],
            [-48, -1, -69, 3, 132, 95, 118, 121],
        ),
        (
            "5500K_M5",
            5500,
            -5,
            [300, 140, 64, 156, 64] if excite_g5 else [300, 100, 0, 156, 0],
            [-63, -4, -79, -2, 124, 103, 122, 128],
        ),
    ]
    samples = []
    for idx, (name, kelvin, gm, w, corr) in enumerate(specs):
        pred = cwt.predict_stock_coef8(w, corr)
        if idx == 0:
            pred = [x + (1 if i % 2 == 0 else 0) for i, x in enumerate(pred)]
        if idx == 1 and inject_bad_err != 0:
            pred[2] += inject_bad_err
        mat_shift = (kelvin - 6500) // 100
        samples.append(
            {
                "name": name,
                "kelvin": kelvin,
                "gm_shift": gm,
                "sampled_stock_mat": [1024 + mat_shift, -10, 12, -5, 1020, -8, 18, -32, 1028 - mat_shift],
                "sampled_stock_coef": pred,
                "sampled_chroma_weights": w,
                "sampled_chroma_corr": corr,
                "sampled_dyn_coef": [p - 3 for p in pred],
            }
        )
    return {"schema_version": 1, "samples": samples}


def test_parse_shm_bytes_exact_offsets_and_signs() -> None:
    raw = build_synthetic_shm(
        stock_mat=[-1024, 0, 512, -32768, 32767, 1, -2, 3, -4],
        stock_coef=[-256, -45, -107, 11, 95, 90, 255, 89],
        chroma_corr=[-120, -1, 0, 45, 255, -200, 17, 64],
        chroma_weights=[310, 80, 140, 116, 200],
        dyn_coef=[-180, -30, -90, 20, 110, 105, 150, 95],
        dyn_chroma_writes=99,
        dyn_chroma_fallback=2,
    )
    snap = cwt.parse_shm_bytes(raw + b"\xaa" * 572)  # 8192B dd 缓冲同样兼容
    assert snap.magic == cwt.ZVP_COLOR_MAGIC
    assert snap.proto_ver == 1
    assert snap.mode == cwt.ZVP_COLOR_MODE_ACTIVE
    assert snap.active_bank == 1
    assert snap.generation == 7
    assert snap.cap_hits == 3
    assert snap.live_hits == 120
    assert snap.sampled_stock_mat == [-1024, 0, 512, -32768, 32767, 1, -2, 3, -4]
    assert snap.sampled_stock_coef == [-256, -45, -107, 11, 95, 90, 255, 89]
    assert snap.sampled_stock_lut_ptr == 0x62801234
    assert snap.sampled_stock_lut_en == 1
    assert snap.sampled_chroma_corr == [-120, -1, 0, 45, 255, -200, 17, 64]
    assert snap.sampled_chroma_weights == [310, 80, 140, 116, 200]
    assert snap.sampled_dyn_coef == [-180, -30, -90, 20, 110, 105, 150, 95]
    assert snap.dyn_chroma_writes == 99
    assert snap.dyn_chroma_fallback == 2


def test_parse_shm_bytes_rejects_short_buffer() -> None:
    with pytest.raises(ValueError, match="不足"):
        cwt.parse_shm_bytes(b"\x00" * (cwt.ZVP_COLOR_SHM_SIZE - 1))


@pytest.mark.parametrize(
    "kwargs,expect_text",
    [
        ({"magic": 0xDEADBEEF}, "magic"),
        ({"mode": cwt.ZVP_COLOR_MODE_BYPASS}, "mode=BYPASS"),
        ({"dyn_chroma_writes": 0}, r"(?s)mode=ACTIVE.*Creative Style = Standard"),
    ],
)
def test_validate_preconditions_diagnostics(kwargs: dict[str, int], expect_text: str) -> None:
    snap = cwt.parse_shm_bytes(build_synthetic_shm(**kwargs))
    with pytest.raises(cwt.PreconditionError, match=expect_text):
        cwt.validate_shm_preconditions(snap)


def test_sample_stable_point_retries_until_live_hits_advance_and_stable() -> None:
    spec = cwt.WB_CALIBRATION_POINTS[3]
    seq = iter(
        [
            # 第1次：live_hits 未递增
            (
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=10)),
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=10)),
            ),
            # 第2次：数组切换瞬间发生变动
            (
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=11, stock_coef=[1] * 8)),
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=12, stock_coef=[2] * 8)),
            ),
            # 第3次：递增且稳定
            (
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=15)),
                cwt.parse_shm_bytes(build_synthetic_shm(live_hits=17)),
            ),
        ]
    )
    pt = cwt.sample_stable_point(spec, reader_fn=lambda: next(seq), max_attempts=3)
    assert pt["name"] == "6500K"
    assert pt["live_hits_pair"] == [15, 17]
    assert pt["sampled_stock_coef"] == list(cwt.K_STOCK_COEF8_6500K)


def test_verify_passes_full_rank_and_2lsb_threshold() -> None:
    payload = make_synthetic_7pt_payload(excite_g5=True, inject_bad_err=0)
    report = cwt.evaluate_telemetry_dataset(payload)
    assert report["passed"] is True
    assert report["err_ok"] is True
    assert report["rank_ok"] is True
    assert report["global_max_err"] <= 1
    assert report["design"]["excited_points"] == ["5500K_G5", "5500K_M5"]
    assert math.isfinite(report["design"]["condition_number"])
    text = cwt.format_verify_report(report)
    assert "PASS" in text
    assert "5500K_G5" in text


def test_verify_fails_when_w1_blend_never_excited() -> None:
    payload = make_synthetic_7pt_payload(excite_g5=False, inject_bad_err=0)
    report = cwt.evaluate_telemetry_dataset(payload)
    assert report["err_ok"] is True
    assert report["rank_ok"] is False
    assert report["passed"] is False
    assert report["design"]["full_rank"] is False


def test_verify_fails_when_prediction_error_exceeds_2lsb() -> None:
    payload = make_synthetic_7pt_payload(excite_g5=True, inject_bad_err=4)
    report = cwt.evaluate_telemetry_dataset(payload)
    assert report["rank_ok"] is True
    assert report["err_ok"] is False
    assert report["global_max_err"] == 4
    assert report["passed"] is False


def test_cli_verify_exit_codes(tmp_path) -> None:
    good_path = tmp_path / "good.json"
    bad_path = tmp_path / "bad.json"
    good_path.write_text(json.dumps(make_synthetic_7pt_payload(excite_g5=True)), encoding="utf-8")
    bad_path.write_text(json.dumps(make_synthetic_7pt_payload(excite_g5=False)), encoding="utf-8")

    assert cwt.main(["verify", str(good_path)]) == 0
    assert cwt.main(["verify", str(bad_path)]) == 1


class _FakeUsbDev:
    def __init__(self, rx_chunks: list[bytes]) -> None:
        self.tx_packets: list[bytes] = []
        self._rx = list(rx_chunks)

    def write(self, _ep: int, data: bytes, timeout: int = 0) -> int:
        self.tx_packets.append(bytes(data))
        return len(data)

    def read(self, _ep: int, _size: int, timeout: int = 0) -> bytes:
        assert self._rx, "unexpected usb read"
        return self._rx.pop(0)


def test_fetch_color_shm_over_ptp_reassembly() -> None:
    shm_raw = build_synthetic_shm(live_hits=333, dyn_chroma_writes=88, chroma_weights=[300, 60, 160, 96, 192])
    total_len = 12 + len(shm_raw)
    data_hdr = struct.pack("<IHHI", total_len, cwt.PTP_TYPE_DATA, cwt.ZVP_OP_COLOR_SHM, 2)
    full_data = data_hdr + shm_raw
    resp_pkt = struct.pack("<IHHI", 12, cwt.PTP_TYPE_RESP, cwt.PTP_RESP_OK, 2)
    dev = _FakeUsbDev([full_data[:2048], full_data[2048:], resp_pkt])

    snap = cwt.fetch_color_shm_over_ptp(dev, ep_out=0x02, ep_in=0x81, tid=2)
    assert len(dev.tx_packets) == 1
    assert struct.unpack("<IHHI", dev.tx_packets[0]) == (12, cwt.PTP_TYPE_CMD, cwt.ZVP_OP_COLOR_SHM, 2)
    assert snap.live_hits == 333
    assert snap.dyn_chroma_writes == 88
    assert snap.sampled_chroma_weights == [300, 60, 160, 96, 192]


def test_fetch_color_shm_over_ptp_old_firmware_error() -> None:
    resp_pkt = struct.pack("<IHHI", 12, cwt.PTP_TYPE_RESP, 0x2005, 2)
    dev = _FakeUsbDev([resp_pkt])
    with pytest.raises(RuntimeError, match="0x9F08"):
        cwt.fetch_color_shm_over_ptp(dev, ep_out=0x02, ep_in=0x81, tid=2)
