#include "zvp_mode_dial_view.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "src/misc/lv_area_private.h"

/* Roboto Condensed subsets with a halo font each (tools/gen_dial_font.py). */
extern const lv_font_t zvp_dial_label, zvp_dial_label_halo;     /* P A S M 1 2 3 */
extern const lv_font_t zvp_dial_value, zvp_dial_value_halo;     /* AUTO, OFF, PP1..PP10 */
extern const lv_font_t zvp_dial_caption, zvp_dial_caption_halo; /* hub captions */

/* Stock HUD language (FW 2.03 /usr/share/app/color_cmn.uxc and the rendered
 * HUD): light grey ink with a soft dark edge instead of panels, a reverse tag
 * for a selection, black 60% panels, orange only when something went wrong. */
enum {
    INK = 0xDDDDDD,      /* stock foreground; the HUD never uses pure white */
    INK_SOFT = 0xBBBBBB, /* secondary text */
    INK_DIM = 0x555555,  /* unavailable */
    KNOCKOUT = 0x000000, /* text cut out of a reverse tag */
    WARN = 0xDD5500,     /* stock orange */
    FACE = 0x000000,
    FACE_OPA = 0x99,     /* stock panel black 60% */
    HUB_OPA = 0x80,      /* over the face: black 80% */
    EDGE_OPA = 0x80,     /* dark edge outside light lines */
    RIM_WIDTH = 3,
    HUB_WIDTH = 2,
    MARGIN = 17,
};
static const char *const names[] = {"P", "A", "S", "M", "1", "2", "3", "AUTO"};
static const char *const descriptions[] = {
    "PROGRAM", "APERTURE", "SHUTTER", "MANUAL", "", "", "", "INTELLIGENT"
};

typedef struct {
    const lv_font_t *font;
    const lv_font_t *halo;
} face_t;
static const face_t LABEL = {&zvp_dial_label, &zvp_dial_label_halo};
static const face_t VALUE = {&zvp_dial_value, &zvp_dial_value_halo};
static const face_t CAPTION = {&zvp_dial_caption, &zvp_dial_caption_halo};

static const face_t *mode_face(unsigned mode)
{
    return mode == ZVP_DIAL_AUTO ? &VALUE : &LABEL;
}

static lv_area_t box(zvp_mode_dial_point_t c, int w, int h)
{
    return (lv_area_t){c.x - w, c.y - h, c.x + w - 1, c.y + h - 1};
}

/* Everything one detent draws: its text edge and, when selected, its tag. */
static lv_area_t label_area(zvp_mode_dial_point_t c, unsigned mode)
{
    return mode == ZVP_DIAL_AUTO ? box(c, 33, 15) : box(c, 20, 19);
}

static void rect(lv_layer_t *layer, lv_area_t a, int radius, uint32_t fill, lv_opa_t fill_opa,
                 int border, uint32_t edge, lv_opa_t edge_opa)
{
    if (!lv_area_is_on(&layer->_clip_area, &a)) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = radius;
    d.bg_color = lv_color_hex(fill);
    d.bg_opa = fill_opa;
    d.border_width = border;
    d.border_color = lv_color_hex(edge);
    d.border_opa = edge_opa;
    lv_draw_rect(layer, &d, &a);
}

static void dot(lv_layer_t *layer, zvp_mode_dial_point_t c, int r, uint32_t color, lv_opa_t opa)
{
    rect(layer, box(c, r, r), LV_RADIUS_CIRCLE, color, opa, 0, 0, 0);
}

/* Light text, over its dark halo when asked, centred in a. */
static void text(lv_layer_t *layer, const char *str, const face_t *face, bool halo,
                 uint32_t color, lv_opa_t opa, lv_area_t a)
{
    if (!lv_area_is_on(&layer->_clip_area, &a)) return;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = str;
    d.opa = opa;
    d.align = LV_TEXT_ALIGN_CENTER;
    a.y1 += (lv_area_get_height(&a) - lv_font_get_line_height(face->font)) / 2;
    if (halo) {
        d.font = face->halo;
        d.color = lv_color_hex(FACE);
        lv_draw_label(layer, &d, &a);
    }
    d.font = face->font;
    d.color = lv_color_hex(color);
    lv_draw_label(layer, &d, &a);
}

