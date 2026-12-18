#include "zvp_ui_internal.h"
#include "zvp_pose.h"

#if ZVP_FEAT_POSE_GUIDE

#define ZVP_POSE_PICKER_CELLS 6u

typedef struct zvp_pose_ui_ctx {
    /* 全屏线稿叠加层（底层 background，默认拟合 16:9 取景区 y=34..393，彻底避让下方参数栏） */
    lv_obj_t       *overlay_img;
    lv_image_dsc_t  overlay_dsc;
    bool            src_attached;
    uint32_t        shown_gen;

    /* 主拍摄界面顶部浮窗栏 (0, 0, 640x46)：< 上姿 | 角度 | 下姿 > | 图库 | 关闭 */
    lv_obj_t *top_bar;
    lv_obj_t *btn_prev;
    lv_obj_t *btn_angle;
    lv_obj_t *lbl_angle;
    lv_obj_t *btn_next;
    lv_obj_t *btn_picker;
    lv_obj_t *lbl_picker;
    lv_obj_t *btn_close;
    lv_obj_t *lbl_close;

    /* 主拍摄界面底部浮窗栏 (0, 382, 640x46)：包名切换 | 镜像 | 旋转 | 配色 | 透明 */
    lv_obj_t *bot_bar;
    lv_obj_t *btn_source;
    lv_obj_t *lbl_source;
    lv_obj_t *btn_mirror;
    lv_obj_t *lbl_mirror;
    lv_obj_t *btn_rotate;
    lv_obj_t *lbl_rotate;
    lv_obj_t *btn_color;
    lv_obj_t *lbl_color;
    lv_obj_t *btn_alpha;
    lv_obj_t *lbl_alpha;

    /* 2x3 多预览图悬浮选姿窗 (20, 50, 600x328，关闭时零缩略图内存占用) */
    lv_obj_t       *picker_win;
    lv_obj_t       *btn_tab_poses;
    lv_obj_t       *lbl_tab_poses;
    lv_obj_t       *btn_tab_angles;
    lv_obj_t       *lbl_tab_angles;
    lv_obj_t       *btn_pg_prev;
    lv_obj_t       *lbl_pg_info;
    lv_obj_t       *btn_pg_next;
    lv_obj_t       *btn_picker_hide;

    lv_obj_t       *cell_btns[ZVP_POSE_PICKER_CELLS];
    lv_obj_t       *cell_imgs[ZVP_POSE_PICKER_CELLS];
    lv_obj_t       *cell_lbls[ZVP_POSE_PICKER_CELLS];
    lv_image_dsc_t  cell_dscs[ZVP_POSE_PICKER_CELLS];
    uint32_t       *cell_bufs[ZVP_POSE_PICKER_CELLS];
    bool            cell_attached[ZVP_POSE_PICKER_CELLS];
    uint16_t        cell_item_idx[ZVP_POSE_PICKER_CELLS];
    bool            cell_valid[ZVP_POSE_PICKER_CELLS];

    bool            picker_open;
    uint8_t         picker_tab;   /* 0=姿势库, 1=本套视角 */
    uint16_t        picker_page;
    bool            picker_dirty; /* 仅当页签/页码/分类/颜色/源变化时重绘 6 格缩略图 */
    uint8_t         picker_last_color;
    uint8_t         picker_last_cat;
    uint8_t         picker_last_src;
    uint16_t        picker_last_gid;

    bool            prefs_dirty;
} zvp_pose_ui_ctx_t;

static zvp_pose_ui_ctx_t s_pose;

static const char *pose_angle_label(uint8_t ang)
{
    switch (ang) {
        case ZVP_POSE_ANGLE_FRONT: return ZVP_TR("正面", "Front", "Trước", "正面", "หน้า");
        case ZVP_POSE_ANGLE_DIAG:  return ZVP_TR("斜侧", "Diag", "Chéo", "斜め", "เฉียง");
        case ZVP_POSE_ANGLE_SIDE:  return ZVP_TR("侧面", "Side", "Ngang", "横顔", "ข้าง");
        case ZVP_POSE_ANGLE_HIGH:  return ZVP_TR("俯视", "High", "Cao", "俯瞰", "มุมสูง");
        case ZVP_POSE_ANGLE_LOW:   return ZVP_TR("仰视", "Low", "Thấp", "あおり", "มุมต่ำ");
        case ZVP_POSE_ANGLE_BACK:  return ZVP_TR("背面", "Back", "Sau", "背面", "หลัง");
        default:                   return ZVP_TR("单视角", "1-View", "1 Góc", "単視点", "1 มุม");
    }
}

static void pose_format_source_label(const zvp_pose_ctx_t *p, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!p || p->source_count == 0u || p->active_source >= p->source_count) {
        snprintf(out, cap, "%s", ZVP_TR("刷新SD", "Scan SD", "Quét SD", "SD更新", "สแกน SD"));
        return;
    }
    const zvp_pose_source_t *src = &p->sources[p->active_source];
    if (src->kind == ZVP_POSE_SRC_IMG_DIR) {
        snprintf(out, cap, "%s", ZVP_TR("SD图库", "SD Imgs", "Ảnh SD", "SD画像", "ภาพ SD"));
        return;
    }
    char stem[ZVP_POSE_NAME_LEN];
    snprintf(stem, sizeof(stem), "%s", src->label);
    size_t len = strlen(stem);
    if (len > 7u) {
        const char *ext = stem + (len - 7u);
        if (ext[0] == '.' &&
            (ext[1] == 'z' || ext[1] == 'Z') &&
            (ext[2] == 'p' || ext[2] == 'P') &&
            (ext[3] == 'p' || ext[3] == 'P') &&
            (ext[4] == 'o' || ext[4] == 'O') &&
            (ext[5] == 's' || ext[5] == 'S') &&
            (ext[6] == 'e' || ext[6] == 'E')) {
            stem[len - 7u] = '\0';
        }
    }
    snprintf(out, cap, "%s", stem[0] ? stem : src->label);
}

