#include "zvp_palette.h"
#include "zvp_color_cal.h"

#include <string.h>

static double pal_clamp(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int32_t pal_round_i32(double v)
{
    return (v >= 0.0) ? (int32_t)(v + 0.5) : (int32_t)(v - 0.5);
}

int16_t zvp_palette_clamp_coord(int32_t v)
{
    if (v < ZVP_PALETTE_COORD_MIN) return (int16_t)ZVP_PALETTE_COORD_MIN;
    if (v > ZVP_PALETTE_COORD_MAX) return (int16_t)ZVP_PALETTE_COORD_MAX;
    return (int16_t)v;
}

void zvp_palette_init(zvp_palette_ctx_t *ctx)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->enabled = false;
    ctx->mode = ZVP_PALETTE_MODE_STYLE;
}

void zvp_palette_set_enabled(zvp_palette_ctx_t *ctx, bool enabled)
{
    if (!ctx) return;
    ctx->enabled = enabled;
}

void zvp_palette_set_mode(zvp_palette_ctx_t *ctx, zvp_palette_mode_t mode)
{
    if (!ctx) return;
    ctx->mode = (mode == ZVP_PALETTE_MODE_WB) ? ZVP_PALETTE_MODE_WB : ZVP_PALETTE_MODE_STYLE;
}

void zvp_palette_toggle_mode(zvp_palette_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->mode = (ctx->mode == ZVP_PALETTE_MODE_STYLE)
                    ? ZVP_PALETTE_MODE_WB
                    : ZVP_PALETTE_MODE_STYLE;
}

void zvp_palette_set_coords(zvp_palette_ctx_t *ctx,
                            zvp_palette_mode_t mode,
                            int16_t x10,
                            int16_t y10)
{
    if (!ctx) return;
    int16_t cx = zvp_palette_clamp_coord(x10);
    int16_t cy = zvp_palette_clamp_coord(y10);
    if (mode == ZVP_PALETTE_MODE_WB) {
        if (ctx->wb_x10 != cx || ctx->wb_y10 != cy) {
            ctx->wb_x10 = cx;
            ctx->wb_y10 = cy;
            ctx->dirty = true;
        }
    } else {
        if (ctx->style_x10 != cx || ctx->style_y10 != cy) {
            ctx->style_x10 = cx;
            ctx->style_y10 = cy;
            ctx->dirty = true;
        }
    }
}

void zvp_palette_set_active_coords(zvp_palette_ctx_t *ctx, int16_t x10, int16_t y10)
{
    if (!ctx) return;
    zvp_palette_set_coords(ctx, ctx->mode, x10, y10);
}

void zvp_palette_get_active_coords(const zvp_palette_ctx_t *ctx,
                                   int16_t *out_x10,
                                   int16_t *out_y10)
{
    if (!ctx) {
        if (out_x10) *out_x10 = 0;
        if (out_y10) *out_y10 = 0;
        return;
    }
    if (ctx->mode == ZVP_PALETTE_MODE_WB) {
        if (out_x10) *out_x10 = ctx->wb_x10;
        if (out_y10) *out_y10 = ctx->wb_y10;
    } else {
        if (out_x10) *out_x10 = ctx->style_x10;
        if (out_y10) *out_y10 = ctx->style_y10;
    }
}

void zvp_palette_reset_active(zvp_palette_ctx_t *ctx)
{
    if (!ctx) return;
    zvp_palette_set_coords(ctx, ctx->mode, 0, 0);
}

void zvp_palette_reset_all(zvp_palette_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->style_x10 != 0 || ctx->style_y10 != 0 ||
        ctx->wb_x10 != 0 || ctx->wb_y10 != 0) {
        ctx->style_x10 = 0;
        ctx->style_y10 = 0;
        ctx->wb_x10 = 0;
        ctx->wb_y10 = 0;
        ctx->dirty = true;
    }
}

bool zvp_palette_is_neutral(const zvp_palette_ctx_t *ctx)
{
    if (!ctx) return true;
    return ctx->style_x10 == 0 && ctx->style_y10 == 0 &&
           ctx->wb_x10 == 0 && ctx->wb_y10 == 0;
}

bool zvp_palette_active_is_neutral(const zvp_palette_ctx_t *ctx)
{
    if (!ctx) return true;
    if (ctx->mode == ZVP_PALETTE_MODE_WB) {
        return ctx->wb_x10 == 0 && ctx->wb_y10 == 0;
    }
    return ctx->style_x10 == 0 && ctx->style_y10 == 0;
}

void zvp_palette_mark_dirty(zvp_palette_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->dirty = true;
}

bool zvp_palette_needs_resync(const zvp_palette_ctx_t *ctx,
                              uint32_t active_sel,
                              uint32_t last_base_sel,
                              bool hook_installed,
                              bool pal_override_active,
                              bool force)
{
    if (!ctx) {
        return false;
    }
    if (!zvp_palette_is_neutral(ctx)) {
        return force || !hook_installed ||
               last_base_sel != active_sel || !pal_override_active;
    }
    return pal_override_active;
}

