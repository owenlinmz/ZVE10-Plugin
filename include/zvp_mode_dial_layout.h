#ifndef ZVP_MODE_DIAL_LAYOUT_H
#define ZVP_MODE_DIAL_LAYOUT_H

#include "zvp_mode_dial.h"

typedef struct {
    int32_t x;
    int32_t y;
} zvp_mode_dial_point_t;

typedef struct {
    bool present;
    bool writable; /* the backend can apply this detent; others are drawn dimmed */
    bool selected;
    bool active;
    int32_t angle_mdeg;
    zvp_mode_dial_point_t label;
    zvp_mode_dial_point_t marker;
} zvp_mode_dial_mark_t;

typedef struct {
    zvp_mode_dial_point_t center;
    int32_t radius;
    int32_t rotation_mdeg;
    int32_t step_mdeg;
    zvp_mode_dial_mark_t modes[ZVP_DIAL_MODE_COUNT];
} zvp_mode_dial_layout_t;

bool zvp_mode_dial_layout(const zvp_mode_dial_t *dial, uint64_t now_ms,
                          int32_t width, int32_t height, zvp_mode_dial_layout_t *layout);

/* libm-free helpers shared with the view (0 mdeg = up, clockwise positive). */
void zvp_mode_dial_sin_cos(int32_t angle_mdeg, double *out_sin, double *out_cos);
int32_t zvp_mode_dial_round(double v);

#endif