static const char *pose_rotate_label(uint8_t rot)
{
    switch (rot & 0x03u) {
        case 1u: return "90°";
        case 2u: return "180°";
        case 3u: return "270°";
        default: return ZVP_TR("旋转", "Rotate", "Xoay", "回転", "หมุน");
    }
}

static const char *pose_color_label(uint8_t col)
{
    switch (col) {
        case ZVP_POSE_COLOR_WHITE: return ZVP_TR("纯白", "White", "Trắng", "純白", "ขาว");
        case ZVP_POSE_COLOR_GREEN: return ZVP_TR("翠绿", "Green", "Lục", "緑", "เขียว");
        case ZVP_POSE_COLOR_CYAN:  return ZVP_TR("青蓝", "Cyan", "Lam", "シアン", "ฟ้า");
        case ZVP_POSE_COLOR_AMBER:
        default:                   return ZVP_TR("琥珀", "Amber", "Vàng", "アンバー", "อำพัน");
    }
}

static const char *pose_alpha_label(uint8_t a)
{
    switch (a) {
        case ZVP_POSE_ALPHA_25: return "25%";
        case ZVP_POSE_ALPHA_40: return "40%";
        case ZVP_POSE_ALPHA_85: return "85%";
        case ZVP_POSE_ALPHA_60:
        default:                return "60%";
    }
}

