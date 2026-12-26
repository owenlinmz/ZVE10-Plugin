from __future__ import annotations

from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import export_zcr1_media as exp
import decode_zcr1_raw as dec
import usb_rec_capture as cap
import zvp_usb_rec_app as app


def _build_zvuf(
    frame_seq: int,
    frame_payload: bytes,
    audio_payload: bytes,
    *,
    width: int = 2008,
    height: int = 1134,
    enc_type: int = 1,
    layout_flags: int = 1,
) -> bytes:
    hdr = struct.pack(
        "<13I",
        cap.ZVP_FRAME_MAGIC,
        1,
        3,
        width,
        height,
        enc_type,
        frame_seq,
        0,
        frame_seq + 1,
        6,
        len(frame_payload),
        len(audio_payload),
        layout_flags,
    )
    if (layout_flags & 1) != 0:
        return hdr + frame_payload + audio_payload
    return hdr + audio_payload + frame_payload


def test_parse_zvuf_batch_payload_single_and_multi() -> None:
    ptp_hdr = struct.pack("<IHHI", 12 + 52 + 16 + 8, cap.PTP_TYPE_DATA, cap.ZVP_OP_PULL, 42)
    single_pkt = ptp_hdr + _build_zvuf(7, b"\x11\x22" * 8, b"\xAA\xBB\xCC\xDD" * 2, layout_flags=1)
    items = cap.parse_zvuf_batch_payload(single_pkt, 12)
    assert len(items) == 1
    hdr, f_slice, a_slice = items[0]
    assert hdr[6] == 7
    assert bytes(f_slice) == b"\x11\x22" * 8
    assert bytes(a_slice) == b"\xAA\xBB\xCC\xDD" * 2

    # 多帧批量：第 0 帧 audio 在前 (layout_flags=0) 且含增量音频，第 1 帧无音频
    f0 = _build_zvuf(10, b"F0" * 10, b"AUD0" * 3, layout_flags=0)
    f1 = _build_zvuf(11, b"F1" * 10, b"", layout_flags=1)
    batch_pkt = struct.pack("<IHHI", 12 + len(f0) + len(f1), cap.PTP_TYPE_DATA, cap.ZVP_OP_PULL_BATCH, 99) + f0 + f1
    items2 = cap.parse_zvuf_batch_payload(batch_pkt, 12)
    assert len(items2) == 2
    assert items2[0][0][6] == 10 and bytes(items2[0][1]) == b"F0" * 10 and bytes(items2[0][2]) == b"AUD0" * 3
    assert items2[1][0][6] == 11 and bytes(items2[1][1]) == b"F1" * 10 and bytes(items2[1][2]) == b""


