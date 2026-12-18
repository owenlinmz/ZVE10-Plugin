#include "zvp_ui_internal.h"

/* ============================================================================
 * 右上角合并状态浮窗（极简无边框，按需重绘）
 *
 * 把外接供电与温度合并为一条右侧对齐的单行文字，取消方框背景与边框，
 * 取消“机身/电池”等文字标签，用颜色区分两路温度：
 *   [98%] [快充] | [31.6°] [36.7°]
 *   - 电量%：白（≤30% 琥珀，≤15% 红）
 *   - 充电状态短词：掉电红 / 稳定灰 / 慢充琥珀 / 快充绿
 *   - 机身温度：白（≥50.0°C 琥珀，≥60.0°C 红）
 *   - 电池温度：绿（≥45.0°C 琥珀，≥55.0°C 红）
 * 无底色时用 4 向 1px 黑色文字副本描边保证在画面上的可读性。
 * 仅文本/颜色/位置/显隐变化时置 redraw_pending，由主循环按需渲染。
 * ========================================================================== */
#define ZVP_OV_WIN_W      264
#define ZVP_OV_WIN_H      30
#define ZVP_OV_WIN_Y      42
#define ZVP_OV_WIN_RIGHT  628   /* 原厂右上角电池图标右缘（458 + 170） */
#define ZVP_OV_WIN_X      (ZVP_OV_WIN_RIGHT - ZVP_OV_WIN_W)
#define ZVP_OV_TEXT_Y     5
#define ZVP_OV_PAD_R      2

enum {
    OV_PCT = 0,
    OV_CHG,
    OV_SEP,
    OV_BOX,
    OV_BATT,
    OV_ITEM_CNT
};

typedef struct {
    lv_obj_t *lbl;
    lv_obj_t *sh[4];
    int32_t   last_x;
    int32_t   w;
    uint32_t  col_rgb;
    bool      vis;
    bool      shown_flag;
} ov_item_t;

typedef struct {
    lv_obj_t *win;
    ov_item_t it[OV_ITEM_CNT];
    bool      shown;
    bool      pending;
} ov_state_t;

static ov_state_t s_ov;

static const int32_t k_sh_dx[4] = { -1, 1, 0, 0 };
static const int32_t k_sh_dy[4] = { 0, 0, -1, 1 };

static uint32_t ov_rgb(lv_color_t c)
{
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | (uint32_t)c.blue;
}

static lv_obj_t *ov_make_lbl(lv_obj_t *parent, lv_color_t col)
{
    lv_obj_t *l = zvp_ui_make_label(parent, "", &zvp_font_zh18, col);
    lv_obj_set_pos(l, 0, ZVP_OV_TEXT_Y);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

static void ov_item_build(ov_item_t *it, lv_obj_t *parent, lv_color_t col)
{
    memset(it, 0, sizeof(*it));
    it->last_x = -9999;
    /* 4 向黑色描边副本先建（在下层），主文字后建（在上层） */
    for (int k = 0; k < 4; ++k) {
        it->sh[k] = ov_make_lbl(parent, ZVP_COLOR_BG_BLACK);
    }
    it->lbl = ov_make_lbl(parent, col);
    it->col_rgb = ov_rgb(col);
}

void zvp_ui_overlay_status_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_ov, 0, sizeof(s_ov));

    s_ov.win = lv_obj_create(scr);
    lv_obj_set_pos(s_ov.win, ZVP_OV_WIN_X, ZVP_OV_WIN_Y);
    lv_obj_set_size(s_ov.win, ZVP_OV_WIN_W, ZVP_OV_WIN_H);
    lv_obj_set_style_bg_opa(s_ov.win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ov.win, 0, 0);
    lv_obj_set_style_outline_width(s_ov.win, 0, 0);
    lv_obj_set_style_outline_opa(s_ov.win, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_ov.win, 0, 0);
    lv_obj_set_style_radius(s_ov.win, 0, 0);
    lv_obj_set_style_pad_all(s_ov.win, 0, 0);
    lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);

    ov_item_build(&s_ov.it[OV_PCT], s_ov.win, ZVP_COLOR_WHITE);
    ov_item_build(&s_ov.it[OV_CHG], s_ov.win, ZVP_COLOR_TEXT_SUB);
    ov_item_build(&s_ov.it[OV_SEP], s_ov.win, ZVP_COLOR_TEXT_DIS);
    ov_item_build(&s_ov.it[OV_BOX], s_ov.win, ZVP_COLOR_WHITE);
    ov_item_build(&s_ov.it[OV_BATT], s_ov.win, ZVP_COLOR_EDIT_GREEN);
}