static lv_obj_t *make_pose_bar_btn(lv_obj_t *parent, int32_t x, int32_t y,
                                   int32_t w, int32_t h, const char *txt,
                                   lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    zvp_ui_style_frameless_item(b);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = zvp_ui_make_label(b, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

static void pose_flush_prefs_if_dirty(void)
{
    if (s_pose.prefs_dirty) {
        s_pose.prefs_dirty = false;
        zvp_runtime_save_prefs();
    }
}

static void pose_commit_ui_change(zvp_ui_t *ui, bool mark_dirty)
{
    if (mark_dirty) {
        s_pose.prefs_dirty = true;
    }
    zvp_ui_refresh(ui);
    zvp_ui_sync_overlay(ui);
}

/* ============================================================================
 * 1. 2x3 多预览图悬浮选姿窗缓冲生命周期（先解绑 LVGL 再 free，严防 UAF）
 * ========================================================================== */
static void pose_picker_release_thumbs(void)
{
    for (uint32_t i = 0u; i < ZVP_POSE_PICKER_CELLS; ++i) {
        if (s_pose.cell_imgs[i] && s_pose.cell_attached[i]) {
            lv_image_set_src(s_pose.cell_imgs[i], NULL);
            s_pose.cell_attached[i] = false;
        }
        if (s_pose.cell_imgs[i]) {
            lv_obj_add_flag(s_pose.cell_imgs[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (s_pose.cell_bufs[i]) {
            free(s_pose.cell_bufs[i]);
            s_pose.cell_bufs[i] = NULL;
        }
        memset(&s_pose.cell_dscs[i], 0, sizeof(s_pose.cell_dscs[i]));
        s_pose.cell_valid[i] = false;
    }
    s_pose.picker_dirty = true;
}

static void pose_picker_close_internal(void)
{
    s_pose.picker_open = false;
    pose_picker_release_thumbs();
    if (s_pose.picker_win) {
        zvp_ui_set_hidden_if_changed(s_pose.picker_win, true);
    }
}

bool zvp_ui_pose_picker_is_open(bool show_pose)
{
    if (!show_pose) {
        if (s_pose.picker_open) {
            pose_picker_close_internal();
        }
        return false;
    }
    return s_pose.picker_open;
}

static void pose_format_short_group_name(const char *group_name, char *out, size_t cap)
{
    if (!out || cap == 0u) return;
    if (!group_name || !group_name[0]) {
        snprintf(out, cap, "-");
        return;
    }
    /* 若名字带前缀如 full_single_P047 / upper80v2_P014，优先取末尾下划线后的短编号如 P047 */
    const char *last_u = strrchr(group_name, '_');
    if (last_u && last_u[1] != '\0' && strlen(group_name) > 10u) {
        snprintf(out, cap, "%s", last_u + 1);
    } else {
        snprintf(out, cap, "%s", group_name);
    }
}

static void pose_picker_rebuild_grid(zvp_runtime_t *rt)
{
    if (!rt || !s_pose.picker_win || !s_pose.picker_open) return;

    zvp_pose_ctx_t *p = &rt->pose;
    uint16_t list[ZVP_POSE_MAX_ITEMS];
    uint16_t total = 0u;
    if (s_pose.picker_tab == 1u) {
        total = zvp_pose_collect_cur_angles(p, list, ZVP_POSE_MAX_ITEMS);
    } else {
        total = zvp_pose_collect_group_heads(p, list, ZVP_POSE_MAX_ITEMS);
    }

    uint16_t pages = (total > 0u)
                         ? (uint16_t)((total + ZVP_POSE_PICKER_CELLS - 1u) / ZVP_POSE_PICKER_CELLS)
                         : 1u;
    if (s_pose.picker_page >= pages) {
        s_pose.picker_page = (uint16_t)(pages - 1u);
    }

    /* 页签样式刷新 */
    bool is_ang_tab = (s_pose.picker_tab == 1u);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_tab_poses, !is_ang_tab ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_tab_poses,
                                     !is_ang_tab ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_tab_angles, is_ang_tab ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_tab_angles,
                                     is_ang_tab ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);

    char pg_buf[24];
    snprintf(pg_buf, sizeof(pg_buf), "%u/%u", (unsigned)(s_pose.picker_page + 1u), (unsigned)pages);
    zvp_ui_set_label_if_changed(s_pose.lbl_pg_info, pg_buf);
    zvp_ui_set_hidden_if_changed(s_pose.btn_pg_prev, pages <= 1u);
    zvp_ui_set_hidden_if_changed(s_pose.btn_pg_next, pages <= 1u);

    uint16_t cur_sel = (p->item_count > 0u && p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u;
    uint8_t cur_gid = (p->item_count > 0u) ? p->items[cur_sel].group_id : 0u;
    uint16_t base = (uint16_t)(s_pose.picker_page * ZVP_POSE_PICKER_CELLS);

    for (uint32_t c = 0u; c < ZVP_POSE_PICKER_CELLS; ++c) {
        uint16_t pos = (uint16_t)(base + c);
        if (pos >= total) {
            /* 空槽：隐藏按钮并释放其缩略图缓冲 */
            if (s_pose.cell_imgs[c] && s_pose.cell_attached[c]) {
                lv_image_set_src(s_pose.cell_imgs[c], NULL);
                s_pose.cell_attached[c] = false;
            }
            if (s_pose.cell_bufs[c]) {
                free(s_pose.cell_bufs[c]);
                s_pose.cell_bufs[c] = NULL;
            }
            s_pose.cell_valid[c] = false;
            zvp_ui_set_hidden_if_changed(s_pose.cell_btns[c], true);
            continue;
        }

        uint16_t idx = list[pos];
        const zvp_pose_item_t *it = &p->items[idx];
        s_pose.cell_item_idx[c] = idx;
        s_pose.cell_valid[c] = true;
        zvp_ui_set_hidden_if_changed(s_pose.cell_btns[c], false);

        /* 选中态边框高亮 */
        bool is_sel = is_ang_tab ? (idx == cur_sel) : (it->group_id == cur_gid);
        lv_obj_set_style_border_color(s_pose.cell_btns[c],
                                      is_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(s_pose.cell_btns[c], is_sel ? 2 : 1, 0);

        /* 标题文案 */
        char lbl[48];
        if (is_ang_tab) {
            snprintf(lbl, sizeof(lbl), "%s", pose_angle_label(it->angle));
        } else {
            char short_g[24];
            pose_format_short_group_name(it->group_name[0] ? it->group_name : it->name,
                                         short_g, sizeof(short_g));
            if (it->angle_total > 1u) {
                snprintf(lbl, sizeof(lbl), "%s · %u%s",
                         short_g, (unsigned)it->angle_total,
                         ZVP_TR("角", "v", "g", "角", "มุม"));
            } else {
                snprintf(lbl, sizeof(lbl), "%s", short_g);
            }
        }
        zvp_ui_set_label_if_changed(s_pose.cell_lbls[c], lbl);
        zvp_ui_set_text_color_if_changed(s_pose.cell_lbls[c],
                                         is_sel ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);

        /* 仅对 .zppose (RLE) 渲染 120x90 缩略图；散放 PNG/JPG 自动降级文字卡片 */
        if (it->img_fmt == (uint8_t)ZVP_POSE_FMT_RLE) {
            if (!s_pose.cell_bufs[c]) {
                s_pose.cell_bufs[c] = (uint32_t *)malloc(ZVP_POSE_THUMB_BYTES);
            }
            if (s_pose.cell_bufs[c] &&
                zvp_pose_render_item_thumb(p, idx, s_pose.cell_bufs[c]) == 0) {
                memset(&s_pose.cell_dscs[c], 0, sizeof(s_pose.cell_dscs[c]));
                s_pose.cell_dscs[c].header.magic = LV_IMAGE_HEADER_MAGIC;
                s_pose.cell_dscs[c].header.cf = LV_COLOR_FORMAT_ARGB8888;
                s_pose.cell_dscs[c].header.w = ZVP_POSE_THUMB_W;
                s_pose.cell_dscs[c].header.h = ZVP_POSE_THUMB_H;
                s_pose.cell_dscs[c].header.stride = ZVP_POSE_THUMB_W * 4u;
                s_pose.cell_dscs[c].data_size = ZVP_POSE_THUMB_BYTES;
                s_pose.cell_dscs[c].data = (const uint8_t *)s_pose.cell_bufs[c];
                lv_image_set_src(s_pose.cell_imgs[c], &s_pose.cell_dscs[c]);
                s_pose.cell_attached[c] = true;
                lv_obj_clear_flag(s_pose.cell_imgs[c], LV_OBJ_FLAG_HIDDEN);
                lv_obj_invalidate(s_pose.cell_imgs[c]);
                lv_obj_set_pos(s_pose.cell_lbls[c], 4, 100);
                continue;
            }
        }

        /* 降级：无缩略图，文字居中 */
        if (s_pose.cell_imgs[c] && s_pose.cell_attached[c]) {
            lv_image_set_src(s_pose.cell_imgs[c], NULL);
            s_pose.cell_attached[c] = false;
        }
        if (s_pose.cell_imgs[c]) {
            lv_obj_add_flag(s_pose.cell_imgs[c], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_pos(s_pose.cell_lbls[c], 4, 54);
    }

    s_pose.picker_dirty = false;
    s_pose.picker_last_color = p->cfg.color;
    s_pose.picker_last_cat = p->filter_cat;
    s_pose.picker_last_src = p->active_source;
    s_pose.picker_last_gid = cur_gid;
}

/* ============================================================================
 * 2. 全屏叠加层与主拍摄界面上下浮窗栏同步
 * ========================================================================== */
void zvp_ui_pose_overlay_detach(void)
{
    pose_picker_close_internal();
    if (!s_pose.overlay_img) return;
    if (s_pose.src_attached) {
        lv_image_set_src(s_pose.overlay_img, NULL);
        s_pose.src_attached = false;
        s_pose.shown_gen = 0u;
    }
    memset(&s_pose.overlay_dsc, 0, sizeof(s_pose.overlay_dsc));
    lv_obj_add_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);
    if (s_pose.top_bar) lv_obj_add_flag(s_pose.top_bar, LV_OBJ_FLAG_HIDDEN);
    if (s_pose.bot_bar) lv_obj_add_flag(s_pose.bot_bar, LV_OBJ_FLAG_HIDDEN);
}

bool zvp_ui_pose_overlay_should_show(const zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !zvp_pose_is_active(&rt->pose)) {
        return false;
    }
    /* 仅在主拍摄界面显示；打开插件菜单、滤镜抽屉、原厂菜单、回放或录像时自动隐藏 */
    if (rt->input.menu_visible || rt->input.lut_drawer_open || rt->input.playback_active ||
        rt->aspect.hw.camera_in_playback || rt->aspect.hw.camera_in_menu ||
        rt->pose.movie_recording_cached) {
        return false;
    }
    return true;
}

void zvp_ui_pose_bars_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_pose.top_bar || !s_pose.bot_bar) {
        return;
    }
    const zvp_pose_ctx_t *p = &rt->pose;
    uint16_t g_pos = 0u, g_total = 0u;
    uint8_t a_pos = 0u, a_total = 0u;
    zvp_pose_get_group_progress(p, &g_pos, &g_total, &a_pos, &a_total);
    const zvp_pose_item_t *cur_it = (p->item_count > 0u)
                                        ? &p->items[(p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u]
                                        : NULL;

    char buf[48];
    bool multi_angle = (cur_it && a_total > 1u);
    if (multi_angle) {
        snprintf(buf, sizeof(buf), "%s %u/%u",
                 pose_angle_label(cur_it->angle), (unsigned)a_pos, (unsigned)a_total);
    } else if (cur_it && cur_it->angle != (uint8_t)ZVP_POSE_ANGLE_NONE) {
        snprintf(buf, sizeof(buf), "%s", pose_angle_label(cur_it->angle));
    } else {
        snprintf(buf, sizeof(buf), "%s", ZVP_TR("单视角", "1-View", "1 Góc", "単視点", "1 มุม"));
    }
    zvp_ui_set_label_if_changed(s_pose.lbl_angle, buf);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_angle, multi_angle ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_angle,
                                     multi_angle ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);

    if (g_total > 0u) {
        snprintf(buf, sizeof(buf), ZVP_TR("图库 %u/%u", "Grid %u/%u", "Kho %u/%u", "一覧 %u/%u", "คลัง %u/%u"),
                 (unsigned)g_pos, (unsigned)g_total);
    } else {
        snprintf(buf, sizeof(buf), "%s", ZVP_TR("图库", "Grid", "Kho", "一覧", "คลัง"));
    }
    zvp_ui_set_label_if_changed(s_pose.lbl_picker, buf);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_picker, s_pose.picker_open ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_picker,
                                     s_pose.picker_open ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE);

    pose_format_source_label(p, buf, sizeof(buf));
    zvp_ui_set_label_if_changed(s_pose.lbl_source, buf);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_source,
                                 (p->source_count > 1u) ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_source,
                                     (p->source_count > 1u) ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_SUB_B1);

    snprintf(buf, sizeof(buf), "%s",
             p->cfg.mirror ? ZVP_TR("已镜像", "Mirrored", "Đã lật", "反転中", "กลับด้านแล้ว")
                           : ZVP_TR("镜像", "Mirror", "Gương", "反転", "กลับด้าน"));
    zvp_ui_set_label_if_changed(s_pose.lbl_mirror, buf);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_mirror, p->cfg.mirror ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_mirror,
                                     p->cfg.mirror ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);

    uint8_t rot = p->cfg.portrait & 0x03u;
    snprintf(buf, sizeof(buf), "%s", pose_rotate_label(rot));
    zvp_ui_set_label_if_changed(s_pose.lbl_rotate, buf);
    zvp_ui_set_bg_opa_if_changed(s_pose.btn_rotate, (rot != 0u) ? ZVP_UI_OPA_B1_ACT_TINT : 0);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_rotate,
                                     (rot != 0u) ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1);

    snprintf(buf, sizeof(buf), "%s", pose_color_label(p->cfg.color));
    zvp_ui_set_label_if_changed(s_pose.lbl_color, buf);
    zvp_ui_set_text_color_if_changed(s_pose.lbl_color,
                                     lv_color_hex(zvp_pose_color_rgb((zvp_pose_color_t)p->cfg.color)));

    snprintf(buf, sizeof(buf), "%s", pose_alpha_label(p->cfg.alpha));
    zvp_ui_set_label_if_changed(s_pose.lbl_alpha, buf);
}

