#include "zvp_ui_internal.h"
#if ZVP_FEAT_NATIVE_TOUCH
#include "zvp_menu_touch.h"
#endif

typedef enum {
    ZVP_CTRL_SUB_HOME = 0,
#if ZVP_FEAT_ZOOM_LEVER
    ZVP_CTRL_SUB_PICKER,
#endif
} zvp_ctrl_sub_t;

typedef enum {
    ZVP_CTRL_ROW_ZOOM_W = 0,
    ZVP_CTRL_ROW_ZOOM_T,
    ZVP_CTRL_ROW_C1,
    ZVP_CTRL_ROW_FN_LONG,
    ZVP_CTRL_ROW_DIAL_DIR,
    ZVP_CTRL_ROW_DIAL_CENTER,
    ZVP_CTRL_ROW_SKIP_SQ,
} zvp_ctrl_row_kind_t;

typedef struct zvp_ctrl_ui_ctx {
    zvp_ctrl_sub_t submode;
    lv_obj_t      *home_box;

    /* 动态行列表（按启用的模块收口：LITE 下显示 C1 按键唤醒 + 模式键跳过 S&Q） */
    lv_obj_t           *row_btns[7];
    lv_obj_t           *row_vals[7];
    zvp_ctrl_row_kind_t row_kinds[7];
    int                 row_cnt;

    /* 动态底排开关卡列表（最多 3 卡：左滑滤镜 / 右滑姿势 / 原厂触控） */
    lv_obj_t *bot_cards[3];
    int       bot_cnt;

#if ZVP_FEAT_LUT
    lv_obj_t *card_edge;
    lv_obj_t *badge_edge;
    lv_obj_t *lbl_edge_badge;
#endif
#if ZVP_FEAT_POSE_GUIDE
    lv_obj_t *card_pose_edge;
    lv_obj_t *badge_pose_edge;
    lv_obj_t *lbl_pose_edge_badge;
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    lv_obj_t *card_mtouch;
    lv_obj_t *badge_mtouch;
    lv_obj_t *lbl_mtouch_badge;
    lv_obj_t *lbl_mtouch_desc;
#endif

#if ZVP_FEAT_ZOOM_LEVER
    /* 统一动作选择器二级子页 */
    lv_obj_t *sub_picker;
    lv_obj_t *btn_pk_back;
    lv_obj_t *lbl_pk_title;
    lv_obj_t *lbl_pk_info;
    lv_obj_t *pk_btns[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order[ZVP_ZOOM_FUNC_COUNT];
    uint8_t   pk_order_cnt;
    uint8_t   pk_target; /* 0: W 端, 1: T 端 */
#endif
} zvp_ctrl_ui_ctx_t;

static zvp_ctrl_ui_ctx_t s_ctrl;

#if ZVP_FEAT_ZOOM_LEVER
static bool zoom_func_visible(zvp_zoom_func_t func)
{
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) {
        return false;
    }
#endif
#if !ZVP_FEAT_LUT
    if (func == ZVP_ZOOM_FUNC_LUT_DRAWER) {
        return false;
    }
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (func == ZVP_ZOOM_FUNC_POSE_GUIDE) {
        return false;
    }
#endif
    /* 已删除的「虚拟C2 / 虚拟C3」槽位在 ZV-E10 上不存在，不可选 */
    return zvp_zoom_func_selectable(func);
}

static const char *zoom_func_ui_label(zvp_zoom_func_t func)
{
    return zvp_zoom_func_label(func, ZVP_TR(ZVP_LABEL_ZH, ZVP_LABEL_EN, ZVP_LABEL_VI, ZVP_LABEL_JA, ZVP_LABEL_TH));
}

static void toggle_dial_option(zvp_runtime_t *rt, int which);

static void ctrl_enter_picker(zvp_ui_t *ui, uint8_t target)
{
    s_ctrl.submode = ZVP_CTRL_SUB_PICKER;
    s_ctrl.pk_target = target;
    if (s_ctrl.home_box) lv_obj_add_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.sub_picker) lv_obj_clear_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);

    if (s_ctrl.lbl_pk_title) {
        zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_title,
                                    (target == 0u)
                                        ? ZVP_TR("变焦拨杆 W 端", "Zoom Lever W", "Cần zoom W", "ズームレバー W側", "ก้านซูมฝั่ง W")
                                        : ZVP_TR("变焦拨杆 T 端", "Zoom Lever T", "Cần zoom T", "ズームレバー T側", "ก้านซูมฝั่ง T"));
    }

    zvp_ui_shell_set_submode(ui, true);
    zvp_ui_refresh(ui);

    zvp_runtime_t *rt = zvp_runtime_get();
    zvp_zoom_func_t cur_f = ZVP_ZOOM_FUNC_STOCK;
    if (rt) {
        cur_f = (target == 0u) ? rt->input.zoom_w_func : rt->input.zoom_t_func;
    }
    uint32_t fidx = zoom_func_visible(cur_f) ? (uint32_t)cur_f : 0u;
    if (s_ctrl.pk_btns[fidx]) {
        zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[fidx]);
    } else if (s_ctrl.btn_pk_back) {
        zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
    }
}