/* Reverse tag, as the stock HUD marks AF-C or PP1: a filled box with the text
 * knocked out of it. */
static void tag(lv_layer_t *layer, const char *str, const face_t *face, uint32_t fill,
                lv_opa_t opa, lv_area_t a, int half_h)
{
    if (!lv_area_is_on(&layer->_clip_area, &a)) return;
    zvp_mode_dial_point_t c = {(a.x1 + a.x2 + 1) / 2, (a.y1 + a.y2 + 1) / 2};
    int32_t w = lv_text_get_width(str, (uint32_t)strlen(str), face->font, 0);
    rect(layer, box(c, w / 2 + 7, half_h), 4, fill, opa, 0, 0, 0);
    text(layer, str, face, false, KNOCKOUT, opa, a);
}

/* One glyph of the camera's icon font, its box centred on c. */
static void icon(lv_layer_t *layer, const lv_font_t *font, uint32_t cp, uint32_t color,
                 lv_opa_t opa, zvp_mode_dial_point_t c)
{
    lv_font_glyph_dsc_t g;
    if (!lv_font_get_glyph_dsc(font, &g, cp, 0) || !g.box_w || !g.box_h) return;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.color = lv_color_hex(color);
    d.opa = opa;
    lv_point_t p = {c.x - g.ofs_x - g.box_w / 2,
                    c.y - lv_font_get_line_height(font) + font->base_line + g.box_h / 2 + g.ofs_y};
    lv_draw_character(layer, &d, &p, cp);
}

/* The partial buffer is transparent when the dial is the only overlay. Fill
 * interior strips directly, leaving borders and mixed layers to LVGL. */
static bool fill_interior(lv_layer_t *layer, zvp_mode_dial_point_t c, int r)
{
    if (!layer->draw_buf || layer->parent || layer->draw_task_head ||
        layer->color_format != LV_COLOR_FORMAT_ARGB8888 ||
        layer->draw_buf->header.stride % sizeof(uint32_t)) return false;
    const lv_area_t *a = &layer->_clip_area;
    int x = LV_MAX(c.x - a->x1, a->x2 + 1 - c.x);
    int y = LV_MAX(c.y - a->y1, a->y2 + 1 - c.y);
    /* Leave the rim and one antialiasing pixel to LVGL on partial redraws. */
    const int interior = r - RIM_WIDTH - 1;
    if (x*x + y*y > interior * interior) return false;
    for (int row = a->y1; row <= a->y2; ++row) {
        uint32_t *dst = (uint32_t *)(layer->draw_buf->data +
                        (row - layer->buf_area.y1) * layer->draw_buf->header.stride);
        dst += a->x1 - layer->buf_area.x1;
        for (int col = a->x1; col <= a->x2; ++col) *dst++ = ((uint32_t)FACE_OPA << 24u) | FACE;
    }
    return true;
}

static void triangle(lv_layer_t *layer, int cx, int top, int half_w, int bottom,
                     uint32_t color, lv_opa_t opa)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opa;
    d.p[0] = (lv_point_precise_t){cx - half_w, top};
    d.p[1] = (lv_point_precise_t){cx + half_w, top};
    d.p[2] = (lv_point_precise_t){cx, bottom};
    lv_draw_triangle(layer, &d);
}

/* Fixed index above the ring, with the stock dark edge. */
static void index_mark(lv_layer_t *layer, zvp_mode_dial_point_t c, int r)
{
    if (layer->_clip_area.y1 > c.y - r) return;
    triangle(layer, c.x, c.y - r - 16, 11, c.y - r - 1, FACE, EDGE_OPA);
    triangle(layer, c.x, c.y - r - 15, 9, c.y - r - 3, INK, LV_OPA_COVER);
}