def test_export_cinemadng_sequence_from_zcr1(tmp_path: Path) -> None:
    w, h = 16, 8
    stride = w * h * 2 + 64  # 带末尾行/槽对齐填充
    zcr1_hdr = cap.build_zcr1_header(w, h, 1, stride, 2, 0)
    raw_path = tmp_path / "ZVP_USB_TEST.RAW"
    wav_path = tmp_path / "ZVP_USB_TEST.WAV"

    pix0 = struct.pack(f"<{w * h}H", *[(i * 19) & 0xFFFF for i in range(w * h)])
    pix1 = struct.pack(f"<{w * h}H", *[(i * 37 + 5) & 0xFFFF for i in range(w * h)])
    pad = b"\x00" * 64
    raw_path.write_bytes(zcr1_hdr + pix0 + pad + pix1 + pad)
    wav_path.write_bytes(cap.build_wav_header(8) + b"\x01\x00" * 4)

    hdr = exp.parse_zcr1_header_bytes(raw_path.read_bytes()[: exp.ZCR1_HDR_BYTES])
    out_dir = tmp_path / "out_dng"
    seq_dir, cnt = exp.export_cinemadng_sequence(raw_path, hdr, out_dir, cfa="RGGB", white_level=16383)
    assert cnt == 2

    dng0 = (seq_dir / "ZVP_USB_TEST_000000.dng").read_bytes()
    dng1 = (seq_dir / "ZVP_USB_TEST_000001.dng").read_bytes()
    assert (seq_dir / "ZVP_USB_TEST.WAV").exists()

    # 验证 TIFF/DNG 头魔数、Tag 严密升序、像素偏移与精确载荷一致
    magic, tiff_id, ifd_off = struct.unpack_from("<2sHI", dng0, 0)
    assert magic == b"II" and tiff_id == 42 and ifd_off == 8
    num_entries = struct.unpack_from("<H", dng0, ifd_off)[0]
    tags = []
    strip_offset = None
    strip_bytes = None
    for idx in range(num_entries):
        tag, ftype, count, val_raw = struct.unpack_from("<HHI4s", dng0, ifd_off + 2 + idx * 12)
        tags.append(tag)
        if tag == 273:
            strip_offset = struct.unpack("<I", val_raw)[0]
        elif tag == 279:
            strip_bytes = struct.unpack("<I", val_raw)[0]
    assert tags == sorted(tags) and len(tags) == len(set(tags))
    assert strip_offset is not None and strip_bytes == w * h * 2
    assert dng0[strip_offset:] == pix0
    assert dng1[strip_offset:] == pix1


def test_export_uyvy_avi_container(tmp_path: Path) -> None:
    w, h = 16, 4
    frame_payload = w * h * 2
    stride = frame_payload + 32
    raw_path = tmp_path / "ZVP_USB_UYVY.RAW"
    f0 = bytes((i & 0xFF for i in range(frame_payload)))
    f1 = bytes(((i * 3 + 7) & 0xFF for i in range(frame_payload)))
    raw_path.write_bytes(cap.build_zcr1_header(w, h, exp.ZCR1_ENC_UYVY, stride, 2, 0) + f0 + b"\x00" * 32 + f1 + b"\x00" * 32)

    hdr = exp.parse_zcr1_header_bytes(raw_path.read_bytes()[: exp.ZCR1_HDR_BYTES])
    avis = exp.export_uyvy_avi(raw_path, hdr, tmp_path / "out_avi")
    assert len(avis) == 1
    avi_bytes = avis[0].read_bytes()
    riff_magic, riff_size, avi_tag = struct.unpack_from("<4sI4s", avi_bytes, 0)
    assert riff_magic == b"RIFF" and avi_tag == b"AVI "
    assert riff_size == len(avi_bytes) - 8
    assert b"UYVY" in avi_bytes[:512]
    assert b"00dc" in avi_bytes and b"idx1" in avi_bytes


def _pack_12bit_ref(vals: list[int]) -> bytes:
    out = bytearray()
    for i in range(0, len(vals) - 1, 2):
        p0 = vals[i] & 0xFFF
        p1 = vals[i + 1] & 0xFFF
        out.append(p0 & 0xFF)
        out.append(((p0 >> 8) & 0x0F) | ((p1 & 0x0F) << 4))
        out.append((p1 >> 4) & 0xFF)
    if len(vals) & 1:
        p0 = vals[-1] & 0xFFF
        out.append(p0 & 0xFF)
        out.append((p0 >> 8) & 0x0F)
    return bytes(out)