static void ctrl_exit_picker(zvp_ui_t *ui)
{
    uint8_t tgt = s_ctrl.pk_target;
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
    if (s_ctrl.sub_picker) lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);
    if (s_ctrl.home_box) lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_HIDDEN);
    zvp_ui_shell_set_submode(ui, false);
    zvp_ui_refresh(ui);
    zvp_ctrl_row_kind_t want = (tgt == 0u) ? ZVP_CTRL_ROW_ZOOM_W : ZVP_CTRL_ROW_ZOOM_T;
    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        if (s_ctrl.row_kinds[i] == want) {
            zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i]);
            return;
        }
    }
    if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[0]);
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

static void trigger_c1_mode_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_c1_mode_t next = (rt->input.c1_mode == ZVP_C1_MODE_LONG_PRESS)
                             ? ZVP_C1_MODE_SHORT_EXCLUSIVE
                             : ZVP_C1_MODE_LONG_PRESS;
    zvp_input_set_c1_mode(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui c1_mode(%s) -> %d", src ? src : "?", (int)next);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_skip_sq_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.skip_sq_enabled;
    zvp_input_set_skip_sq_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui skip_sq(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}

#if ZVP_FEAT_PALETTE
static void trigger_fn_long_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.fn_long_enabled;
    zvp_input_set_fn_long_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui fn_long(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_LUT
static void trigger_edge_swipe_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.edge_swipe_enabled;
    zvp_input_set_edge_swipe_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui edge_swipe(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_POSE_GUIDE
static void trigger_pose_edge_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->input.pose_edge_swipe_enabled;
    zvp_input_set_pose_edge_swipe_enabled(&rt->input, next);
    zvp_runtime_save_prefs();
    zvp_logf("ui pose_edge_swipe(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_NATIVE_TOUCH
static void trigger_native_touch_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    bool next = !rt->native_menu_touch_enabled;
    rt->native_menu_touch_enabled = next;
    if (next) {
        zvp_menu_touch_stats_t st;
        zvp_menu_touch_get_stats(&st);
        if (!st.hooks_installed) {
            zvp_menu_touch_ops_t mops;
            if (zvp_bridge_init_menu_touch_ops(&mops) == 0) {
                (void)zvp_menu_touch_init(&mops);
            }
        }
    }
    zvp_menu_touch_set_enabled(next);
    zvp_runtime_save_prefs();
    zvp_logf("ui native_touch(%s) -> %d", src ? src : "?", next ? 1 : 0);
    zvp_ui_refresh(&rt->ui);
}
#endif

#if ZVP_FEAT_ZOOM_LEVER
static void toggle_dial_option(zvp_runtime_t *rt, int which)
{
    if (!rt) return;
    if (which == 0) {
        rt->input.dial_reverse = !rt->input.dial_reverse;
    } else if (rt->input.dial_center_enabled || zvp_bridge_center_replay_available()) {
        rt->input.dial_center_enabled = !rt->input.dial_center_enabled;
    } else {
        return;
    }
    zvp_runtime_save_prefs();
    zvp_ui_refresh(&rt->ui);
}
#endif

static void trigger_row_kind(zvp_ui_t *ui, zvp_runtime_t *rt, zvp_ctrl_row_kind_t kind, const char *src)
{
    (void)ui;
    if (!rt) return;
    switch (kind) {
#if ZVP_FEAT_ZOOM_LEVER
    case ZVP_CTRL_ROW_ZOOM_W:
        ctrl_enter_picker(ui, 0u);
        break;
    case ZVP_CTRL_ROW_ZOOM_T:
        ctrl_enter_picker(ui, 1u);
        break;
    case ZVP_CTRL_ROW_DIAL_DIR:
        toggle_dial_option(rt, 0);
        break;
    case ZVP_CTRL_ROW_DIAL_CENTER:
        toggle_dial_option(rt, 1);
        break;
#endif
    case ZVP_CTRL_ROW_C1:
        trigger_c1_mode_toggle(rt, src);
        break;
    case ZVP_CTRL_ROW_SKIP_SQ:
        trigger_skip_sq_toggle(rt, src);
        break;
#if ZVP_FEAT_PALETTE
    case ZVP_CTRL_ROW_FN_LONG:
        trigger_fn_long_toggle(rt, src);
        break;
#endif
    default:
        break;
    }
}

static void on_ctrl_row_clicked(lv_event_t *e)
{
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || idx < 0 || idx >= s_ctrl.row_cnt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.row_btns[idx]);
    trigger_row_kind(&rt->ui, rt, s_ctrl.row_kinds[idx], "touch");
}

#if ZVP_FEAT_LUT
static void on_edge_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_edge);
    trigger_edge_swipe_toggle(rt, "touch");
}
#endif