void zvp_ui_pose_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!ui || !ui->built || !s_pose.overlay_img || !rt) {
        return;
    }
    if (!zvp_ui_pose_overlay_should_show(ui, rt)) {
        if (s_pose.picker_open) {
            pose_picker_close_internal();
        }
        zvp_ui_set_hidden_if_changed(s_pose.overlay_img, true);
        if (s_pose.top_bar) zvp_ui_set_hidden_if_changed(s_pose.top_bar, true);
        if (s_pose.bot_bar) zvp_ui_set_hidden_if_changed(s_pose.bot_bar, true);
        return;
    }
    const zvp_pose_ctx_t *p = &rt->pose;
    if (!s_pose.src_attached || s_pose.shown_gen != p->render_generation) {
        memset(&s_pose.overlay_dsc, 0, sizeof(s_pose.overlay_dsc));
        s_pose.overlay_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_pose.overlay_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
        s_pose.overlay_dsc.header.w = ZVP_POSE_W;
        s_pose.overlay_dsc.header.h = ZVP_POSE_H;
        s_pose.overlay_dsc.header.stride = ZVP_POSE_W * 4u;
        s_pose.overlay_dsc.data_size = ZVP_POSE_ARGB_BYTES;
        s_pose.overlay_dsc.data = (const uint8_t *)p->argb_buf;
        lv_image_set_src(s_pose.overlay_img, &s_pose.overlay_dsc);
        s_pose.src_attached = true;
        s_pose.shown_gen = p->render_generation;
        lv_obj_invalidate(s_pose.overlay_img);
    }
    lv_obj_clear_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);
    /* 线稿层始终沉底，位于构图遮罩/菜单/抽屉/浮窗栏之下 */
    lv_obj_move_background(s_pose.overlay_img);

    zvp_ui_pose_bars_refresh(ui, rt);
    if (s_pose.top_bar) zvp_ui_set_hidden_if_changed(s_pose.top_bar, false);
    if (s_pose.bot_bar) zvp_ui_set_hidden_if_changed(s_pose.bot_bar, false);

    if (s_pose.picker_win) {
        if (s_pose.picker_open) {
            uint16_t cur_sel = (p->item_count > 0u && p->cfg.sel_idx < p->item_count) ? p->cfg.sel_idx : 0u;
            uint16_t cur_gid = (p->item_count > 0u) ? p->items[cur_sel].group_id : 0u;
            if (s_pose.picker_dirty ||
                s_pose.picker_last_color != p->cfg.color ||
                s_pose.picker_last_cat != p->filter_cat ||
                s_pose.picker_last_src != p->active_source ||
                (s_pose.picker_tab == 1u && s_pose.picker_last_gid != cur_gid)) {
                zvp_runtime_t *mut_rt = zvp_runtime_get();
                if (mut_rt) {
                    pose_picker_rebuild_grid(mut_rt);
                }
            }
            zvp_ui_set_hidden_if_changed(s_pose.picker_win, false);
        } else {
            zvp_ui_set_hidden_if_changed(s_pose.picker_win, true);
        }
    }
}