static void draw_dial(lv_event_t *event)
{
    zvp_mode_dial_view_t *v = lv_event_get_user_data(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    const zvp_mode_dial_layout_t *layout = &v->layout;
    const zvp_mode_dial_point_t c = layout->center;
    int r = layout->radius;
    bool direct = v->standalone && fill_interior(layer, c, r);
    v->direct_draw |= direct;
    if (!direct) {
        /* Draw the rim inward so the dark edge and index stay fixed. */
        rect(layer, box(c, r, r), LV_RADIUS_CIRCLE, FACE, FACE_OPA, RIM_WIDTH, INK, LV_OPA_COVER);
        rect(layer, box(c, r + 1, r + 1), LV_RADIUS_CIRCLE, FACE, LV_OPA_TRANSP, 1, FACE, EDGE_OPA);
    }
    index_mark(layer, c, r);

    const uint32_t mark = v->phase == ZVP_DIAL_REJECTED ? WARN : INK;
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i) {
        const zvp_mode_dial_mark_t *m = &layout->modes[i];
        lv_area_t a = label_area(m->label, i);
        if (lv_area_is_on(&layer->_clip_area, &a)) {
            if (!m->writable) {
                text(layer, names[i], mode_face(i), false, INK_DIM, LV_OPA_COVER, a);
            } else if (m->selected) {
                tag(layer, names[i], mode_face(i), mark, LV_OPA_COVER, a,
                    i == ZVP_DIAL_AUTO ? 12 : 16);
            } else {
                text(layer, names[i], mode_face(i), true, INK, LV_OPA_COVER, a);
            }
        }
        lv_area_t at = box(m->marker, 5, 5);
        if (m->active && lv_area_is_on(&layer->_clip_area, &at))
            dot(layer, m->marker, 3, INK, LV_OPA_COVER);
    }

    unsigned mode = (unsigned)v->candidate;
    lv_area_t hub = box(c, 50, 50);
    if (mode >= ZVP_DIAL_MODE_COUNT || !lv_area_is_on(&layer->_clip_area, &hub)) return;
    rect(layer, box(c, 49, 49), LV_RADIUS_CIRCLE, FACE, HUB_OPA, HUB_WIDTH, INK_DIM, LV_OPA_COVER);
    const bool rejected = v->phase == ZVP_DIAL_REJECTED;
    text(layer, names[mode], mode_face(mode), false, rejected ? WARN : INK, LV_OPA_COVER,
         box((zvp_mode_dial_point_t){c.x, c.y - 10}, 42, 19));
    const char *detail = rejected ? "NOT SET" :
                         v->phase == ZVP_DIAL_APPLYING ? "SETTING" :
                         v->phase == ZVP_DIAL_CONFIRMED ? "SET" : v->hub_detail[mode];
    text(layer, detail, &CAPTION, false, rejected ? WARN : INK_SOFT, LV_OPA_COVER,
         box((zvp_mode_dial_point_t){c.x, c.y + 16}, 46, 10));
}

/* Picture Profile strip: values slide under a fixed pointer, like the stock
 * exposure guide. The value under it is a reverse tag (the camera's own PP
 * tag when its icon font loaded), the camera's current PP carries a dot. */
static const char *const pp_names[ZVP_DIAL_PP_TOP + 1] = {
    "OFF", "PP1", "PP2", "PP3", "PP4", "PP5", "PP6", "PP7", "PP8", "PP9", "PP10"
};
/* Sony_DI_Icons.ttf (FW 2.03): the HUD's PP1..PP10 tags. */
static const uint32_t pp_icons[ZVP_DIAL_PP_TOP + 1] = {
    0, 0xE1ED, 0xE1EE, 0xE1EF, 0xE1F0, 0xE1F1, 0xE1F2, 0xE503, 0xE568, 0xE569, 0xE5AB
};

