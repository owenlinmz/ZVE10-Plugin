/*
 * Portions derived from mods/open_gate/open_gate.c in https://github.com/ivica00/bionz-x-research:
 *
 * MIT License
 *
 * Copyright (c) 2026 ivica00
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "zvp_opengate.h"
#include "zvp_i18n.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * ZV-E10 2.03 av-cam.bin (ORIL v4, PA0=0x035C6000, DATA VA=0x64560700)
 * 26 个已通过逐字节比对 + 真机寄存器/RTMD (5983x3989) 验证的 Mode 10 3:2 OpenGate 位点：
 *   - [0..12]  Group B (SEL24/25/30): 13 处 4K/HD 返回指令 -> mov/movne/moveq r0, #0x44 (Mode 10)
 *   - [13..16] Group C (Timing Row 10): Mode 10 NTSC/PAL V1/V2 -> 2425 (0x0979, ~23.98p)
 *   - [17]     Group S (SyncRCCalc tbb[0] @ PA 0x0394DE4E): case 0 (16:9, 0x0A) -> case 2 (3:2, 0x04)
 *   - [18..19] Group L (VphCalcPanelAutoAspectBars @ PA 0x03DC9D64 / 0x03DC9D7E): 机背 LCD 3:2 自动反挤压
 *   - [20..25] Group V (config_start_param_avc HD rows 12/13/14 +0x56..+0x59):
 *              H.264 SPS VUI Extended_SAR 27:32 (AspectIdc 1->255, SarWidth 4->27, SarHeight 3->32)
 *
 * 注：已彻底移除历史 Group D (CamCore 0x44 中段宽度 1600->1996 强改)，消除 Issue #47 中后段宽度失配硬复位。
 */