static void ov_set_text(ov_item_t *it, const char *txt)
{
    if (!it->lbl || !txt) {
        return;
    }
    const char *cur = lv_label_get_text(it->lbl);
    if (cur && strcmp(cur, txt) == 0) {
        return;
    }
    lv_label_set_text(it->lbl, txt);
    for (int k = 0; k < 4; ++k) {
        if (it->sh[k]) {
            lv_label_set_text(it->sh[k], txt);
        }
    }
    s_ov.pending = true;
}

static void ov_set_color(ov_item_t *it, lv_color_t col)
{
    if (!it->lbl) {
        return;
    }
    uint32_t rgb = ov_rgb(col);
    if (it->col_rgb == rgb) {
        return;
    }
    it->col_rgb = rgb;
    lv_obj_set_style_text_color(it->lbl, col, 0);
    s_ov.pending = true;
}

static void ov_set_vis(ov_item_t *it, bool vis)
{
    it->vis = vis;
    if (it->shown_flag == vis) {
        return;
    }
    it->shown_flag = vis;
    if (vis) {
        lv_obj_clear_flag(it->lbl, LV_OBJ_FLAG_HIDDEN);
        for (int k = 0; k < 4; ++k) {
            lv_obj_clear_flag(it->sh[k], LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(it->lbl, LV_OBJ_FLAG_HIDDEN);
        for (int k = 0; k < 4; ++k) {
            lv_obj_add_flag(it->sh[k], LV_OBJ_FLAG_HIDDEN);
        }
    }
    s_ov.pending = true;
}

static int32_t ov_gap(int left, int right)
{
    if (left == OV_PCT && right == OV_CHG) {
        return 5;
    }
    if (right == OV_SEP || left == OV_SEP) {
        return 8;
    }
    if (left == OV_BOX && right == OV_BATT) {
        return 6;
    }
    return 5;
}

/* 从右向左对齐到原厂电池位右缘；只做增量摆放，位置不变不触碰对象 */
static void ov_relayout(void)
{
    static const int k_order[OV_ITEM_CNT] = { OV_PCT, OV_CHG, OV_SEP, OV_BOX, OV_BATT };
    int seq[OV_ITEM_CNT];
    int n = 0;
    int32_t total = 0;

    for (int i = 0; i < OV_ITEM_CNT; ++i) {
        ov_item_t *it = &s_ov.it[k_order[i]];
        if (!it->vis) {
            it->w = 0;
            continue;
        }
        const char *t = lv_label_get_text(it->lbl);
        it->w = t ? lv_text_get_width(t, (uint32_t)strlen(t), &zvp_font_zh18, 0) : 0;
        seq[n++] = k_order[i];
    }
    for (int i = 0; i < n; ++i) {
        total += s_ov.it[seq[i]].w;
        if (i + 1 < n) {
            total += ov_gap(seq[i], seq[i + 1]);
        }
    }

    int32_t x = ZVP_OV_WIN_W - ZVP_OV_PAD_R - total;
    if (x < 0) {
        x = 0;
    }
    for (int i = 0; i < n; ++i) {
        ov_item_t *it = &s_ov.it[seq[i]];
        if (it->last_x != x) {
            it->last_x = x;
            lv_obj_set_pos(it->lbl, x, ZVP_OV_TEXT_Y);
            for (int k = 0; k < 4; ++k) {
                lv_obj_set_pos(it->sh[k], x + k_sh_dx[k], ZVP_OV_TEXT_Y + k_sh_dy[k]);
            }
            s_ov.pending = true;
        }
        x += it->w;
        if (i + 1 < n) {
            x += ov_gap(seq[i], seq[i + 1]);
        }
    }
}

static void ov_fmt_temp(char *dst, size_t cap, int c10)
{
    if (c10 < 0) {
        if (cap > 0u) {
            dst[0] = '\0';
        }
        return;
    }
    int whole = c10 / 10;
    int frac = c10 % 10;
    if (frac < 0) {
        frac = -frac;
    }
    snprintf(dst, cap, "%d.%d°", whole, frac);
}

void zvp_ui_overlay_status_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_ov.win || !rt) {
        return;
    }

    /* 供电段：电量% + 充电状态短词 */
    bool batt_on = rt->battery_external_power && rt->battery_percent >= 0;
    int pct = rt->battery_percent;
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    bool pct_vis = batt_on;
    ov_set_vis(&s_ov.it[OV_PCT], pct_vis);
    if (pct_vis) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", pct);
        ov_set_text(&s_ov.it[OV_PCT], buf);
        ov_set_color(&s_ov.it[OV_PCT],
                     (pct <= 15) ? ZVP_COLOR_DANGER_RED
                     : (pct <= 30) ? ZVP_COLOR_FOCUS_AMBER
                                   : ZVP_COLOR_WHITE);
    }

    static const char *const k_chg_text[5] = {
        "",
        ZVP_TR("掉电", "DRN", "XUONG", "放電", "แบตตก"),
        ZVP_TR("稳定", "HOLD", "GIU", "維持", "คงที่"),
        ZVP_TR("慢充", "SLOW", "CHAM", "低速充電", "ช้า"),
        ZVP_TR("快充", "FAST", "NHANH", "高速充電", "เร็ว"),
    };
    int chg = rt->battery_charge_state;
    if (chg < 0 || chg > 4) {
        chg = 0;
    }
    bool chg_vis = batt_on && chg >= 1;
    ov_set_vis(&s_ov.it[OV_CHG], chg_vis);
    if (chg_vis) {
        ov_set_text(&s_ov.it[OV_CHG], k_chg_text[chg]);
        ov_set_color(&s_ov.it[OV_CHG],
                     (chg == 1) ? ZVP_COLOR_DANGER_RED
                     : (chg == 4) ? ZVP_COLOR_EDIT_GREEN
                     : (chg == 3) ? ZVP_COLOR_FOCUS_AMBER
                                  : ZVP_COLOR_TEXT_SUB);
    }

    /* 温度段：仅两个数值，白=机身 / 绿=电池 */
    bool temp_on = rt->temp_display_enabled && rt->temp_valid;
    bool box_vis = temp_on && rt->temp_box_c10 >= 0;
    bool batt_vis = temp_on && rt->temp_batt_c10 >= 0;

    ov_set_vis(&s_ov.it[OV_BOX], box_vis);
    if (box_vis) {
        char buf[16];
        ov_fmt_temp(buf, sizeof(buf), rt->temp_box_c10);
        ov_set_text(&s_ov.it[OV_BOX], buf);
        ov_set_color(&s_ov.it[OV_BOX],
                     (rt->temp_box_c10 >= 600) ? ZVP_COLOR_DANGER_RED
                     : (rt->temp_box_c10 >= 500) ? ZVP_COLOR_FOCUS_AMBER
                                                 : ZVP_COLOR_WHITE);
    }
    ov_set_vis(&s_ov.it[OV_BATT], batt_vis);
    if (batt_vis) {
        char buf[16];
        ov_fmt_temp(buf, sizeof(buf), rt->temp_batt_c10);
        ov_set_text(&s_ov.it[OV_BATT], buf);
        ov_set_color(&s_ov.it[OV_BATT],
                     (rt->temp_batt_c10 >= 550) ? ZVP_COLOR_DANGER_RED
                     : (rt->temp_batt_c10 >= 450) ? ZVP_COLOR_FOCUS_AMBER
                                                  : ZVP_COLOR_EDIT_GREEN);
    }

    /* 供电与温度同时存在时用暗灰竖线分隔 */
    bool sep_vis = (pct_vis || chg_vis) && (box_vis || batt_vis);
    ov_set_vis(&s_ov.it[OV_SEP], sep_vis);
    if (sep_vis) {
        ov_set_text(&s_ov.it[OV_SEP], "|");
    }

    ov_relayout();
}

void zvp_ui_overlay_status_sync(zvp_ui_t *ui, bool show, const zvp_runtime_t *rt)
{
    if (!s_ov.win) {
        return;
    }
    if (show) {
        if (!s_ov.shown) {
            s_ov.shown = true;
            lv_obj_clear_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
            s_ov.pending = true;
        }
        zvp_ui_overlay_status_refresh(ui, rt);
    } else if (s_ov.shown) {
        s_ov.shown = false;
        lv_obj_add_flag(s_ov.win, LV_OBJ_FLAG_HIDDEN);
        s_ov.pending = true;
    }
}

bool zvp_ui_overlay_status_redraw_pending(void)
{
    return s_ov.pending;
}

void zvp_ui_overlay_status_redraw_clear(void)
{
    s_ov.pending = false;
}