/* ============================================================================
 * 3. 上下双浮窗栏与 2x3 多预览悬浮窗回调
 * ========================================================================== */
static void on_pose_prev_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_pose(&rt->pose, -1);
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_angle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_angle(&rt->pose, 1);
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_next_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_pose(&rt->pose, 1);
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_picker_toggle_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_open) {
        pose_picker_close_internal();
    } else {
        s_pose.picker_open = true;
        s_pose.picker_dirty = true;
        /* 若当前只有 1 套姿势但有多个视角，默认直接打开「本套视角」；否则默认打开「姿势库」 */
        uint16_t g_pos = 0u, g_total = 0u;
        uint8_t a_pos = 0u, a_total = 0u;
        zvp_pose_get_group_progress(&rt->pose, &g_pos, &g_total, &a_pos, &a_total);
        s_pose.picker_tab = (g_total <= 1u && a_total > 1u) ? 1u : 0u;
        s_pose.picker_page = (s_pose.picker_tab == 0u && g_pos > 0u)
                                 ? (uint16_t)((g_pos - 1u) / ZVP_POSE_PICKER_CELLS)
                                 : 0u;
    }
    pose_commit_ui_change(&rt->ui, false);
}

static void on_pose_close_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    pose_picker_close_internal();
    (void)zvp_pose_set_enabled(&rt->pose, false);
    pose_flush_prefs_if_dirty();
    zvp_logf("[pose] closed from shooting top bar");
    pose_commit_ui_change(&rt->ui, false);
}

static void on_pose_source_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_source(&rt->pose, 1);
    s_pose.picker_page = 0u;
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_mirror_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_toggle_mirror(&rt->pose);
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_rotate_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_toggle_portrait(&rt->pose);
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_color_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_color(&rt->pose, 1);
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_alpha_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    (void)zvp_pose_cycle_alpha(&rt->pose, 1);
    pose_commit_ui_change(&rt->ui, true);
}

static void on_pose_tab_poses_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_tab != 0u) {
        s_pose.picker_tab = 0u;
        s_pose.picker_page = 0u;
        s_pose.picker_dirty = true;
        pose_commit_ui_change(&rt->ui, false);
    }
}