static const zvp_opengate_site_t k_opengate_sites[ZVP_OPENGATE_SITE_COUNT] = {
    /* 0..4: SEL24 (0x639283A8) — HD 0x07 & 4K 0x1F -> 0x44 (Mode 10) */
    { 0x03928448u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x07u, 0x20u }, { 0x44u, 0x20u } },
    { 0x0392846Au, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x1Fu, 0x20u }, { 0x44u, 0x20u } },
    { 0x0392847Cu, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x1Fu, 0x20u }, { 0x44u, 0x20u } },
    { 0x0392848Cu, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x1Fu, 0x20u }, { 0x44u, 0x20u } },
    { 0x039284B0u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x07u, 0x20u }, { 0x44u, 0x20u } },

    /* 5..9: SEL25 (0x639284CC) — HD 0x05 & 4K PAL 0x89 / NTSC 0x13 -> 0x44 (Mode 10) */
    { 0x03928598u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x05u, 0x20u }, { 0x44u, 0x20u } },
    { 0x0392861Cu, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x89u, 0x20u }, { 0x44u, 0x20u } },
    { 0x03928622u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x13u, 0x20u }, { 0x44u, 0x20u } },
    { 0x03928634u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x13u, 0x20u }, { 0x44u, 0x20u } },
    { 0x03928670u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x05u, 0x20u }, { 0x44u, 0x20u } },

    /* 10..12: SEL30 (0x639286B0) — HD 0x05 & 4K 0x13 -> 0x44 (Mode 10) */
    { 0x03928738u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x05u, 0x20u }, { 0x44u, 0x20u } },
    { 0x0392877Eu, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x13u, 0x20u }, { 0x44u, 0x20u } },
    { 0x039287A2u, 2u, ZVP_OPENGATE_GRP_MODE10, { 0x05u, 0x20u }, { 0x44u, 0x20u } },

    /* 13..16: Mode 10 (idx=10) NTSC/PAL 行场时序 V1/V2 -> 2425 (24p 精确帧率匹配) */
    /* NTSC row[10] @ 0x03E78970: H=619, stock V=1940 (0x0794) -> 2425 (0x0979) */
    { 0x03E78974u, 4u, ZVP_OPENGATE_GRP_TIMING24P,
      { 0x94u, 0x07u, 0x00u, 0x00u }, { 0x79u, 0x09u, 0x00u, 0x00u } },
    { 0x03E78980u, 4u, ZVP_OPENGATE_GRP_TIMING24P,
      { 0x94u, 0x07u, 0x00u, 0x00u }, { 0x79u, 0x09u, 0x00u, 0x00u } },
    /* PAL row[10] @ 0x03E78B98: H=619, stock V=2325 (0x0915) -> 2425 (0x0979) */
    { 0x03E78B9Cu, 4u, ZVP_OPENGATE_GRP_TIMING24P,
      { 0x15u, 0x09u, 0x00u, 0x00u }, { 0x79u, 0x09u, 0x00u, 0x00u } },
    { 0x03E78BA8u, 4u, ZVP_OPENGATE_GRP_TIMING24P,
      { 0x15u, 0x09u, 0x00u, 0x00u }, { 0x79u, 0x09u, 0x00u, 0x00u } },

    /* 17: SyncRCCalc aspect tbb[0] (0x6394DE4E): case 0 (16:9, off=0x0A) -> case 2 (3:2, off=0x04) */
    { 0x0394DE4Eu, 2u, ZVP_OPENGATE_GRP_SYNCRC32, { 0x0Au, 0x13u }, { 0x04u, 0x13u } },

    /* 18..19: VphCalcPanelAutoAspectBars (0x63DC9D64 / 0x63DC9D7E): Movie 16:9 -> 3:2 面板反挤压 */
    { 0x03DC9D64u, 2u, ZVP_OPENGATE_GRP_LCD_DESQ, { 0x07u, 0xD0u }, { 0x05u, 0xD0u } },
    { 0x03DC9D7Eu, 2u, ZVP_OPENGATE_GRP_LCD_DESQ, { 0x03u, 0xD0u }, { 0x05u, 0xD0u } },

    /* 20..25: config_start_param_avc HD rows 12/13/14 (29.97p / 25p / 23.98p) +0x56..+0x59
     * AspectIdc=1(1:1), SarWidth=4, SarHeight=3, Overscan=0 -> Extended_SAR(0xFF) 27:32 (1920x1080 -> DAR 3:2) */
    { 0x03E8AB26u, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x01u, 0x04u }, { 0xFFu, 0x1Bu } },
    { 0x03E8AB28u, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x03u, 0x00u }, { 0x20u, 0x00u } },
    { 0x03E8AB8Au, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x01u, 0x04u }, { 0xFFu, 0x1Bu } },
    { 0x03E8AB8Cu, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x03u, 0x00u }, { 0x20u, 0x00u } },
    { 0x03E8ABEEu, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x01u, 0x04u }, { 0xFFu, 0x1Bu } },
    { 0x03E8ABF0u, 2u, ZVP_OPENGATE_GRP_SPS_SAR32, { 0x03u, 0x00u }, { 0x20u, 0x00u } },
};

/* libmpr.so :: mp4_tkhd_payload_serializer (0x0085D39C) 原厂前 8 字节序言 */
static const uint8_t k_orig_tkhd_ser[8] = {
    0x2Du, 0xE9u, 0xF0u, 0x4Fu, 0xB7u, 0xB0u, 0x04u, 0xAFu
};

#if !defined(ZVP_HOST_TEST) && defined(__arm__)
extern uint32_t zvp_opengate_orig_tkhd_ser(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                           uint8_t *desc, uint32_t a5, uint32_t a6);
extern uint32_t zvp_opengate_tkhd_resume_slot;
#else
static uint32_t zvp_opengate_tkhd_resume_slot = 0u;
static uint32_t (*s_host_orig_tkhd_cb)(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                       uint8_t *desc, uint32_t a5, uint32_t a6) = NULL;
static uint32_t zvp_opengate_orig_tkhd_ser(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                           uint8_t *desc, uint32_t a5, uint32_t a6)
{
    return s_host_orig_tkhd_cb ? s_host_orig_tkhd_cb(a0, a1, a2, a3, desc, a5, a6) : 0u;
}
void zvp_opengate_host_set_tkhd_cb(uint32_t (*cb)(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                                  uint8_t *desc, uint32_t a5, uint32_t a6),
                                   uint32_t **out_resume_slot)
{
    s_host_orig_tkhd_cb = cb;
    if (out_resume_slot) {
        *out_resume_slot = &zvp_opengate_tkhd_resume_slot;
    }
}
#endif