static void draw_strip(lv_event_t *event)
{
    zvp_mode_dial_view_t *v = lv_event_get_user_data(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t frame;
    lv_obj_get_coords(v->strip, &frame);
    const int cx = (frame.x1 + frame.x2 + 1) / 2;
    const int cy = frame.y1 + ZVP_DIAL_STRIP_H / 2;

    /* Opaque: the strip sits on the stock bottom info row, which must not
     * show through the values. */
    rect(layer, frame, 4, FACE, LV_OPA_COVER, 0, 0, 0);

    if (v->strip_value < 0) {
        text(layer, "PP --", &VALUE, false, INK_DIM, LV_OPA_COVER,
             box((zvp_mode_dial_point_t){cx, cy}, 40, 15));
        return;
    }
    triangle(layer, cx, frame.y1 + 1, 6, frame.y1 + 7, INK, LV_OPA_COVER);

    const uint32_t mark = v->phase == ZVP_DIAL_REJECTED ? WARN : INK;
    const int reach = ZVP_DIAL_STRIP_W / 2 - 38;
    for (int i = 0; i <= ZVP_DIAL_PP_TOP; ++i) {
        int32_t offset = (i * 1000 - v->strip_pos) * ZVP_DIAL_STRIP_GAP / 1000;
        int32_t distance = offset < 0 ? -offset : offset;
        if (distance > reach) continue;
        /* Fade the outer values instead of cutting them at the edge. */
        lv_opa_t opa = distance <= reach - 70 ? LV_OPA_COVER
                       : (lv_opa_t)(LV_OPA_COVER * (reach - distance) / 70);
        zvp_mode_dial_point_t at = {cx + offset, cy};
        lv_area_t a = box(at, 40, 15);
        if (i == v->strip_actual) {
            dot(layer, (zvp_mode_dial_point_t){at.x, frame.y2 - 4}, 2, INK, opa);
        } else {
            rect(layer, (lv_area_t){at.x, frame.y2 - 6, at.x, frame.y2 - 3}, 0, INK_DIM, opa,
                 0, 0, 0);
        }
        if (distance >= ZVP_DIAL_STRIP_GAP / 2) {
            text(layer, pp_names[i], &VALUE, false, v->strip_enabled ? INK_SOFT : INK_DIM, opa, a);
        } else if (!v->strip_enabled) {
            /* The detent takes no PP from the strip: an empty tag. */
            int32_t w = lv_text_get_width(pp_names[i], (uint32_t)strlen(pp_names[i]),
                                          &zvp_dial_value, 0);
            rect(layer, box(at, w / 2 + 7, 13), 4, FACE, LV_OPA_TRANSP, 1, INK_DIM, opa);
            text(layer, pp_names[i], &VALUE, false, INK_DIM, opa, a);
        } else if (v->icons && pp_icons[i]) {
            icon(layer, v->icons, pp_icons[i], mark, opa, at);
        } else {
            tag(layer, pp_names[i], &VALUE, mark, opa, a, 13);
        }
    }
}

bool zvp_mode_dial_view_load_icons(zvp_mode_dial_view_t *v, const char *path)
{
#if LV_USE_TINY_TTF
    if (v->icons_tried) return v->icons != NULL;
    v->icons_tried = true;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    /* lseek, not fstat: the time64 toolchain binds fstat to GLIBC_2.34, which the
     * camera's glibc 2.11.2 does not have. */
    off_t end = lseek(fd, 0, SEEK_END);
    uint8_t *data = NULL;
    size_t size = 0;
    if (end >= 12 && (uint64_t)end <= ZVP_DIAL_ICON_FONT_MAX && lseek(fd, 0, SEEK_SET) == 0) {
        size = (size_t)end;
        data = malloc(size);
        size_t got = 0;
        while (data && got < size) {
            ssize_t n = read(fd, data + got, size - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        if (got != size) {
            free(data);
            data = NULL;
        }
    }
    close(fd);
    /* TrueType outlines (sfnt version 1.0), the format tiny_ttf reads. */
    if (!data || data[0] != 0 || data[1] != 1 || data[2] != 0 || data[3] != 0) {
        free(data);
        return false;
    }
    lv_font_t *font = lv_tiny_ttf_create_data_ex(data, size, ZVP_DIAL_ICON_FONT_PX,
                                                 LV_FONT_KERNING_NONE, ZVP_DIAL_PP_TOP + 4);
    if (!font) {
        free(data);
        return false;
    }
    /* Another firmware may place other glyphs here: require ten tag-shaped boxes. */
    for (int pp = 1; pp <= ZVP_DIAL_PP_TOP; ++pp) {
        lv_font_glyph_dsc_t g;
        if (!lv_font_get_glyph_dsc(font, &g, pp_icons[pp], 0) || g.box_h < 18 ||
            g.box_h > ZVP_DIAL_STRIP_H - 14 || g.box_w < g.box_h * 3 / 2 ||
            g.box_w > ZVP_DIAL_STRIP_GAP) {
            lv_tiny_ttf_destroy(font);
            free(data);
            return false;
        }
    }
    v->icons = font;
    v->icon_data = data;
    return true;
#else
    (void)path;
    v->icons_tried = true;
    return false;
#endif
}

void zvp_mode_dial_view_init(zvp_mode_dial_view_t *v, lv_obj_t *screen)
{
    *v = (zvp_mode_dial_view_t){.candidate = ZVP_DIAL_MODE_UNKNOWN,
                                .strip_value = ZVP_DIAL_PP_UNSET,
                                .strip_actual = ZVP_DIAL_PP_UNSET};
    v->panel = lv_obj_create(screen);
    lv_obj_remove_style_all(v->panel);
    lv_obj_clear_flag(v->panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(v->panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(v->panel, draw_dial, LV_EVENT_DRAW_MAIN, v);

    v->strip = lv_obj_create(screen);
    lv_obj_remove_style_all(v->strip);
    lv_obj_clear_flag(v->strip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(v->strip, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(v->strip, ZVP_DIAL_STRIP_W, ZVP_DIAL_STRIP_H);
    lv_obj_add_event_cb(v->strip, draw_strip, LV_EVENT_DRAW_MAIN, v);
}

void zvp_mode_dial_view_hide(zvp_mode_dial_view_t *v)
{
    lv_obj_add_flag(v->panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(v->strip, LV_OBJ_FLAG_HIDDEN);
    v->strip_shown = false;
}

void zvp_mode_dial_view_raise(zvp_mode_dial_view_t *v)
{
    lv_obj_move_to_index(v->panel, -1);
    lv_obj_move_to_index(v->strip, -1);
}

static void sync_strip(zvp_mode_dial_view_t *v, const zvp_mode_dial_t *dial, uint64_t now_ms,
                       int32_t width, int32_t height, bool phase_changed)
{
    if (!dial->pp_strip) {
        if (v->strip_shown) lv_obj_add_flag(v->strip, LV_OBJ_FLAG_HIDDEN);
        v->strip_shown = false;
        return;
    }
    bool enabled = zvp_mode_dial_pp_enabled(dial);
    int value = zvp_mode_dial_pp_value(dial);
    int32_t pos = value >= 0 ? zvp_mode_dial_pp_position(dial, now_ms) : 0;
    if (!v->strip_shown) {
        lv_obj_set_pos(v->strip, (width - ZVP_DIAL_STRIP_W) / 2,
                       height - ZVP_DIAL_STRIP_BOTTOM - ZVP_DIAL_STRIP_H);
        lv_obj_remove_flag(v->strip, LV_OBJ_FLAG_HIDDEN);
    }
    if (!v->strip_shown || phase_changed || enabled != v->strip_enabled ||
        value != v->strip_value || dial->pp_actual != v->strip_actual || pos != v->strip_pos) {
        lv_obj_invalidate(v->strip);
    }
    v->strip_shown = true;
    v->strip_enabled = enabled;
    v->strip_value = (int8_t)value;
    v->strip_actual = dial->pp_actual;
    v->strip_pos = pos;
}

void zvp_mode_dial_view_set_scenes(zvp_mode_dial_view_t *v,
                                  const zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT])
{
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i) {
        int pp = scenes[i].picture_profile;
        char *detail = v->hub_detail[i];
        if (pp == ZVP_DIAL_PP_KEEP) snprintf(detail, ZVP_DIAL_CAPTION_MAX, "%s", descriptions[i]);
        else if (pp == ZVP_DIAL_PP_OFF) snprintf(detail, ZVP_DIAL_CAPTION_MAX, "M / PP OFF");
        else snprintf(detail, ZVP_DIAL_CAPTION_MAX, "M / PP%d", pp);
    }
    v->layout_ready = false;
}

/* Repaint the union of the old and new bounds of each moving glyph. LVGL
 * clips every draw to the invalidated region, including any overlapping hub. */
static void dirty_pair(lv_obj_t *panel, lv_area_t a, lv_area_t b)
{
    lv_area_t both;
    lv_area_join(&both, &a, &b);
    lv_obj_invalidate_area(panel, &both);
}

void zvp_mode_dial_view_sync(zvp_mode_dial_view_t *v, const zvp_mode_dial_t *dial,
                             uint64_t now_ms, int32_t width, int32_t height)
{
    zvp_mode_dial_layout_t next;
    if (!zvp_mode_dial_layout(dial, now_ms, width, height, &next)) {
        zvp_mode_dial_view_hide(v);
        v->layout_ready = false;
        return;
    }
    sync_strip(v, dial, now_ms, width, height,
               v->phase != dial->phase || lv_obj_has_flag(v->panel, LV_OBJ_FLAG_HIDDEN));
    const zvp_mode_dial_layout_t *prev = &v->layout;
    bool resize = !v->layout_ready || next.radius != prev->radius ||
                  next.center.x != prev->center.x || next.center.y != prev->center.y;
    if (resize) {
        int e = next.radius + MARGIN;
        lv_obj_set_size(v->panel, 2*e, 2*e);
        lv_obj_set_pos(v->panel, next.center.x - e, next.center.y - e);
    }
    if (resize || lv_obj_has_flag(v->panel, LV_OBJ_FLAG_HIDDEN) || v->phase != dial->phase) {
        lv_obj_remove_flag(v->panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(v->panel);
    } else {
        for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i) {
            const zvp_mode_dial_mark_t *a = &prev->modes[i], *b = &next.modes[i];
            /* A final fraction of a degree can round to identical glyph
             * coordinates. Publish the exact stop once for the compositor. */
            bool landed = b->selected && !dial->moving &&
                          next.rotation_mdeg != prev->rotation_mdeg &&
                          next.rotation_mdeg == dial->rotation_target_mdeg;
            if (landed || a->label.x != b->label.x || a->label.y != b->label.y ||
                a->selected != b->selected || a->writable != b->writable)
                dirty_pair(v->panel, label_area(a->label, i), label_area(b->label, i));
            if (a->active != b->active || (b->active &&
                (a->marker.x != b->marker.x || a->marker.y != b->marker.y)))
                dirty_pair(v->panel, box(a->marker, 5, 5), box(b->marker, 5, 5));
        }
        if (v->candidate != dial->candidate) {
            lv_area_t hub = box(next.center, 50, 50);
            lv_obj_invalidate_area(v->panel, &hub);
        }
    }
    v->direct_draw = false;
    v->layout = next;
    v->layout_ready = true;
    v->phase = dial->phase;
    v->candidate = dial->candidate;
}