static void on_pose_tab_angles_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_tab != 1u) {
        s_pose.picker_tab = 1u;
        s_pose.picker_page = 0u;
        s_pose.picker_dirty = true;
        pose_commit_ui_change(&rt->ui, false);
    }
}

static void on_pose_pg_prev_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    if (s_pose.picker_page > 0u) {
        s_pose.picker_page--;
        s_pose.picker_dirty = true;
        pose_commit_ui_change(&rt->ui, false);
    }
}

static void on_pose_pg_next_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_pose.picker_page++;
    s_pose.picker_dirty = true;
    pose_commit_ui_change(&rt->ui, false);
}

static void on_pose_picker_hide_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    pose_picker_close_internal();
    pose_commit_ui_change(&rt->ui, false);
}

static void on_pose_cell_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    if (c >= ZVP_POSE_PICKER_CELLS || !s_pose.cell_valid[c]) return;

    (void)zvp_pose_select_index(&rt->pose, s_pose.cell_item_idx[c]);
    /* 选完立即收起图库窗并释放缩略图内存，回到主取景界面 */
    pose_picker_close_internal();
    pose_commit_ui_change(&rt->ui, true);
}

/* ============================================================================
 * 4. 构建主拍摄界面底层线稿、上下双浮窗栏与 2x3 多预览悬浮窗
 * ========================================================================== */