static zvp_opengate_ctx_t *volatile s_active_og_ctx = NULL;

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void encode_thumb_abs_branch8(uint8_t out[8], uintptr_t target)
{
    uint32_t tgt = (uint32_t)target | 1u;
    out[0] = 0xDFu; out[1] = 0xF8u; out[2] = 0x00u; out[3] = 0xF0u;
    memcpy(out + 4, &tgt, 4u);
}

static void og_logf(const zvp_opengate_ctx_t *ctx, const char *fmt, ...)
{
    if (!ctx || !ctx->ops.log_msg || !fmt) {
        return;
    }
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (n > 0) {
        ctx->ops.log_msg(msg);
    }
}

static bool opengate_is_valid_mode(zvp_opengate_mode_t mode)
{
    return mode == ZVP_OPENGATE_MODE_OFF ||
           mode == ZVP_OPENGATE_MODE_OG32_24P ||
           mode == ZVP_OPENGATE_MODE_OG32_30P;
}

static bool opengate_group_active(zvp_opengate_group_t grp, zvp_opengate_mode_t mode)
{
    switch (mode) {
    case ZVP_OPENGATE_MODE_OG32_24P:
        return grp == ZVP_OPENGATE_GRP_MODE10 ||
               grp == ZVP_OPENGATE_GRP_TIMING24P ||
               grp == ZVP_OPENGATE_GRP_SYNCRC32 ||
               grp == ZVP_OPENGATE_GRP_LCD_DESQ ||
               grp == ZVP_OPENGATE_GRP_SPS_SAR32;
    case ZVP_OPENGATE_MODE_OG32_30P:
        return grp == ZVP_OPENGATE_GRP_MODE10 ||
               grp == ZVP_OPENGATE_GRP_SYNCRC32 ||
               grp == ZVP_OPENGATE_GRP_LCD_DESQ ||
               grp == ZVP_OPENGATE_GRP_SPS_SAR32;
    case ZVP_OPENGATE_MODE_OFF:
    default:
        return false;
    }
}

static const uint8_t *opengate_want_bytes(const zvp_opengate_site_t *s,
                                          zvp_opengate_mode_t mode)
{
    return opengate_group_active((zvp_opengate_group_t)s->group, mode) ? s->patched : s->stock;
}

static bool verify_oril_header(const zvp_opengate_ctx_t *ctx)
{
    uint8_t hdr[0xC0];
    if (ctx->ops.phys_read(ZVP_OPENGATE_AVCAM_PA_BASE, hdr, sizeof(hdr)) != 0) {
        return false;
    }
    const uint32_t m0 = read_le32(hdr + 0x00u);
    const uint32_t m1 = read_le32(hdr + 0x04u);
    const uint32_t ver = read_le32(hdr + 0x08u);
    const uint32_t dva = read_le32(hdr + 0xB8u);
    const uint32_t dsz = read_le32(hdr + 0xBCu);
    return (m0 == ZVP_OPENGATE_ORIL_MAGIC_0 &&
            m1 == ZVP_OPENGATE_ORIL_MAGIC_1 &&
            ver == ZVP_OPENGATE_ORIL_VERSION &&
            dva == ZVP_OPENGATE_ORIL_DATA_VA &&
            dsz == ZVP_OPENGATE_ORIL_DATA_SZ);
}

static int preflight_sites(const zvp_opengate_ctx_t *ctx, int32_t *out_bad_idx)
{
    uint8_t buf[ZVP_OPENGATE_MAX_SITE_BYTES];
    for (uint32_t i = 0u; i < ZVP_OPENGATE_SITE_COUNT; i++) {
        const zvp_opengate_site_t *s = &k_opengate_sites[i];
        if (s->len == 0u || s->len > ZVP_OPENGATE_MAX_SITE_BYTES) {
            if (out_bad_idx) {
                *out_bad_idx = (int32_t)i;
            }
            return -1;
        }
        if (ctx->ops.phys_read(s->pa, buf, s->len) != 0) {
            if (out_bad_idx) {
                *out_bad_idx = (int32_t)i;
            }
            return -1;
        }
        if (memcmp(buf, s->stock, s->len) != 0 &&
            memcmp(buf, s->patched, s->len) != 0) {
            if (out_bad_idx) {
                *out_bad_idx = (int32_t)i;
            }
            return -1;
        }
    }
    if (out_bad_idx) {
        *out_bad_idx = -1;
    }
    return 0;
}