bool zvp_palette_should_apply_now(const zvp_palette_ctx_t *ctx,
                                  uint64_t now_ms,
                                  bool force)
{
    if (!ctx || !ctx->dirty) return false;
    if (force) return true;
    if (now_ms < ctx->last_apply_ms) return true;
    return (now_ms - ctx->last_apply_ms) >= (uint64_t)ZVP_PALETTE_LIVE_THROTTLE_MS;
}

void zvp_palette_mark_applied(zvp_palette_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx) return;
    ctx->dirty = false;
    ctx->force_sync = false;
    ctx->last_apply_ms = now_ms;
}

void zvp_palette_fill_stock_packet(zvp_lut_slot_packet_t *out_pkt)
{
    zvp_lut_fill_stock_packet(out_pkt);
}

static void apply_tone_to_ec96(uint32_t y96[96], double gamma_exp, double contrast_boost)
{
    uint32_t prev_g = 0u;
    for (int i = 0; i < 96; i++) {
        double u = pal_clamp((double)y96[i] / 65500.0, 0.0, 1.0);
        double v = zvp_cal_pow(u, gamma_exp);
        double s_curve = v * v * (3.0 - 2.0 * v);
        if (contrast_boost >= 0.0) {
            v = pal_clamp(v + (s_curve - v) * contrast_boost * 1.4, 0.0, 1.0);
        } else {
            /* 负对比度叠加 4v(1-v) 端区保护包络：锚定黑/白点不漂移起雾 */
            double env = 4.0 * v * (1.0 - v);
            v = pal_clamp(v + (s_curve - v) * env * contrast_boost * 1.4, 0.0, 1.0);
        }

        int32_t q = pal_round_i32(v * 65500.0);
        if (q < 0) q = 0;
        if (q > 65500) q = 65500;
        if (i > 0 && (uint32_t)q < prev_g) {
            q = (int32_t)prev_g;
        }
        y96[i] = (uint32_t)q;
        prev_g = (uint32_t)q;
    }
}

void zvp_palette_compose_packet(const zvp_palette_ctx_t *ctx,
                                const zvp_lut_slot_packet_t *base_pkt,
                                zvp_lut_slot_packet_t *out_pkt)
{
    if (!out_pkt) return;

    if (base_pkt) {
        memcpy(out_pkt, base_pkt, sizeof(*out_pkt));
    } else {
        zvp_lut_fill_stock_packet(out_pkt);
    }

    if (!ctx || zvp_palette_is_neutral(ctx)) {
        return;
    }

    double nx_s = (double)zvp_palette_clamp_coord(ctx->style_x10) / 90.0;
    double ny_s = (double)zvp_palette_clamp_coord(ctx->style_y10) / 90.0;
    double nx_w = (double)zvp_palette_clamp_coord(ctx->wb_x10) / 90.0;
    double ny_w = (double)zvp_palette_clamp_coord(ctx->wb_y10) / 90.0;

    /* 1) 叠加“调色盘”浓郁度与冷暖偏置 + “白平衡” A-B / G-M 双轴增益 */
    double sat = 1.0 + nx_s * 0.34;
    if (sat < 0.15) sat = 0.15;

    double wR = (1.0 + nx_s * 0.13) * (1.0 + nx_w * 0.18 - ny_w * 0.07);
    double wG = 1.0 * (1.0 + ny_w * 0.15);
    double wB = (1.0 - nx_s * 0.13) * (1.0 - nx_w * 0.18 - ny_w * 0.07);

    double luma = 0.299 * wR + 0.587 * wG + 0.114 * wB;
    if (luma > 0.01) {
        wR /= luma;
        wG /= luma;
        wB /= luma;
    }

    const double lr = 0.299;
    const double lg = 0.587;
    const double lb = 0.114;
    double inv_s = 1.0 - sat;
    double pal_m[3][3] = {
        { wR * (inv_s * lr + sat), wR * (inv_s * lg),       wR * (inv_s * lb) },
        { wG * (inv_s * lr),       wG * (inv_s * lg + sat), wG * (inv_s * lb) },
        { wB * (inv_s * lr),       wB * (inv_s * lg),       wB * (inv_s * lb + sat) }
    };

    /* 2) 通过 T_mat 共轭映射至硬件原生 CC_3x3Matrix 空间后再左乘 photo 与 live 基底矩阵 */
    zvp_lut_conjugate_srgb_left_mul_q10(pal_m, out_pkt->photo_matrix);
    zvp_lut_conjugate_srgb_left_mul_q10(pal_m, out_pkt->live_matrix);
    out_pkt->ch_mask |= ZVP_COLOR_CH_MATRIX;

    /* 3) 叠加“调色盘” Y 轴 Tone（明暗与对比）到 16-bit sub0/sub1 ec_gamma 上 */
    if (ctx->style_y10 != 0) {
        double gamma_exp = pal_clamp(zvp_cal_pow(2.0, -(ny_s * 0.30)), 0.45, 2.10);
        double contrast_boost = (-ny_s) * 0.22;
        apply_tone_to_ec96(out_pkt->ec_sub0_y96, gamma_exp, contrast_boost);
        apply_tone_to_ec96(out_pkt->ec_sub1_y96, gamma_exp, contrast_boost);
        out_pkt->ch_mask |= ZVP_COLOR_CH_GAMMA96;
    }
}
