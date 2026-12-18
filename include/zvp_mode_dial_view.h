#ifndef ZVP_MODE_DIAL_VIEW_H
#define ZVP_MODE_DIAL_VIEW_H

#include "lvgl.h"
#include "zvp_mode_dial_driver.h"
#include "zvp_mode_dial_layout.h"

#define ZVP_DIAL_CAPTION_MAX 12

/* Picture Profile strip along the bottom edge, shown with a center-key session. */
#define ZVP_DIAL_STRIP_W 520
/* y 428-476 on 640x480: covers the stock exposure/ISO row (y ~440-468)
 * and stays clear of the dial-function icons above it (y ~385-425). */
#define ZVP_DIAL_STRIP_H 48
#define ZVP_DIAL_STRIP_BOTTOM 4
#define ZVP_DIAL_STRIP_GAP 86

/* The camera's own icon font. Read at run time and never stored in the
 * plug-in: the strip shows the stock HUD's PP1..PP10 tags from it. */
#define ZVP_DIAL_ICON_FONT_PATH "/usr/share/app/Sony_DI_Icons.ttf"
#define ZVP_DIAL_ICON_FONT_PX 32
#define ZVP_DIAL_ICON_FONT_MAX (4u * 1024u * 1024u)

typedef struct {
    lv_obj_t *panel;
    lv_obj_t *strip;
    /* Stable strings for LVGL's queued label draws. */
    char hub_detail[ZVP_DIAL_MODE_COUNT][ZVP_DIAL_CAPTION_MAX];
    zvp_mode_dial_layout_t layout;
    zvp_mode_dial_phase_t phase;
    zvp_mode_dial_mode_t candidate;
    bool layout_ready;
    bool standalone;
    bool direct_draw;
    /* Strip as last drawn. */
    bool strip_shown;
    bool strip_enabled;
    int8_t strip_value;  /* PP under the pointer, or ZVP_DIAL_PP_UNSET */
    int8_t strip_actual; /* camera PP, marked with a dot */
    int32_t strip_pos;   /* slot x 1000 */
    /* Stock PP tags, or NULL: the strip then draws its own reverse tags. */
    lv_font_t *icons;
    void *icon_data;
    bool icons_tried;
} zvp_mode_dial_view_t;

/* Create and sync on the existing LVGL drawing thread and transparent screen. */
void zvp_mode_dial_view_init(zvp_mode_dial_view_t *view, lv_obj_t *screen);
/* Use the same scene captions in the camera overlay and the host demo. */
void zvp_mode_dial_view_set_scenes(zvp_mode_dial_view_t *view,
                                  const zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT]);
void zvp_mode_dial_view_sync(zvp_mode_dial_view_t *view, const zvp_mode_dial_t *dial,
                             uint64_t now_ms, int32_t width, int32_t height);
/* Hide the disc and the strip, e.g. while the plug-in menu covers them. */
void zvp_mode_dial_view_hide(zvp_mode_dial_view_t *view);
/* Keep both overlays above other plug-in layers. */
void zvp_mode_dial_view_raise(zvp_mode_dial_view_t *view);
/* Try once to read the icon font at path (on the LVGL thread, while the dial is
 * hidden). Every PP tag must be present and tag-shaped, else the strip keeps
 * its own tags. Returns whether the stock tags are in use. */
bool zvp_mode_dial_view_load_icons(zvp_mode_dial_view_t *view, const char *path);

#endif