#if ZVP_FEAT_POSE_GUIDE
static void on_pose_edge_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_pose_edge);
    trigger_pose_edge_toggle(rt, "touch");
}
#endif

#if ZVP_FEAT_NATIVE_TOUCH
static void on_mtouch_card_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_ctrl.card_mtouch);
    trigger_native_touch_toggle(rt, "touch");
}
#endif

#if ZVP_FEAT_ZOOM_LEVER
static void on_pk_back_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) ctrl_exit_picker(&rt->ui);
}

static void select_pk_item(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t fidx)
{
    if (!rt || fidx >= ZVP_ZOOM_FUNC_COUNT) return;
    /* 允许 W / T 两端独立选择任意功能（含仅单端绑定虚拟模式拨盘） */
    zvp_input_select_zoom_func(&rt->input, s_ctrl.pk_target == 0u, (zvp_zoom_func_t)fidx);
    (void)zvp_runtime_sync_zoom_backup();
    zvp_runtime_save_prefs();
    zvp_logf("ui zoom_remap -> w=%d t=%d", (int)rt->input.zoom_w_func, (int)rt->input.zoom_t_func);
    ctrl_exit_picker(ui);
}

static void on_pk_item_clicked(lv_event_t *e)
{
    uint32_t fidx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt) select_pk_item(&rt->ui, rt, fidx);
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