def test_pack12_zcr1_decode_and_dng_export(tmp_path: Path) -> None:
    w, h = 18, 6  # 非 8 倍数宽度 (108 px -> 162 B -> 对齐 192 B)
    vals0 = [(i * 73 + 11) & 0xFFF for i in range(w * h)]
    vals1 = [(4095 - ((i * 41) & 0xFFF)) for i in range(w * h)]
    p0 = _pack_12bit_ref(vals0)
    p1 = _pack_12bit_ref(vals1)
    pad = b"\x00" * (192 - len(p0))
    stride = 192

    zcr1_hdr = cap.build_zcr1_header(w, h, cap.ZVP_ENC_BAYER12_PACKED, stride, 2, 0)
    bpp_field = struct.unpack_from("<I", zcr1_hdr, 16)[0]
    enc_field = struct.unpack_from("<I", zcr1_hdr, 20)[0]
    assert bpp_field == 12 and enc_field == 12

    raw_path = tmp_path / "ZVP_USB_12BIT.RAW"
    raw_path.write_bytes(zcr1_hdr + p0 + pad + p1 + pad)
    raw_bytes = raw_path.read_bytes()

    u0 = dec.unpack_bayer12_to_u16(raw_bytes, dec.ZCR1_HDR_BYTES, w, h)
    u1 = dec.unpack_bayer12_to_u16(raw_bytes, dec.ZCR1_HDR_BYTES + stride, w, h)
    assert u0.ravel().tolist() == vals0
    assert u1.ravel().tolist() == vals1

    hdr = exp.parse_zcr1_header_bytes(raw_bytes[: exp.ZCR1_HDR_BYTES])
    seq_dir, cnt = exp.export_cinemadng_sequence(raw_path, hdr, tmp_path / "out_dng12")
    assert cnt == 2

    dng0 = (seq_dir / "ZVP_USB_12BIT_000000.dng").read_bytes()
    ifd_off = struct.unpack_from("<I", dng0, 4)[0]
    num_entries = struct.unpack_from("<H", dng0, ifd_off)[0]
    strip_off = None
    white_val = None
    for idx in range(num_entries):
        tag, _, _, val_raw = struct.unpack_from("<HHI4s", dng0, ifd_off + 2 + idx * 12)
        if tag == 273:
            strip_off = struct.unpack("<I", val_raw)[0]
        elif tag == 50717:
            white_val = struct.unpack("<I", val_raw)[0]
    assert white_val == 4095
    assert strip_off is not None
    assert dng0[strip_off:] == struct.pack(f"<{w * h}H", *vals0)


def test_craw_arw2_zcr1_dng_export_and_progress(tmp_path: Path) -> None:
    w, h = 64, 4  # 32B/块 ARW2 最小有效维度
    frame_bytes = w * h
    zcr1_hdr = cap.build_zcr1_header(w, h, exp.ZCR1_ENC_CRAW, frame_bytes, 2, 0)
    f0 = bytes((i & 0xFF) for i in range(frame_bytes))
    f1 = bytes(((i * 3 + 17) & 0xFF) for i in range(frame_bytes))
    raw_path = tmp_path / "ZVP_USB_CRAW.RAW"
    raw_path.write_bytes(zcr1_hdr + f0 + f1)

    hdr = exp.parse_zcr1_header_bytes(raw_path.read_bytes()[: exp.ZCR1_HDR_BYTES])
    progress: list[tuple[int, int]] = []
    seq_dir, cnt = exp.export_cinemadng_sequence(
        raw_path, hdr, tmp_path / "out_craw_dng", progress_cb=lambda c, t: progress.append((c, t))
    )
    assert cnt == 2
    assert progress == [(1, 2), (2, 2)]
    dng0 = (seq_dir / "ZVP_USB_CRAW_000000.dng").read_bytes()
    ifd_off = struct.unpack_from("<I", dng0, 4)[0]
    num_entries = struct.unpack_from("<H", dng0, ifd_off)[0]
    black_val = white_val = strip_off = strip_len = None
    for idx in range(num_entries):
        tag, _, _, val_raw = struct.unpack_from("<HHI4s", dng0, ifd_off + 2 + idx * 12)
        if tag == 273:
            strip_off = struct.unpack("<I", val_raw)[0]
        elif tag == 279:
            strip_len = struct.unpack("<I", val_raw)[0]
        elif tag == 50714:
            black_val = struct.unpack("<I", val_raw)[0]
        elif tag == 50717:
            white_val = struct.unpack("<I", val_raw)[0]
    assert black_val == 512 and white_val == 16383
    assert strip_off is not None and strip_len == w * h * 2
    assert len(dng0) == strip_off + w * h * 2