void zvp_ui_pose_overlay_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_pose, 0, sizeof(s_pose));
    if (!scr) return;

    /* 全屏 640x480 ARGB8888 线稿层（默认仅渲染 16:9 区 y=34..393，完全透传触控与快门） */
    s_pose.overlay_img = lv_image_create(scr);
    lv_obj_set_pos(s_pose.overlay_img, 0, 0);
    lv_obj_set_size(s_pose.overlay_img, ZVP_POSE_W, ZVP_POSE_H);
    lv_obj_set_style_bg_opa(s_pose.overlay_img, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_pose.overlay_img, 0, 0);
    lv_obj_set_style_pad_all(s_pose.overlay_img, 0, 0);
    lv_obj_clear_flag(s_pose.overlay_img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_image_set_inner_align(s_pose.overlay_img, LV_IMAGE_ALIGN_TOP_LEFT);
    lv_obj_move_background(s_pose.overlay_img);
    lv_obj_add_flag(s_pose.overlay_img, LV_OBJ_FLAG_HIDDEN);

    /* 顶部 B1 浮窗栏 (0, 0, 640x46)：< 上姿 | 角度 | 下姿 > | 图库 | 关闭 */
    s_pose.top_bar = lv_obj_create(scr);
    lv_obj_set_pos(s_pose.top_bar, ZVP_POSE_TOP_BAR_X, ZVP_POSE_TOP_BAR_Y);
    lv_obj_set_size(s_pose.top_bar, ZVP_POSE_TOP_BAR_W, ZVP_POSE_TOP_BAR_H);
    lv_obj_set_style_bg_color(s_pose.top_bar, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_pose.top_bar, ZVP_UI_OPA_B1_DEEP, 0);
    lv_obj_set_style_border_width(s_pose.top_bar, 0, 0);
    lv_obj_set_style_radius(s_pose.top_bar, 0, 0);
    lv_obj_set_style_pad_all(s_pose.top_bar, 0, 0);
    lv_obj_clear_flag(s_pose.top_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pose.top_bar, LV_OBJ_FLAG_CLICKABLE);
    (void)zvp_ui_make_divider(s_pose.top_bar, 0, ZVP_POSE_TOP_BAR_H - 1,
                              ZVP_POSE_TOP_BAR_W, 1, ZVP_UI_OPA_B1_DIVIDER);

    s_pose.btn_prev = make_pose_bar_btn(s_pose.top_bar, 6, 2, 104, 41,
                                        ZVP_TR("< 上姿", "< Prev", "< Tr", "< 前", "< ก่อน"),
                                        on_pose_prev_clicked, NULL);
    s_pose.btn_angle = make_pose_bar_btn(s_pose.top_bar, 114, 2, 156, 41,
                                         ZVP_TR("正面", "Front", "Trước", "正面", "หน้า"),
                                         on_pose_angle_clicked, &s_pose.lbl_angle);
    s_pose.btn_next = make_pose_bar_btn(s_pose.top_bar, 274, 2, 104, 41,
                                        ZVP_TR("下姿 >", "Next >", "Sau >", "次 >", "ถัดไป >"),
                                        on_pose_next_clicked, NULL);
    s_pose.btn_picker = make_pose_bar_btn(s_pose.top_bar, 382, 2, 144, 41,
                                          ZVP_TR("图库", "Grid", "Kho", "一覧", "คลัง"),
                                          on_pose_picker_toggle_clicked, &s_pose.lbl_picker);
    s_pose.btn_close = make_pose_bar_btn(s_pose.top_bar, 530, 2, 104, 41,
                                         ZVP_TR("关闭", "Close", "Tắt", "閉じる", "ปิด"),
                                         on_pose_close_clicked, &s_pose.lbl_close);
    if (s_pose.lbl_close) {
        lv_obj_set_style_text_color(s_pose.lbl_close, ZVP_COLOR_DANGER_RED, 0);
    }
    lv_obj_add_flag(s_pose.top_bar, LV_OBJ_FLAG_HIDDEN);

    /* 底部 B1 浮窗栏 (0, 382, 640x46，避让 y=428..479 原厂底栏)：包名切换 | 镜像 | 旋转 | 配色 | 透明 */
    s_pose.bot_bar = lv_obj_create(scr);
    lv_obj_set_pos(s_pose.bot_bar, ZVP_POSE_BOT_BAR_X, ZVP_POSE_BOT_BAR_Y);
    lv_obj_set_size(s_pose.bot_bar, ZVP_POSE_BOT_BAR_W, ZVP_POSE_BOT_BAR_H);
    lv_obj_set_style_bg_color(s_pose.bot_bar, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_pose.bot_bar, ZVP_UI_OPA_B1_DEEP, 0);
    lv_obj_set_style_border_width(s_pose.bot_bar, 0, 0);
    lv_obj_set_style_radius(s_pose.bot_bar, 0, 0);
    lv_obj_set_style_pad_all(s_pose.bot_bar, 0, 0);
    lv_obj_clear_flag(s_pose.bot_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pose.bot_bar, LV_OBJ_FLAG_CLICKABLE);
    (void)zvp_ui_make_divider(s_pose.bot_bar, 0, 0,
                              ZVP_POSE_BOT_BAR_W, 1, ZVP_UI_OPA_B1_DIVIDER);

    s_pose.btn_source = make_pose_bar_btn(s_pose.bot_bar, 8, 3, 120, 41,
                                          ZVP_TR("刷新SD", "Scan SD", "Quét SD", "SD更新", "สแกน SD"),
                                          on_pose_source_clicked, &s_pose.lbl_source);
    if (s_pose.lbl_source) {
        lv_obj_set_width(s_pose.lbl_source, 112);
        lv_obj_set_style_text_align(s_pose.lbl_source, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(s_pose.lbl_source, LV_LABEL_LONG_CLIP);
    }
    s_pose.btn_mirror = make_pose_bar_btn(s_pose.bot_bar, 134, 3, 120, 41,
                                          ZVP_TR("镜像", "Mirror", "Gương", "反転", "กลับด้าน"),
                                          on_pose_mirror_clicked, &s_pose.lbl_mirror);
    s_pose.btn_rotate = make_pose_bar_btn(s_pose.bot_bar, 260, 3, 120, 41,
                                          ZVP_TR("旋转", "Rotate", "Xoay", "回転", "หมุน"),
                                          on_pose_rotate_clicked, &s_pose.lbl_rotate);
    s_pose.btn_color = make_pose_bar_btn(s_pose.bot_bar, 386, 3, 120, 41,
                                         ZVP_TR("琥珀", "Amber", "Vàng", "アンバー", "อำพัน"),
                                         on_pose_color_clicked, &s_pose.lbl_color);
    s_pose.btn_alpha = make_pose_bar_btn(s_pose.bot_bar, 512, 3, 120, 41,
                                         "60%",
                                         on_pose_alpha_clicked, &s_pose.lbl_alpha);
    lv_obj_add_flag(s_pose.bot_bar, LV_OBJ_FLAG_HIDDEN);

    /* 2x3 多预览图悬浮选姿窗 (20, 50, 600x328) */
    s_pose.picker_win = lv_obj_create(scr);
    lv_obj_set_pos(s_pose.picker_win, ZVP_POSE_PICKER_X, ZVP_POSE_PICKER_Y);
    lv_obj_set_size(s_pose.picker_win, ZVP_POSE_PICKER_W, ZVP_POSE_PICKER_H);
    lv_obj_set_style_bg_color(s_pose.picker_win, ZVP_COLOR_M1_CANVAS, 0);
    lv_obj_set_style_bg_opa(s_pose.picker_win, 221u, 0); /* 0xDD 对齐 RGBA4444 */
    lv_obj_set_style_border_color(s_pose.picker_win, ZVP_COLOR_M1_BORDER, 0);
    lv_obj_set_style_border_width(s_pose.picker_win, 1, 0);
    lv_obj_set_style_radius(s_pose.picker_win, 6, 0);
    lv_obj_set_style_pad_all(s_pose.picker_win, 0, 0);
    lv_obj_clear_flag(s_pose.picker_win, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pose.picker_win, LV_OBJ_FLAG_CLICKABLE);
    (void)zvp_ui_make_divider(s_pose.picker_win, 0, 40, ZVP_POSE_PICKER_W, 1, ZVP_UI_OPA_B1_DIVIDER);

    s_pose.btn_tab_poses = make_pose_bar_btn(s_pose.picker_win, 8, 2, 120, 36,
                                             ZVP_TR("姿势库", "Poses", "Kho dáng", "ポーズ", "ท่าโพส"),
                                             on_pose_tab_poses_clicked, &s_pose.lbl_tab_poses);
    s_pose.btn_tab_angles = make_pose_bar_btn(s_pose.picker_win, 134, 2, 128, 36,
                                              ZVP_TR("本套视角", "Angles", "Các góc", "視点一覧", "มุมกล้อง"),
                                              on_pose_tab_angles_clicked, &s_pose.lbl_tab_angles);
    s_pose.btn_pg_prev = make_pose_bar_btn(s_pose.picker_win, 310, 2, 48, 36, "<",
                                           on_pose_pg_prev_clicked, NULL);
    s_pose.lbl_pg_info = zvp_ui_make_label(s_pose.picker_win, "1/1", &zvp_font_zh18, ZVP_COLOR_TEXT_SUB_B1);
    lv_obj_set_pos(s_pose.lbl_pg_info, 362, 10);
    lv_obj_set_width(s_pose.lbl_pg_info, 60);
    lv_obj_set_style_text_align(s_pose.lbl_pg_info, LV_TEXT_ALIGN_CENTER, 0);
    s_pose.btn_pg_next = make_pose_bar_btn(s_pose.picker_win, 426, 2, 48, 36, ">",
                                           on_pose_pg_next_clicked, NULL);
    s_pose.btn_picker_hide = make_pose_bar_btn(s_pose.picker_win, 510, 2, 82, 36,
                                               ZVP_TR("收起", "Hide", "Ẩn", "隠す", "ซ่อน"),
                                               on_pose_picker_hide_clicked, NULL);

    /* 2 行 x 3 列预览格 (每格 188x132，内含 120x90 缩略图 + 底部标题) */
    for (uint32_t c = 0u; c < ZVP_POSE_PICKER_CELLS; ++c) {
        int32_t col = (int32_t)(c % 3u);
        int32_t row = (int32_t)(c / 3u);
        int32_t cx = 10 + col * 196;
        int32_t cy = 46 + row * 138;

        lv_obj_t *card = lv_button_create(s_pose.picker_win);
        lv_obj_set_pos(card, cx, cy);
        lv_obj_set_size(card, 188, 132);
        lv_obj_set_style_bg_color(card, ZVP_COLOR_M1_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(card, ZVP_COLOR_M1_BORDER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_radius(card, 4, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_style_shadow_width(card, 0, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(card, on_pose_cell_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)c);

        lv_obj_t *img = lv_image_create(card);
        lv_obj_set_pos(img, 34, 6);
        lv_obj_set_size(img, ZVP_POSE_THUMB_W, ZVP_POSE_THUMB_H);
        lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *lbl = zvp_ui_make_label(card, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(lbl, 4, 100);
        lv_obj_set_width(lbl, 180);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);

        lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
        s_pose.cell_btns[c] = card;
        s_pose.cell_imgs[c] = img;
        s_pose.cell_lbls[c] = lbl;
    }
    lv_obj_add_flag(s_pose.picker_win, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_pose_toggle(zvp_ui_t *ui, zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    if (zvp_pose_is_active(&rt->pose)) {
        pose_picker_close_internal();
        (void)zvp_pose_set_enabled(&rt->pose, false);
        pose_flush_prefs_if_dirty();
        zvp_logf("[pose] disabled by %s", src ? src : "?");
        zvp_ui_refresh(ui);
        zvp_ui_sync_overlay(ui);
        return;
    }

    (void)zvp_pose_scan_sd(&rt->pose);
    int rc = zvp_pose_set_enabled(&rt->pose, true);
    zvp_logf("[pose] enable by %s -> rc=%d err=%s items=%u groups=%u",
             src ? src : "?", rc, zvp_pose_err_name(rt->pose.last_err),
             (unsigned)rt->pose.item_count, (unsigned)rt->pose.group_count);
    if (rc == 0) {
        /* 开启成功后直接收起插件菜单，回到主拍摄界面显示线稿与上下双浮窗 */
        if (rt->input.menu_visible) {
            rt->input.menu_visible = false;
            zvp_ui_set_visible(ui, false);
        } else {
            zvp_ui_refresh(ui);
            zvp_ui_sync_overlay(ui);
        }
    } else {
        zvp_ui_refresh(ui);
        zvp_ui_sync_overlay(ui);
    }
}

void zvp_ui_pose_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap, bool *out_active)
{
    if (!buf || cap == 0u) return;
    if (!rt) {
        buf[0] = '\0';
        if (out_active) *out_active = false;
        return;
    }
    bool act = zvp_pose_is_active(&rt->pose);
    if (out_active) *out_active = act;

    const zvp_pose_item_t *it = NULL;
    if (rt->pose.item_count > 0u) {
        uint16_t idx = (rt->pose.cfg.sel_idx < rt->pose.item_count) ? rt->pose.cfg.sel_idx : 0u;
        it = &rt->pose.items[idx];
    }
    if (!act && rt->pose.last_err == ZVP_POSE_ERR_DEXP_ACTIVE) {
        snprintf(buf, cap, "%s", ZVP_TR("与双重曝光互斥\n请先关闭重曝", "DExp Active\nStop DExp first", "Trùng Phơi kép\nTắt Phơi kép", "多重露光と排他\n先に多重露光を終了", "ชนกับภาพซ้อน\nปิดภาพซ้อนก่อน"));
    } else if (!it) {
        snprintf(buf, cap, "%s", ZVP_TR("SD卡 /ZVP/POSES\n放入 PNG/JPG/.zppose", "SD /ZVP/POSES\nPNG/JPG/.zppose", "SD /ZVP/POSES\nPNG/JPG/.zppose", "SD /ZVP/POSES へ\nPNG/JPG/.zppose を配置", "ใส่ PNG/JPG/.zppose ใน\nSD /ZVP/POSES"));
    } else if (it->angle_total > 1u) {
        const char *gname = it->group_name[0] ? it->group_name : it->name;
        snprintf(buf, cap, "%s\n%s (%u/%u)",
                 gname,
                 pose_angle_label(it->angle),
                 (unsigned)(it->angle_pos + 1u),
                 (unsigned)it->angle_total);
    } else {
        snprintf(buf, cap, "%s\n%s · %s",
                 it->group_name[0] ? it->group_name : it->name,
                 pose_color_label(rt->pose.cfg.color),
                 pose_alpha_label(rt->pose.cfg.alpha));
    }
}

void zvp_ui_pose_reset_state(void)
{
    zvp_ui_pose_overlay_detach();
}

#endif /* ZVP_FEAT_POSE_GUIDE */