static void add_ctrl_row(zvp_ctrl_row_kind_t kind, const char *title,
                         int32_t y, int32_t h, int32_t txt_y)
{
    int idx = s_ctrl.row_cnt;
    if (idx >= 7) return;

    lv_obj_t *r = lv_button_create(s_ctrl.home_box);
    lv_obj_set_pos(r, 16, y);
    lv_obj_set_size(r, 608, h);
    zvp_ui_style_m1_row(r);
    lv_obj_add_event_cb(r, on_ctrl_row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    lv_obj_t *lt = zvp_ui_make_label(r, title, &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_set_pos(lt, 16, txt_y);

    lv_obj_t *lv = zvp_ui_make_label(r, "", &zvp_font_zh20, ZVP_COLOR_FOCUS_AMBER);
    lv_obj_set_pos(lv, 240, txt_y);
    lv_obj_set_width(lv, 350);
    lv_obj_set_style_text_align(lv, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(lv, LV_LABEL_LONG_CLIP);

    s_ctrl.row_btns[idx] = r;
    s_ctrl.row_vals[idx] = lv;
    s_ctrl.row_kinds[idx] = kind;
    s_ctrl.row_cnt++;
}

static void control_build(zvp_ui_t *ui, lv_obj_t *page)
{
    (void)ui;
    memset(&s_ctrl, 0, sizeof(s_ctrl));
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;

    /* 1. 主页 */
    s_ctrl.home_box = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.home_box, 0, 0);
    lv_obj_set_size(s_ctrl.home_box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.home_box, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.home_box, 0, 0);
    lv_obj_clear_flag(s_ctrl.home_box, LV_OBJ_FLAG_SCROLLABLE);

    const int expected_rows = (ZVP_FEAT_ZOOM_LEVER ? 4 : 0) + 2 + (ZVP_FEAT_PALETTE ? 1 : 0);
    const int expected_bots = (ZVP_FEAT_LUT ? 1 : 0) +
                              (ZVP_FEAT_POSE_GUIDE ? 1 : 0) +
                              (ZVP_FEAT_NATIVE_TOUCH ? 1 : 0);
    const bool dense   = (expected_rows >= 7);
    const bool compact = (expected_rows >= 5);
    const int32_t row_y0   = compact ? 4 : 12;
    const int32_t row_h    = dense ? 35 : (compact ? 40 : 60);
    const int32_t row_step = dense ? 38 : (compact ? 44 : 70);
    const int32_t row_ty   = (row_h - 24) / 2;

#if ZVP_FEAT_ZOOM_LEVER
    add_ctrl_row(ZVP_CTRL_ROW_ZOOM_W, ZVP_TR("变焦拨杆 W 端", "Zoom Lever W", "Cần zoom W", "ズームレバー W側", "ก้านซูมฝั่ง W"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
    add_ctrl_row(ZVP_CTRL_ROW_ZOOM_T, ZVP_TR("变焦拨杆 T 端", "Zoom Lever T", "Cần zoom T", "ズームレバー T側", "ก้านซูมฝั่ง T"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
    add_ctrl_row(ZVP_CTRL_ROW_C1, ZVP_TR("C1 按键唤醒", "C1 Hotkey", "Phím C1", "C1 キー起動", "ปุ่มลัด C1"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#if ZVP_FEAT_PALETTE
    add_ctrl_row(ZVP_CTRL_ROW_FN_LONG, ZVP_TR("Fn 键长按", "Fn Long Press", "Giữ Fn", "Fn キー長押し", "กด Fn ค้าง"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
#if ZVP_FEAT_ZOOM_LEVER
    add_ctrl_row(ZVP_CTRL_ROW_DIAL_DIR, ZVP_TR("拨盘转向", "Dial Direction", "Chiều xoay", "ダイヤル回転方向", "ทิศทางวงแหวน"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
    add_ctrl_row(ZVP_CTRL_ROW_DIAL_CENTER, ZVP_TR("长按中央键", "Hold Center", "Giữ nút giữa", "中央ボタン長押し", "กดปุ่มกลางค้าง"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);
#endif
    add_ctrl_row(ZVP_CTRL_ROW_SKIP_SQ, ZVP_TR("模式键跳过 S&Q", "Skip S&Q Mode", "Bỏ qua S&Q", "モード切替でS&Qスキップ", "ข้ามโหมด S&Q"),
                 row_y0 + s_ctrl.row_cnt * row_step, row_h, row_ty);

    const int32_t bot_w = (expected_bots == 3) ? 196 : ((expected_bots == 2) ? 299 : 608);
    const int32_t bot_y = dense ? 272 : (compact ? 268 : (row_y0 + s_ctrl.row_cnt * row_step + 8));
    const int32_t bot_h = dense ? 94 : (compact ? 96 : 168);
    const int32_t bot_badge_y = dense ? 38 : (compact ? 40 : 60);
    const int32_t bot_sub_y = dense ? 66 : (compact ? 68 : 118);
    int bot_col = 0;
    (void)bot_w;
    (void)bot_y;
    (void)bot_h;
    (void)bot_badge_y;
    (void)bot_sub_y;
    (void)bot_col;

#if ZVP_FEAT_LUT
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_edge, on_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_ed = zvp_ui_make_label(s_ctrl.card_edge,
                                            ZVP_TR("左滑滤镜抽屉", "Left Swipe LUT", "Vuốt trái LUT", "左スワイプでフィルタ", "ปัดซ้ายเปิดฟิลเตอร์"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_ed, 12, compact ? 8 : 16);
        lv_obj_set_width(lt_ed, bot_w - 20);
        lv_label_set_long_mode(lt_ed, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_edge = zvp_ui_make_m1_badge(s_ctrl.card_edge, &s_ctrl.lbl_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_edge, 12, bot_badge_y);
        lv_obj_t *ed_sub = zvp_ui_make_label(s_ctrl.card_edge,
                                             ZVP_TR("左缘内滑呼出滤镜", "Swipe from left", "Vuốt từ trái", "左端から内へスワイプ", "ปัดจากขอบซ้าย"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(ed_sub, 12, bot_sub_y);
        lv_obj_set_width(ed_sub, bot_w - 20);
        lv_label_set_long_mode(ed_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_POSE_GUIDE
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_pose_edge = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_pose_edge, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_pose_edge, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_pose_edge, false);
        lv_obj_add_event_cb(s_ctrl.card_pose_edge, on_pose_edge_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_pe = zvp_ui_make_label(s_ctrl.card_pose_edge,
                                            ZVP_TR("右滑姿势引导", "Right Swipe Pose", "Vuốt phải Dáng", "右スワイプでポーズ", "ปัดขวาเปิดท่าโพส"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_pe, 12, compact ? 8 : 16);
        lv_obj_set_width(lt_pe, bot_w - 20);
        lv_label_set_long_mode(lt_pe, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_pose_edge = zvp_ui_make_m1_badge(s_ctrl.card_pose_edge, &s_ctrl.lbl_pose_edge_badge);
        lv_obj_set_pos(s_ctrl.badge_pose_edge, 12, bot_badge_y);
        lv_obj_t *pe_sub = zvp_ui_make_label(s_ctrl.card_pose_edge,
                                             ZVP_TR("右缘内滑开关姿势", "Swipe from right", "Vuốt từ phải", "右端から内へスワイプ", "ปัดจากขอบขวา"),
                                             &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(pe_sub, 12, bot_sub_y);
        lv_obj_set_width(pe_sub, bot_w - 20);
        lv_label_set_long_mode(pe_sub, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_pose_edge;
        bot_col++;
    }
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    {
        int32_t cx = 16 + bot_col * (bot_w + 10);
        s_ctrl.card_mtouch = lv_button_create(s_ctrl.home_box);
        lv_obj_set_pos(s_ctrl.card_mtouch, cx, bot_y);
        lv_obj_set_size(s_ctrl.card_mtouch, bot_w, bot_h);
        zvp_ui_style_m1_card(s_ctrl.card_mtouch, false);
        lv_obj_add_event_cb(s_ctrl.card_mtouch, on_mtouch_card_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt_mt = zvp_ui_make_label(s_ctrl.card_mtouch,
                                            ZVP_TR("原厂菜单触控", "Menu/Fn Touch", "Chạm Menu gốc", "純正メニュータッチ", "แตะเมนูกล้อง"),
                                            &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lt_mt, 12, compact ? 8 : 16);
        lv_obj_set_width(lt_mt, bot_w - 20);
        lv_label_set_long_mode(lt_mt, LV_LABEL_LONG_CLIP);
        s_ctrl.badge_mtouch = zvp_ui_make_m1_badge(s_ctrl.card_mtouch, &s_ctrl.lbl_mtouch_badge);
        lv_obj_set_pos(s_ctrl.badge_mtouch, 12, bot_badge_y);
        s_ctrl.lbl_mtouch_desc = zvp_ui_make_label(s_ctrl.card_mtouch,
                                                   ZVP_TR("点滑操作原厂菜单", "Touch native menu", "Chạm menu gốc", "純正メニューをタッチ操作", "แตะเมนูเดิมได้"),
                                                   &zvp_font_zh18, ZVP_COLOR_TEXT_DIS);
        lv_obj_set_pos(s_ctrl.lbl_mtouch_desc, 12, bot_sub_y);
        lv_obj_set_width(s_ctrl.lbl_mtouch_desc, bot_w - 20);
        lv_label_set_long_mode(s_ctrl.lbl_mtouch_desc, LV_LABEL_LONG_CLIP);
        s_ctrl.bot_cards[s_ctrl.bot_cnt++] = s_ctrl.card_mtouch;
        bot_col++;
    }
#endif

#if ZVP_FEAT_ZOOM_LEVER
    /* 2. 二级子页：变焦拨杆功能选择器 */
    s_ctrl.sub_picker = lv_obj_create(page);
    lv_obj_set_pos(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_size(s_ctrl.sub_picker, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_border_width(s_ctrl.sub_picker, 0, 0);
    lv_obj_set_style_pad_all(s_ctrl.sub_picker, 0, 0);
    lv_obj_clear_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ctrl.sub_picker, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = zvp_ui_make_m1_subhead(s_ctrl.sub_picker,
                                           ZVP_TR("变焦拨杆功能", "Zoom Lever", "Cần zoom", "ズームレバー割当", "ฟังก์ชันก้านซูม"),
                                           on_pk_back_clicked, NULL,
                                           &s_ctrl.btn_pk_back, &s_ctrl.lbl_pk_info);
    s_ctrl.lbl_pk_title = lv_obj_get_child(hdr, 2);

    lv_obj_t *grid = lv_obj_create(s_ctrl.sub_picker);
    lv_obj_set_pos(grid, 16, 66);
    lv_obj_set_size(grid, 608, 352);
    lv_obj_set_style_bg_opa(grid, 0, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_row(grid, 6, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    zvp_ui_style_scrollbar_3px(grid);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    static const zvp_zoom_func_t k_pk_display_order[] = {
        ZVP_ZOOM_FUNC_STOCK,
        ZVP_ZOOM_FUNC_EXP_FOCUS,
        ZVP_ZOOM_FUNC_WB,
        ZVP_ZOOM_FUNC_AEL,
        ZVP_ZOOM_FUNC_AF_MF,
        ZVP_ZOOM_FUNC_PEAKING,
        ZVP_ZOOM_FUNC_ZEBRA,
        ZVP_ZOOM_FUNC_MODE_DIAL, /* 替换原曝光模式P·A·S·M位置 */
        ZVP_ZOOM_FUNC_DISABLE,
        ZVP_ZOOM_FUNC_SAFETY_SHUTTER,
        ZVP_ZOOM_FUNC_LUT_DRAWER,
        ZVP_ZOOM_FUNC_POSE_GUIDE,
        ZVP_ZOOM_FUNC_ISO,
        ZVP_ZOOM_FUNC_EXP_COMP,
        ZVP_ZOOM_FUNC_METERING,
        ZVP_ZOOM_FUNC_DRIVE_MODE,
        ZVP_ZOOM_FUNC_CREATIVE_STYLE,
        ZVP_ZOOM_FUNC_PICTURE_PROFILE,
        ZVP_ZOOM_FUNC_FOCUS_MODE,
        ZVP_ZOOM_FUNC_FOCUS_AREA,
        ZVP_ZOOM_FUNC_FACE_DETECT,
        ZVP_ZOOM_FUNC_SOFT_SKIN,
        ZVP_ZOOM_FUNC_PORTRAIT_FRAME,
        ZVP_ZOOM_FUNC_LOCK_ON_AF,
    };
    memset(s_ctrl.pk_btns, 0, sizeof(s_ctrl.pk_btns));
    s_ctrl.pk_order_cnt = 0u;
    for (uint32_t k = 0u; k < (uint32_t)(sizeof(k_pk_display_order) / sizeof(k_pk_display_order[0])); ++k) {
        zvp_zoom_func_t fn = k_pk_display_order[k];
        if (!zoom_func_visible(fn)) {
            continue;
        }
        lv_obj_t *zb = lv_button_create(grid);
        lv_obj_set_size(zb, 294, 44);
        zvp_ui_style_m1_row(zb);
        lv_obj_add_event_cb(zb, on_pk_item_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)fn);

        lv_obj_t *zl = zvp_ui_make_label(zb, zoom_func_ui_label(fn),
                                         &zvp_font_zh20, ZVP_COLOR_WHITE);
        lv_obj_align(zl, LV_ALIGN_LEFT_MID, 14, 0);
        s_ctrl.pk_btns[(uint32_t)fn] = zb;
        if (s_ctrl.pk_order_cnt < ZVP_ZOOM_FUNC_COUNT) {
            s_ctrl.pk_order[s_ctrl.pk_order_cnt++] = (uint8_t)fn;
        }
    }
#endif /* ZVP_FEAT_ZOOM_LEVER */
}

static void control_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || s_ctrl.row_cnt <= 0) return;

#if ZVP_FEAT_ZOOM_LEVER
    zvp_zoom_func_t wf = zoom_func_visible(rt->input.zoom_w_func)
                             ? rt->input.zoom_w_func
                             : ZVP_ZOOM_FUNC_STOCK;
    zvp_zoom_func_t tf = zoom_func_visible(rt->input.zoom_t_func)
                             ? rt->input.zoom_t_func
                             : ZVP_ZOOM_FUNC_STOCK;
#endif

    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        lv_obj_t *lv = s_ctrl.row_vals[i];
        switch (s_ctrl.row_kinds[i]) {
#if ZVP_FEAT_ZOOM_LEVER
        case ZVP_CTRL_ROW_ZOOM_W: {
            char wbuf[64];
            snprintf(wbuf, sizeof(wbuf), "%s >", zoom_func_ui_label(wf));
            zvp_ui_set_label_if_changed(lv, wbuf);
            lv_obj_set_style_text_color(lv, (wf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_ZOOM_T: {
            char tbuf[64];
            snprintf(tbuf, sizeof(tbuf), "%s >", zoom_func_ui_label(tf));
            zvp_ui_set_label_if_changed(lv, tbuf);
            lv_obj_set_style_text_color(lv, (tf != ZVP_ZOOM_FUNC_STOCK) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB, 0);
            break;
        }
        case ZVP_CTRL_ROW_DIAL_DIR:
            zvp_ui_set_label_if_changed(lv,
                                        rt->input.dial_reverse
                                            ? ZVP_TR("W 右转 / T 左转", "W right / T left", "W phải / T trái", "W 右 / T 左", "W ขวา / T ซ้าย")
                                            : ZVP_TR("W 左转 / T 右转", "W left / T right", "W trái / T phải", "W 左 / T 右", "W ซ้าย / T ขวา"));
            lv_obj_set_style_text_color(lv, ZVP_COLOR_WHITE, 0);
            break;
        case ZVP_CTRL_ROW_DIAL_CENTER: {
            bool center_supported = zvp_bridge_center_replay_available();
            zvp_ui_set_label_if_changed(lv,
                                        !center_supported
                                            ? ZVP_TR("不可用", "Unavailable", "Không có", "利用不可", "ไม่พร้อมใช้")
                                            : rt->input.dial_center_enabled
                                                  ? zoom_func_ui_label(ZVP_ZOOM_FUNC_MODE_DIAL)
                                                  : ZVP_TR("原厂功能", "Camera default", "Mặc định", "カメラ標準", "ค่าเดิมกล้อง"));
            lv_obj_set_style_text_color(lv,
                                        !center_supported ? ZVP_COLOR_TEXT_SUB
                                                          : rt->input.dial_center_enabled
                                                                ? ZVP_COLOR_FOCUS_AMBER
                                                                : ZVP_COLOR_WHITE,
                                        0);
            break;
        }
#endif
        case ZVP_CTRL_ROW_C1: {
            bool c1_excl = (rt->input.c1_mode == ZVP_C1_MODE_SHORT_EXCLUSIVE);
            zvp_ui_set_label_if_changed(lv,
                                        c1_excl ? ZVP_TR("短按独占开关", "Short Tap", "Nhấn ngắn", "短押し専有", "กดสั้น")
                                                : ZVP_TR("长按 1s 呼出", "Hold 1s", "Giữ 1s", "1秒長押し", "กดค้าง 1 วิ"));
            lv_obj_set_style_text_color(lv, ZVP_COLOR_WHITE, 0);
            break;
        }
        case ZVP_CTRL_ROW_SKIP_SQ:
            zvp_ui_set_label_if_changed(lv,
                                        rt->input.skip_sq_enabled
                                            ? ZVP_TR("已启用 (拍照↔录像)", "Enabled (Still/Movie)", "Bật (Ảnh/Video)", "有効 (静止画↔動画)", "เปิด (ภาพนิ่ง↔วิดีโอ)")
                                            : ZVP_TR("已关闭 (原厂三档)", "Disabled (Stock 3-Way)", "Tắt (Gốc 3 chế độ)", "無効 (純正3モード)", "ปิด (3 โหมดเดิม)"));
            lv_obj_set_style_text_color(lv,
                                        rt->input.skip_sq_enabled ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
            break;
#if ZVP_FEAT_PALETTE
        case ZVP_CTRL_ROW_FN_LONG:
            zvp_ui_set_label_if_changed(lv,
                                        rt->input.fn_long_enabled
                                            ? ZVP_TR("已启用 (长按开调色盘)", "Enabled (Hold=Pad)", "Bật (Giữ=Bảng)", "有効 (長押し=パレット)", "เปิด (ค้าง=พาเลตต์)")
                                            : ZVP_TR("已关闭 (原厂 Fn)", "Disabled (Stock Fn)", "Tắt (Fn gốc)", "無効 (純正 Fn)", "ปิด (Fn เดิม)"));
            lv_obj_set_style_text_color(lv,
                                        rt->input.fn_long_enabled ? ZVP_COLOR_EDIT_GREEN : ZVP_COLOR_TEXT_SUB, 0);
            break;
#endif
        default:
            break;
        }
    }

#if ZVP_FEAT_LUT
    zvp_ui_set_m1_card_active(s_ctrl.card_edge, rt->input.edge_swipe_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_edge, s_ctrl.lbl_edge_badge,
                        rt->input.edge_swipe_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด")
                                                     : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด"),
                        rt->input.edge_swipe_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
#endif

#if ZVP_FEAT_POSE_GUIDE
    zvp_ui_set_m1_card_active(s_ctrl.card_pose_edge, rt->input.pose_edge_swipe_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_pose_edge, s_ctrl.lbl_pose_edge_badge,
                        rt->input.pose_edge_swipe_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด")
                                                          : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด"),
                        rt->input.pose_edge_swipe_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
#endif

#if ZVP_FEAT_NATIVE_TOUCH
    zvp_menu_touch_stats_t mtf;
    zvp_menu_touch_get_stats(&mtf);
    zvp_ui_set_m1_card_active(s_ctrl.card_mtouch, rt->native_menu_touch_enabled);
    zvp_ui_set_m1_badge(s_ctrl.badge_mtouch, s_ctrl.lbl_mtouch_badge,
                        rt->native_menu_touch_enabled ? ZVP_TR("已开启", "ON", "Bật", "有効", "เปิด")
                                                      : ZVP_TR("已关闭", "OFF", "Tắt", "無効", "ปิด"),
                        rt->native_menu_touch_enabled ? ZVP_UI_TONE_GREEN : ZVP_UI_TONE_NEUTRAL);
    if (s_ctrl.lbl_mtouch_desc) {
        char mtbuf[64];
        snprintf(mtbuf, sizeof(mtbuf),
                 rt->native_menu_touch_enabled
                     ? ZVP_TR("已激活 · 触摸 %u 次", "Active · %u hits", "Bật · %u lần", "有効 · タッチ %u 回", "ทำงาน · แตะ %u ครั้ง")
                     : ZVP_TR("恢复原厂无触控逻辑", "Stock non-touch menu", "Menu gốc", "純正非タッチへ戻す", "ใช้เมนูเดิมไม่แตะ"),
                 (unsigned)mtf.events_handled);
        zvp_ui_set_label_if_changed(s_ctrl.lbl_mtouch_desc, mtbuf);
    }
#endif

#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode == ZVP_CTRL_SUB_PICKER) {
        zvp_zoom_func_t cur_f = (s_ctrl.pk_target == 0u) ? wf : tf;
        if (s_ctrl.lbl_pk_info) {
            zvp_ui_set_label_if_changed(s_ctrl.lbl_pk_info, zoom_func_ui_label(cur_f));
        }
        for (uint32_t i = 0u; i < ZVP_ZOOM_FUNC_COUNT; ++i) {
            lv_obj_t *zb = s_ctrl.pk_btns[i];
            if (!zb) continue;
            bool act = ((zvp_zoom_func_t)i == cur_f);
            zvp_ui_set_m1_card_active(zb, act);
            lv_obj_t *zl = lv_obj_get_child(zb, 0);
            if (zl) lv_obj_set_style_text_color(zl, act ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE, 0);
        }
    }
#endif
}

static lv_obj_t *control_initial_focus(void)
{
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode == ZVP_CTRL_SUB_PICKER) {
        return s_ctrl.btn_pk_back;
    }
#endif
    return (s_ctrl.row_cnt > 0) ? s_ctrl.row_btns[0] : NULL;
}

static bool control_handle_modal_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode != ZVP_CTRL_SUB_PICKER) return false;
    lv_obj_t *cur = ui->focused_obj;

    if (cur == s_ctrl.btn_pk_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            ctrl_exit_picker(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            if (s_ctrl.pk_order_cnt > 0u && s_ctrl.pk_btns[s_ctrl.pk_order[0]]) {
                zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[s_ctrl.pk_order[0]]);
            }
            return true;
        }
        return true;
    }

    int vis_idx[ZVP_ZOOM_FUNC_COUNT];
    int vis_cnt = 0;
    int cur_vis = -1;
    for (uint8_t k = 0u; k < s_ctrl.pk_order_cnt; ++k) {
        uint8_t fi = s_ctrl.pk_order[k];
        if (fi < ZVP_ZOOM_FUNC_COUNT && s_ctrl.pk_btns[fi]) {
            if (s_ctrl.pk_btns[fi] == cur) cur_vis = vis_cnt;
            vis_idx[vis_cnt++] = (int)fi;
        }
    }
    if (cur_vis < 0 && vis_cnt > 0) cur_vis = 0;

    if (act_mask & ZVP_ACT_NAV_ENTER) {
        select_pk_item(ui, rt, (uint32_t)vis_idx[cur_vis]);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_PREV) {
        if (cur_vis > 0) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 1]]);
        else zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
        return true;
    }
    if (act_mask & ZVP_ACT_DIAL_NEXT) {
        if (cur_vis + 1 < vis_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 1]]);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_LEFT) {
        if ((cur_vis % 2) == 1 && cur_vis > 0) {
            zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 1]]);
        } else {
            ctrl_exit_picker(ui);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_RIGHT) {
        if ((cur_vis % 2) == 0 && (cur_vis + 1) < vis_cnt) {
            zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 1]]);
        }
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_UP) {
        if (cur_vis >= 2) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis - 2]]);
        else zvp_ui_set_focus_obj(ui, s_ctrl.btn_pk_back);
        return true;
    }
    if (act_mask & ZVP_ACT_NAV_DOWN) {
        if (cur_vis + 2 < vis_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.pk_btns[vis_idx[cur_vis + 2]]);
        return true;
    }
    return false;
#else
    (void)ui;
    (void)rt;
    (void)act_mask;
    return false;
#endif
}

static void trigger_bot_card(zvp_runtime_t *rt, lv_obj_t *card)
{
    (void)rt;
    if (!card) return;
#if ZVP_FEAT_LUT
    if (card == s_ctrl.card_edge) {
        trigger_edge_swipe_toggle(rt, "key");
        return;
    }
#endif
#if ZVP_FEAT_POSE_GUIDE
    if (card == s_ctrl.card_pose_edge) {
        trigger_pose_edge_toggle(rt, "key");
        return;
    }
#endif
#if ZVP_FEAT_NATIVE_TOUCH
    if (card == s_ctrl.card_mtouch) {
        trigger_native_touch_toggle(rt, "key");
        return;
    }
#endif
}

static bool control_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    lv_obj_t *cur = ui->focused_obj;

    for (int i = 0; i < s_ctrl.row_cnt; ++i) {
        if (cur == s_ctrl.row_btns[i]) {
            if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_PREV)) {
                if (i == 0) zvp_ui_shell_focus_active_tab(ui);
                else zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i - 1]);
            } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_ctrl.row_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[i + 1]);
                else if (s_ctrl.bot_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[0]);
            } else if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_RIGHT)) {
                trigger_row_kind(ui, rt, s_ctrl.row_kinds[i], "key");
            }
            return true;
        }
    }

    for (int i = 0; i < s_ctrl.bot_cnt; ++i) {
        if (cur == s_ctrl.bot_cards[i]) {
            if (act_mask & ZVP_ACT_NAV_UP) {
                if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[s_ctrl.row_cnt - 1]);
                else zvp_ui_shell_focus_active_tab(ui);
            } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (i > 0) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i - 1]);
                else if (s_ctrl.row_cnt > 0) zvp_ui_set_focus_obj(ui, s_ctrl.row_btns[s_ctrl.row_cnt - 1]);
                else zvp_ui_shell_focus_active_tab(ui);
            } else if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (i + 1 < s_ctrl.bot_cnt) zvp_ui_set_focus_obj(ui, s_ctrl.bot_cards[i + 1]);
            } else if (act_mask & ZVP_ACT_NAV_ENTER) {
                trigger_bot_card(rt, s_ctrl.bot_cards[i]);
            }
            return true;
        }
    }
    return false;
}

static void control_on_leave(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    (void)ui;
    (void)rt;
#if ZVP_FEAT_ZOOM_LEVER
    if (s_ctrl.submode != ZVP_CTRL_SUB_HOME) {
        ctrl_exit_picker(ui);
    }
#endif
}

static void control_reset_state(void)
{
    s_ctrl.submode = ZVP_CTRL_SUB_HOME;
}

const zvp_ui_page_ops_t g_zvp_ui_page_control = {
    .build             = control_build,
    .build_layers      = NULL,
    .refresh           = control_refresh,
    .sync_overlay      = NULL,
    .get_initial_focus = control_initial_focus,
    .on_key            = control_on_key,
    .handle_modal_key  = control_handle_modal_key,
    .on_leave          = control_on_leave,
    .reset_state       = control_reset_state,
};