def test_bayer16_uncomp_default_dng_levels_and_preview(tmp_path: Path) -> None:
    w, h = 64, 4
    # 1) 无压真 12-bit << 2 (enc=1): 校验默认黑/白电平 512/16383 与首帧预览
    vals16 = [((512 + (i * 47) % 15000) & ~3) for i in range(w * h)]
    pix16 = struct.pack(f"<{w * h}H", *vals16)
    raw16 = tmp_path / "ZVP_USB_UNCOMP12.RAW"
    raw16.write_bytes(cap.build_zcr1_header(w, h, exp.ZCR1_ENC_BAYER16, len(pix16), 1, 0) + pix16)

    hdr16 = exp.parse_zcr1_header_bytes(raw16.read_bytes()[: exp.ZCR1_HDR_BYTES])
    seq_dir, cnt = exp.export_cinemadng_sequence(raw16, hdr16, tmp_path / "out_uncomp_dng")
    assert cnt == 1
    dng0 = (seq_dir / "ZVP_USB_UNCOMP12_000000.dng").read_bytes()
    ifd_off = struct.unpack_from("<I", dng0, 4)[0]
    num_entries = struct.unpack_from("<H", dng0, ifd_off)[0]
    black_val = white_val = None
    for idx in range(num_entries):
        tag, _, _, val_raw = struct.unpack_from("<HHI4s", dng0, ifd_off + 2 + idx * 12)
        if tag == 50714:
            black_val = struct.unpack("<I", val_raw)[0]
        elif tag == 50717:
            white_val = struct.unpack("<I", val_raw)[0]
    assert black_val == 512 and white_val == 16383

    img16 = app.decode_craw_preview(raw16, lang="zh")
    assert img16.mode == "RGB" and img16.size == (w // 2, h // 2)

    # 2) 硬件 cRAW (enc=2) 首帧预览
    craw_buf = bytes((i & 0xFF) for i in range(w * h))
    raw_craw = tmp_path / "ZVP_USB_CRAW_PREV.RAW"
    raw_craw.write_bytes(cap.build_zcr1_header(w, h, exp.ZCR1_ENC_CRAW, len(craw_buf), 1, 0) + craw_buf)
    img_craw = app.decode_craw_preview(raw_craw, lang="en")
    assert img_craw.mode == "RGB" and img_craw.size == (w // 2, h // 2)

    # 3) 紧凑打包 12-bit (enc=12) 首帧预览
    p12 = _pack_12bit_ref([((128 + i * 11) & 0xFFF) for i in range(w * h)])
    raw12 = tmp_path / "ZVP_USB_PACK12_PREV.RAW"
    raw12.write_bytes(cap.build_zcr1_header(w, h, exp.ZCR1_ENC_BAYER12_PACKED, len(p12), 1, 0) + p12)
    img12 = app.decode_craw_preview(raw12, lang="zh")
    assert img12.mode == "RGB" and img12.size == (w // 2, h // 2)


def test_parse_info_mode_flags() -> None:
    # 未设置 MODE_VALID 时默认兼容旧固件视为视频档
    assert app.parse_info_mode_flags(0x00) == (False, True)
    # MODE_VALID=1 且 MOVIE_HD30P=0 -> 明确非视频档
    assert app.parse_info_mode_flags(app.INFO_FLAG_MODE_VALID) == (True, False)
    # MODE_VALID=1 且 MOVIE_HD30P=1 -> 处于 HD 30P 视频档
    assert app.parse_info_mode_flags(app.INFO_FLAG_MODE_VALID | app.INFO_FLAG_MOVIE_HD30P) == (True, True)