static int write_and_verify_site(const zvp_opengate_ctx_t *ctx,
                                 const zvp_opengate_site_t *s,
                                 const uint8_t *want,
                                 bool *out_changed)
{
    uint8_t cur[ZVP_OPENGATE_MAX_SITE_BYTES];
    if (out_changed) {
        *out_changed = false;
    }
    if (ctx->ops.phys_read(s->pa, cur, s->len) != 0) {
        return -1;
    }
    if (memcmp(cur, want, s->len) == 0) {
        return 0;
    }
    if (ctx->ops.phys_write(s->pa, want, s->len) != 0) {
        return -1;
    }
    if (ctx->ops.phys_read(s->pa, cur, s->len) != 0) {
        return -1;
    }
    if (memcmp(cur, want, s->len) != 0) {
        return -1;
    }
    if (out_changed) {
        *out_changed = true;
    }
    return 0;
}

bool zvp_opengate_should_rewrite_tkhd_dar(zvp_opengate_mode_t mode,
                                          uint8_t ver,
                                          uint32_t w_fp16,
                                          uint32_t h_fp16,
                                          bool bypassed)
{
    if (bypassed) {
        return false;
    }
    if (mode != ZVP_OPENGATE_MODE_OG32_24P && mode != ZVP_OPENGATE_MODE_OG32_30P) {
        return false;
    }
    if (ver != 0u && ver != 1u) {
        return false;
    }
    return (w_fp16 == ZVP_OPENGATE_FP16_1920 && h_fp16 == ZVP_OPENGATE_FP16_1080);
}

#if !defined(ZVP_HOST_TEST)
__attribute__((visibility("hidden")))
#endif
uint32_t zvp_opengate_hook_tkhd_ser(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                    uint8_t *desc, uint32_t a5, uint32_t a6)
{
    zvp_opengate_ctx_t *ctx = __atomic_load_n(&s_active_og_ctx, __ATOMIC_ACQUIRE);
    if (!ctx || !__atomic_load_n(&ctx->tkhd_hook_installed, __ATOMIC_ACQUIRE)) {
        return zvp_opengate_orig_tkhd_ser(a0, a1, a2, a3, desc, a5, a6);
    }

    __atomic_fetch_add(&ctx->tkhd_inflight, 1u, __ATOMIC_ACQ_REL);
    __atomic_fetch_add(&ctx->tkhd_hook_hits, 1u, __ATOMIC_RELAXED);

    zvp_opengate_mode_t mode = __atomic_load_n(&ctx->mode, __ATOMIC_ACQUIRE);
    bool bypassed = ctx->ops.is_bypassed ? ctx->ops.is_bypassed() : false;
    bool patched = false;
    uint32_t orig_h = 0u;

    if (desc) {
        uint8_t ver = desc[0];
        uint32_t w_fp16 = read_le32(desc + ZVP_OPENGATE_TKHD_DESC_W_OFF);
        uint32_t h_fp16 = read_le32(desc + ZVP_OPENGATE_TKHD_DESC_H_OFF);
        if (zvp_opengate_should_rewrite_tkhd_dar(mode, ver, w_fp16, h_fp16, bypassed)) {
            orig_h = h_fp16;
            write_le32(desc + ZVP_OPENGATE_TKHD_DESC_H_OFF, ZVP_OPENGATE_FP16_1280);
            patched = true;
            __atomic_fetch_add(&ctx->tkhd_hook_rewrites, 1u, __ATOMIC_RELAXED);
        }
    }

    uint32_t rc = zvp_opengate_orig_tkhd_ser(a0, a1, a2, a3, desc, a5, a6);

    if (patched && desc) {
        write_le32(desc + ZVP_OPENGATE_TKHD_DESC_H_OFF, orig_h);
        og_logf(ctx, "[opengate] MP4 tkhd DAR 3:2 写入完成: 1920x1080 -> 1920x1280 (mode=%u rc=%u)",
                (unsigned)mode, (unsigned)rc);
    }

    __atomic_fetch_sub(&ctx->tkhd_inflight, 1u, __ATOMIC_RELEASE);
    return rc;
}

