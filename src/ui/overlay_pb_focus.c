#include "zvp_ui_internal.h"

/* 回放对焦框：仅一个描边矩形 + 中心点，尽量少遮挡回放画面。
 * 数据由 zvp_pb_focus 模块从 JPEG MakerNote(0x2027/0x2037) 解析后给出。 */

static lv_obj_t *s_pbf_box;
static lv_obj_t *s_pbf_dot;

void zvp_ui_overlay_pb_focus_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    if (!scr || s_pbf_box) {
        return;
    }
    /* 只建对焦框时不会走 zvp_ui_build，这里必须自行把根屏设为全透明，
     * 否则 LVGL 默认主题的白色背景会盖住回放画面。 */
    lv_obj_set_style_bg_opa(scr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_pbf_box = lv_obj_create(scr);
    lv_obj_remove_style_all(s_pbf_box);
    lv_obj_set_size(s_pbf_box, 48, 36);
    lv_obj_set_pos(s_pbf_box, 0, 0);
    lv_obj_set_style_border_width(s_pbf_box, 2, 0);
    lv_obj_set_style_border_color(s_pbf_box, lv_color_hex(0xFFD24A), 0);
    lv_obj_set_style_border_opa(s_pbf_box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s_pbf_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_pbf_box, 0, 0);
    lv_obj_set_style_pad_all(s_pbf_box, 0, 0);
    lv_obj_clear_flag(s_pbf_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_pbf_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pbf_box, LV_OBJ_FLAG_HIDDEN);

    s_pbf_dot = lv_obj_create(s_pbf_box);
    lv_obj_remove_style_all(s_pbf_dot);
    lv_obj_set_size(s_pbf_dot, 6, 6);
    lv_obj_center(s_pbf_dot);
    lv_obj_set_style_bg_color(s_pbf_dot, lv_color_hex(0xFFD24A), 0);
    lv_obj_set_style_bg_opa(s_pbf_dot, LV_OPA_70, 0);
    lv_obj_set_style_radius(s_pbf_dot, 0, 0);
    lv_obj_clear_flag(s_pbf_dot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_pbf_dot, LV_OBJ_FLAG_SCROLLABLE);
}

void zvp_ui_overlay_pb_focus_sync(zvp_ui_t *ui, bool show, int x, int y, int w, int h)
{
    (void)ui;
    if (!s_pbf_box) {
        return;
    }
    if (!show || w <= 0 || h <= 0) {
        lv_obj_add_flag(s_pbf_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    /* 先清样式再定位：lv_obj_remove_style_all 会清掉尺寸，顺序不能反 */
    lv_obj_set_pos(s_pbf_box, x, y);
    lv_obj_set_size(s_pbf_box, w, h);
    lv_obj_clear_flag(s_pbf_box, LV_OBJ_FLAG_HIDDEN);
}
