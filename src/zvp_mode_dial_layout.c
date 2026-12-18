#include "zvp_mode_dial_layout.h"

/* No libm: the camera's glibc lacks newer versioned math symbols (see zvp_color_cal.c). */
int32_t zvp_mode_dial_round(double v)
{
    return v >= 0.0 ? (int32_t)(v + 0.5) : (int32_t)(v - 0.5);
}

void zvp_mode_dial_sin_cos(int32_t angle_mdeg, double *out_sin, double *out_cos)
{
    int32_t a = angle_mdeg % 360000;
    if (a < 0) {
        a += 360000;
    }
    int32_t quadrant = a / 90000;
    int32_t local = a % 90000;
    bool swap = local > 45000;
    if (swap) {
        local = 90000 - local;
    }
    /* Taylor series on |x| <= pi/4: the 13th-order term is below 1e-11. */
    double x = (double)local * (3.14159265358979323846 / 180000.0);
    double x2 = x * x;
    double s = x;
    double c = 1.0;
    double ts = x;
    double tc = 1.0;
    for (int n = 1; n <= 6; ++n) {
        ts *= -x2 / (double)((2 * n) * (2 * n + 1));
        tc *= -x2 / (double)((2 * n - 1) * (2 * n));
        s += ts;
        c += tc;
    }
    if (swap) {
        double t = s;
        s = c;
        c = t;
    }
    switch (quadrant) {
    case 0: *out_sin = s; *out_cos = c; break;
    case 1: *out_sin = c; *out_cos = -s; break;
    case 2: *out_sin = -s; *out_cos = -c; break;
    default: *out_sin = -c; *out_cos = s; break;
    }
}

static zvp_mode_dial_point_t rounded_point(zvp_mode_dial_point_t center, int32_t radius,
                                          double x, double y)
{
    return (zvp_mode_dial_point_t){
        .x = center.x + zvp_mode_dial_round(radius * x),
        .y = center.y + zvp_mode_dial_round(radius * y),
    };
}

bool zvp_mode_dial_layout(const zvp_mode_dial_t *dial, uint64_t now_ms,
                          int32_t width, int32_t height, zvp_mode_dial_layout_t *layout)
{
    *layout = (zvp_mode_dial_layout_t){0};
    if (dial->phase == ZVP_DIAL_HIDDEN || width <= 0 || height <= 0) {
        return false;
    }

    int32_t shorter = width < height ? width : height;
    layout->center = (zvp_mode_dial_point_t){width / 2, height / 2};
    layout->radius = shorter * 11 / 40;

    /* All eight detents are always drawn, 45 degrees apart, the candidate under the
     * fixed pointer at 12 o'clock. T turns the disc clockwise, bringing up the next
     * detent from the left. */
    int32_t angle = zvp_mode_dial_rotation(dial, now_ms);
    int32_t step = ZVP_DIAL_STEP_MDEG;
    layout->rotation_mdeg = angle;
    layout->step_mdeg = step;
    for (unsigned mode = 0; mode < ZVP_DIAL_MODE_COUNT; ++mode) {
        zvp_mode_dial_mark_t *mark = &layout->modes[mode];
        double x;
        double y;
        zvp_mode_dial_sin_cos(angle, &x, &y);
        y = -y;
        mark->present = true;
        mark->writable = (dial->writable & ZVP_DIAL_MODE_BIT(mode)) != 0;
        mark->selected = mark->writable && mode == (unsigned)dial->candidate;
        mark->active = mode == (unsigned)dial->actual;
        mark->angle_mdeg = angle;
        mark->label = rounded_point(layout->center, layout->radius * 70 / 100, x, y);
        mark->marker = rounded_point(layout->center, layout->radius * 43 / 100, x, y);
        angle -= step;
    }
    return true;
}