int zvp_opengate_ensure_tkhd_hook(zvp_opengate_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    __atomic_store_n(&s_active_og_ctx, ctx, __ATOMIC_RELEASE);
    if (__atomic_load_n(&ctx->tkhd_hook_installed, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    if (!ctx->ops.find_module_base || !ctx->ops.read_mem || !ctx->ops.write_mem) {
        return -ENODEV;
    }

    uintptr_t base = ctx->ops.find_module_base("libmpr.so");
    if (!base) {
        return -ENOENT;
    }

    uintptr_t target = base + (uintptr_t)ZVP_OPENGATE_LIBMPR_TKHD_OFF;
    uint8_t probe[8] = { 0 };
    if (ctx->ops.read_mem(target, probe, sizeof(probe)) != 0) {
        og_logf(ctx, "[opengate] libmpr tkhd 读取失败 (addr=0x%lx)", (unsigned long)target);
        return -EIO;
    }

    uint8_t br[8];
    encode_thumb_abs_branch8(br, (uintptr_t)&zvp_opengate_hook_tkhd_ser);
    if (memcmp(probe, br, sizeof(br)) == 0 && zvp_opengate_tkhd_resume_slot != 0u) {
        ctx->libmpr_base = base;
        __atomic_store_n(&ctx->tkhd_hook_installed, true, __ATOMIC_RELEASE);
        return 0;
    }

    if (memcmp(probe, k_orig_tkhd_ser, sizeof(k_orig_tkhd_ser)) != 0) {
        og_logf(ctx, "[opengate] libmpr tkhd 序言不匹配，跳过 3:2 DAR 钩子 (%02x%02x%02x%02x)",
                probe[0], probe[1], probe[2], probe[3]);
        return -EFAULT;
    }

    uint32_t resume_addr = (uint32_t)(target + 8u) | 1u;
    if (ctx->ops.write_mem((uintptr_t)&zvp_opengate_tkhd_resume_slot,
                           &resume_addr, sizeof(resume_addr)) != 0) {
        og_logf(ctx, "[opengate] libmpr tkhd 跳板槽写入失败");
        return -EIO;
    }

    if (ctx->ops.write_mem(target, br, sizeof(br)) != 0) {
        og_logf(ctx, "[opengate] libmpr tkhd 内联分支写入失败");
        return -EIO;
    }

    uint8_t verify[8] = { 0 };
    if (ctx->ops.read_mem(target, verify, sizeof(verify)) != 0 ||
        memcmp(verify, br, sizeof(br)) != 0) {
        (void)ctx->ops.write_mem(target, k_orig_tkhd_ser, sizeof(k_orig_tkhd_ser));
        og_logf(ctx, "[opengate] libmpr tkhd 回读校验失败，已回滚");
        return -EFAULT;
    }

    ctx->libmpr_base = base;
    __atomic_store_n(&ctx->tkhd_hook_installed, true, __ATOMIC_RELEASE);
    og_logf(ctx, "[opengate] libmpr mp4_tkhd_payload_serializer 3:2 DAR 钩子挂载成功 (base=0x%lx)",
            (unsigned long)base);
    return 0;
}

void zvp_opengate_uninstall_tkhd_hook(zvp_opengate_ctx_t *ctx)
{
    if (!ctx || !__atomic_load_n(&ctx->tkhd_hook_installed, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&ctx->tkhd_hook_installed, false, __ATOMIC_RELEASE);
    __sync_synchronize();
    if (ctx->libmpr_base && ctx->ops.write_mem) {
        uintptr_t target = ctx->libmpr_base + (uintptr_t)ZVP_OPENGATE_LIBMPR_TKHD_OFF;
        (void)ctx->ops.write_mem(target, k_orig_tkhd_ser, sizeof(k_orig_tkhd_ser));
    }
    og_logf(ctx, "[opengate] 已卸载 libmpr tkhd 3:2 DAR 钩子");
}

const zvp_opengate_site_t *zvp_opengate_get_sites(uint32_t *out_count)
{
    if (out_count) {
        *out_count = ZVP_OPENGATE_SITE_COUNT;
    }
    return k_opengate_sites;
}

void zvp_opengate_init(zvp_opengate_ctx_t *ctx, const zvp_opengate_platform_ops_t *ops)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->initialized = true;
    ctx->mode = ZVP_OPENGATE_MODE_OFF;
    ctx->last_err = ZVP_OPENGATE_ERR_NONE;
    ctx->last_err_site = -1;
    if (ops) {
        ctx->ops = *ops;
    }
    snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
             ZVP_TR("OpenGate 3:2 已就绪 (默认关闭)", "OpenGate 3:2 Ready (OFF)", "OpenGate 3:2 sẵn sàng (tắt)", "OpenGate 3:2 待機 (既定オフ)", "OpenGate 3:2 พร้อม (ปิด)", "OpenGate 3:2 Siap (OFF)", "OpenGate 3:2 已就緒 (預設關閉)"));
    __atomic_store_n(&s_active_og_ctx, ctx, __ATOMIC_RELEASE);
    if (ctx->ops.find_module_base && ctx->ops.read_mem && ctx->ops.write_mem) {
        (void)zvp_opengate_ensure_tkhd_hook(ctx);
    }
}

int zvp_opengate_set_mode(zvp_opengate_ctx_t *ctx, zvp_opengate_mode_t mode)
{
    if (!ctx || !ctx->initialized || !opengate_is_valid_mode(mode)) {
        return -1;
    }
    if (!ctx->ops.phys_read || !ctx->ops.phys_write) {
        ctx->last_err = ZVP_OPENGATE_ERR_NO_OPS;
        ctx->last_err_site = -1;
        snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
                 ZVP_TR("未就绪: 缺少物理内存接口", "Not ready: missing phys ops", "Thiếu thao tác I/O vật lý", "未準備: 物理I/Oなし", "ไม่พร้อม: ไม่มี phys ops", "Belum siap: phys ops kosong", "未就緒: 缺少實體記憶體介面"));
        return -1;
    }
    if (!verify_oril_header(ctx)) {
        ctx->last_err = ZVP_OPENGATE_ERR_ORIL_HDR;
        ctx->last_err_site = -1;
        snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s",
                 ZVP_TR("固件不匹配: av-cam ORIL 头异常", "FW mismatch: ORIL hdr error", "Sai firmware: lỗi đầu ORIL", "FW不一致: ORILヘッダ異常", "FW ไม่ตรง: หัว ORIL ผิด", "FW tak cocok: header ORIL err", "韌體不匹配: av-cam ORIL 頭異常"));
        return -1;
    }

    int32_t bad_idx = -1;
    if (preflight_sites(ctx, &bad_idx) != 0) {
        ctx->last_err = ZVP_OPENGATE_ERR_PREFLIGHT;
        ctx->last_err_site = bad_idx;
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("预检失败 @ site#%d (0x%08X)", "Preflight fail @ #%d (0x%08X)", "Lỗi kiểm tra #%d (0x%08X)", "事前検証失敗 @ #%d (0x%08X)", "ตรวจไม่ผ่าน @ #%d (0x%08X)", "Preflight gagal @ #%d (0x%08X)", "預檢失敗 @ site#%d (0x%08X)"),
                 (int)bad_idx,
                 (bad_idx >= 0 && (uint32_t)bad_idx < ZVP_OPENGATE_SITE_COUNT)
                     ? k_opengate_sites[bad_idx].pa
                     : 0u);
        return -1;
    }

    /* 先记录写入前的真实字节快照，保证失败时可精确回滚至前一有效状态 */
    uint8_t prev_snap[ZVP_OPENGATE_SITE_COUNT][ZVP_OPENGATE_MAX_SITE_BYTES];
    for (uint32_t i = 0u; i < ZVP_OPENGATE_SITE_COUNT; i++) {
        const zvp_opengate_site_t *s = &k_opengate_sites[i];
        if (ctx->ops.phys_read(s->pa, prev_snap[i], s->len) != 0) {
            ctx->last_err = ZVP_OPENGATE_ERR_PREFLIGHT;
            ctx->last_err_site = (int32_t)i;
            snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                     ZVP_TR("快照读取失败 @ site#%u", "Snapshot fail @ #%u", "Lỗi lưu trạng thái #%u", "スナップショット失敗 @ #%u", "อ่านสถานะพลาด @ #%u", "Gagal snapshot @ #%u", "快照讀取失敗 @ site#%u"), (unsigned)i);
            return -1;
        }
    }

    uint32_t written = 0u;
    for (uint32_t i = 0u; i < ZVP_OPENGATE_SITE_COUNT; i++) {
        const zvp_opengate_site_t *s = &k_opengate_sites[i];
        const uint8_t *want = opengate_want_bytes(s, mode);
        bool changed = false;
        if (write_and_verify_site(ctx, s, want, &changed) != 0) {
            bool rollback_ok = true;
            for (int32_t r = (int32_t)i; r >= 0; r--) {
                const zvp_opengate_site_t *rs = &k_opengate_sites[r];
                if (write_and_verify_site(ctx, rs, prev_snap[r], NULL) != 0) {
                    rollback_ok = false;
                }
            }
            ctx->last_err = rollback_ok ? ZVP_OPENGATE_ERR_WRITE_ROLLED : ZVP_OPENGATE_ERR_ROLLBACK_FAIL;
            ctx->last_err_site = (int32_t)i;
            snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                     rollback_ok ? ZVP_TR("写入失败并已回滚 @ site#%u", "Write fail, rolled back #%u", "Lỗi ghi, đã hoàn tác #%u", "書込失敗・復元済 @ #%u", "เขียนพลาด คืนค่าแล้ว @ #%u", "Gagal tulis, pulih #%u", "寫入失敗並已回滾 @ site#%u")
                                 : ZVP_TR("写入及回滚失败 @ site#%u", "Write & rollback fail #%u", "Lỗi ghi và hoàn tác #%u", "書込・復元失敗 @ #%u", "เขียนและคืนค่าพลาด @ #%u", "Gagal tulis & pulih #%u", "寫入及回滾失敗 @ site#%u"),
                     (unsigned)i);
            return -1;
        }
        if (changed) {
            written++;
        }
    }

    __atomic_store_n(&ctx->mode, mode, __ATOMIC_RELEASE);
    ctx->last_err = ZVP_OPENGATE_ERR_NONE;
    ctx->last_err_site = -1;
    ctx->last_written = written;
    ctx->apply_count++;

    if (mode != ZVP_OPENGATE_MODE_OFF &&
        ctx->ops.find_module_base && ctx->ops.read_mem && ctx->ops.write_mem) {
        (void)zvp_opengate_ensure_tkhd_hook(ctx);
    }

    if (mode == ZVP_OPENGATE_MODE_OG32_24P) {
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("OpenGate 3:2 24p 已启用 (改写 %u 位点)", "OpenGate 3:2 24p ON (%u sites)", "Bật OpenGate 3:2 24p (%u vị trí)", "OpenGate 3:2 24p 有効 (%u箇所)", "เปิด OpenGate 3:2 24p (%u จุด)", "OpenGate 3:2 24p ON (%u titik)", "OpenGate 3:2 24p 已啟用 (改寫 %u 位點)"),
                 (unsigned)written);
    } else if (mode == ZVP_OPENGATE_MODE_OG32_30P) {
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("OpenGate 3:2 25/30p 已启用 (改写 %u 位点)", "OpenGate 3:2 25/30p ON (%u sites)", "Bật OpenGate 3:2 25/30p (%u vị trí)", "OpenGate 3:2 25/30p 有効 (%u箇所)", "เปิด OpenGate 3:2 25/30p (%u จุด)", "OpenGate 3:2 25/30p ON (%u titik)", "OpenGate 3:2 25/30p 已啟用 (改寫 %u 位點)"),
                 (unsigned)written);
    } else {
        snprintf(ctx->status_msg, sizeof(ctx->status_msg),
                 ZVP_TR("已还原原厂模式 (恢复 %u 位点)", "Restored Stock Mode (%u sites)", "Đã về chế độ gốc (%u vị trí)", "純正モードへ復元 (%u箇所)", "คืนค่าโหมดเดิมแล้ว (%u จุด)", "Mode Bawaan Pulih (%u titik)", "已還原原廠模式 (恢復 %u 位點)"),
                 (unsigned)written);
    }
    return 0;
}

int zvp_opengate_shutdown(zvp_opengate_ctx_t *ctx)
{
    if (!ctx || !ctx->initialized || ctx->mode == ZVP_OPENGATE_MODE_OFF) {
        return 0;
    }
    return zvp_opengate_set_mode(ctx, ZVP_OPENGATE_MODE_OFF);
}
