#include "zvp_mode_dial.h"

enum {
    ROCKER_LEVEL = ZVP_DIAL_LEVER_MAX_LEVEL + 1,
    ROCKER_MDEG_PER_MS = 90,
    FULL_TURN_MDEG = ZVP_DIAL_STEP_MDEG * ZVP_DIAL_MODE_COUNT,
    ROCKER_CYCLE_MS = FULL_TURN_MDEG / ROCKER_MDEG_PER_MS,
};

_Static_assert(ROCKER_CYCLE_MS * ROCKER_MDEG_PER_MS == FULL_TURN_MDEG,
               "a complete turn must take an integral number of milliseconds");

void zvp_mode_dial_check_cadence(zvp_mode_dial_cadence_t *c,
                                 uint64_t interval_ms, uint64_t work_ms, bool fast_active)
{
    if (c->backed_off) return;
    if (!c->fast) {
        /* Three consecutive 30 Hz frames with enough time left for Sony's
         * compositor. Back-to-back catch-up ticks do not count. */
        if (!fast_active && interval_ms >= 24u && interval_ms <= 40u && work_ms <= 7u) {
            if (++c->streak == 3u) {
                c->fast = true;
                c->streak = 0;
            }
        } else {
            c->streak = 0;
        }
    } else if (fast_active) {
        ++c->fast_frames;
        /* The first interval still belongs to the old rate. Revert for the
         * rest of this hold on overload, without oscillating between rates. */
        if (c->fast_frames > 1 && (interval_ms > 25u || work_ms > 11u)) {
            if (++c->streak >= 2u || interval_ms > 42u) {
                c->fast = false;
                c->backed_off = true;
            }
        } else {
            c->streak = 0;
        }
    }
}

static int8_t pp_or_unset(int pp)
{
    return pp >= 0 && pp <= ZVP_DIAL_PP_TOP ? (int8_t)pp : (int8_t)ZVP_DIAL_PP_UNSET;
}

static bool read_actual(zvp_mode_dial_t *dial, const zvp_mode_dial_backend_t *backend)
{
    zvp_mode_dial_reading_t reading = {.active = ZVP_DIAL_MODE_UNKNOWN};
    if (!backend || !backend->read || !backend->read(backend->user, &reading) ||
        (unsigned)reading.active >= ZVP_DIAL_MODE_COUNT) {
        dial->actual = ZVP_DIAL_MODE_UNKNOWN;
        dial->exact = false;
        dial->pp_actual = ZVP_DIAL_PP_UNSET;
        dial->pp_writable = 0;
        return false;
    }

    dial->actual = reading.active;
    dial->exact = reading.exact;
    dial->writable = (uint8_t)(reading.writable & ZVP_DIAL_ALL_MODES);
    dial->pp_actual = reading.pp_known ? pp_or_unset(reading.pp) : (int8_t)ZVP_DIAL_PP_UNSET;
    dial->pp_writable = dial->pp_actual >= 0 ? (uint16_t)(reading.pp_writable & ZVP_DIAL_PP_ALL) : 0u;
    dial->pp_modes = (uint8_t)(reading.pp_modes & ZVP_DIAL_ALL_MODES);
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i) {
        dial->preset_pp[i] = (reading.preset_modes & ZVP_DIAL_MODE_BIT(i))
                             ? pp_or_unset(reading.preset_pp[i]) : (int8_t)ZVP_DIAL_PP_UNSET;
    }
    return true;
}

static uint8_t direction_bit(int direction)
{
    if (direction == -1) {
        return 1u;
    }
    return direction == 1 ? 2u : 0u;
}

static void stop_motion(zvp_mode_dial_t *dial)
{
    dial->held = 0;
    dial->wheel = false;
    dial->repeat_direction = 0;
    dial->moving = false;
    dial->lever_level[0] = dial->lever_level[1] = 0;
    dial->presented[0].at_ms = dial->presented[1].at_ms = 0;
}

static void hide(zvp_mode_dial_t *dial)
{
    dial->phase = ZVP_DIAL_HIDDEN;
    dial->candidate = ZVP_DIAL_MODE_UNKNOWN;
    stop_motion(dial);
    dial->snapping = false;
    dial->released = false;
    dial->late_mode = ZVP_DIAL_MODE_UNKNOWN;
    dial->pp_strip = false;
    dial->pp_user = ZVP_DIAL_PP_UNSET;
    dial->late_pp = ZVP_DIAL_PP_UNSET;
}

/* Keep the dial on screen briefly so the user sees that nothing changed. */
static void reject(zvp_mode_dial_t *dial, uint64_t now_ms)
{
    dial->phase = ZVP_DIAL_REJECTED;
    dial->phase_at_ms = now_ms;
    stop_motion(dial);
    dial->released = false;
    dial->late_mode = ZVP_DIAL_MODE_UNKNOWN;
    dial->late_pp = ZVP_DIAL_PP_UNSET;
}

static uint64_t elapsed_ms(uint64_t now_ms, uint64_t event_ms)
{
    return now_ms >= event_ms ? now_ms - event_ms : 0;
}

void zvp_mode_dial_init(zvp_mode_dial_t *dial)
{
    *dial = (zvp_mode_dial_t){
        .actual = ZVP_DIAL_MODE_UNKNOWN,
        .candidate = ZVP_DIAL_MODE_UNKNOWN,
        .apply_timeout_ms = ZVP_DIAL_TIMEOUT_MS,
        .late_mode = ZVP_DIAL_MODE_UNKNOWN,
        .pp_actual = ZVP_DIAL_PP_UNSET,
        .pp_user = ZVP_DIAL_PP_UNSET,
        .late_pp = ZVP_DIAL_PP_UNSET,
    };
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i) {
        dial->preset_pp[i] = ZVP_DIAL_PP_UNSET;
    }
}

void zvp_mode_dial_set_context(zvp_mode_dial_t *dial,
                               zvp_mode_dial_context_t context, uint32_t generation)
{
    if (dial->context == context && dial->generation == generation) {
        return;
    }
    hide(dial);
    dial->actual = ZVP_DIAL_MODE_UNKNOWN;
    dial->exact = false;
    dial->writable = 0;
    dial->context = context;
    dial->generation = generation;
}

/* Give the disc and strip the same slide. f(t) = t + t²(1-t) starts
 * immediately, covers 62.5% at halfway and arrives at rest. The old cubic
 * ease-out had already covered 87.5% at halfway. */
static int32_t wheel_slide(int32_t from, int32_t to, uint64_t elapsed)
{
    if (from == to || elapsed >= ZVP_DIAL_WHEEL_STEP_MS) return to;
    const int64_t t = (int64_t)elapsed;
    const int64_t d = ZVP_DIAL_WHEEL_STEP_MS;
    return from + (int32_t)(((int64_t)to - from) * t * (d*d + t*(d-t)) / (d*d*d));
}

bool zvp_mode_dial_wheel_animating(const zvp_mode_dial_t *dial, uint64_t now_ms)
{
    if (!dial->wheel || dial->phase != ZVP_DIAL_SELECTING) return false;
    return (dial->rotation_from_mdeg != dial->rotation_target_mdeg &&
            elapsed_ms(now_ms, dial->animated_at_ms) < dial->animation_ms) ||
           (dial->pp_strip && dial->pp_from_milli != dial->pp_target_milli &&
            elapsed_ms(now_ms, dial->pp_animated_at_ms) < ZVP_DIAL_WHEEL_STEP_MS);
}

int32_t zvp_mode_dial_rotation(const zvp_mode_dial_t *dial, uint64_t now_ms)
{
    if (dial->moving) {
        return dial->position_mdeg;
    }
    uint64_t elapsed = elapsed_ms(now_ms, dial->animated_at_ms);
    if (elapsed >= dial->animation_ms) {
        return dial->rotation_target_mdeg;
    }
    if (dial->wheel) {
        return wheel_slide(dial->rotation_from_mdeg, dial->rotation_target_mdeg, elapsed);
    }
    int64_t duration = dial->animation_ms;
    int64_t delta = dial->rotation_target_mdeg - dial->rotation_from_mdeg;
    if (dial->snapping) {
        /* Start and end at rest without overshooting the selected stop. */
        int64_t t = elapsed;
        return dial->rotation_from_mdeg +
               (int32_t)(delta * t * t * (3 * duration - 2 * t) /
                         (duration * duration * duration));
    }
    int64_t remaining = dial->animation_ms - elapsed;
    return dial->rotation_target_mdeg -
           (int32_t)(delta * remaining * remaining * remaining / (duration * duration * duration));
}

static zvp_mode_dial_mode_t angle_mode(int32_t detent)
{
    int mode = detent % ZVP_DIAL_MODE_COUNT;
    return (zvp_mode_dial_mode_t)((mode + ZVP_DIAL_MODE_COUNT) % ZVP_DIAL_MODE_COUNT);
}

/* Find the next writable center strictly beyond angle in the given direction. */
static int32_t next_center(uint8_t writable, int32_t angle, int direction)
{
    int32_t detent = angle / ZVP_DIAL_STEP_MDEG;
    const int32_t remainder = angle % ZVP_DIAL_STEP_MDEG;
    if (!remainder || remainder * direction > 0) {
        detent += direction;
    }
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT; ++i, detent += direction) {
        if (writable & ZVP_DIAL_MODE_BIT(angle_mode(detent))) {
            return detent * ZVP_DIAL_STEP_MDEG;
        }
    }
    return angle;
}

static int32_t nearest_center(const zvp_mode_dial_t *dial, int direction)
{
    int32_t angle = dial->position_mdeg;
    if (angle % ZVP_DIAL_STEP_MDEG == 0 &&
        (dial->writable & ZVP_DIAL_MODE_BIT(angle_mode(angle / ZVP_DIAL_STEP_MDEG)))) {
        return angle;
    }
    int32_t before = next_center(dial->writable, angle, -direction);
    int32_t after = next_center(dial->writable, angle, direction);
    return (angle - before) * direction <= (after - angle) * direction ? before : after;
}

static void advance_rocker(zvp_mode_dial_t *dial, int direction, uint64_t elapsed)
{
    /* Count complete turns without multiplying an unbounded time by the speed. */
    uint64_t crossed = 0;
    uint64_t cycles = elapsed / ROCKER_CYCLE_MS;
    if (cycles) {
        uint8_t writable = dial->writable;
        while (writable) {
            writable &= (uint8_t)(writable - 1u);
            crossed += cycles;
        }
    }
    int32_t travel = (int32_t)(elapsed % ROCKER_CYCLE_MS) * ROCKER_MDEG_PER_MS;
    int32_t angle = dial->position_mdeg + direction * travel;
    int32_t center = nearest_center(dial, direction);
    for (int32_t next = next_center(dial->writable, center, direction);
         (angle - (center + next) / 2) * direction > 0;
         next = next_center(dial->writable, center, direction)) {
        center = next;
        ++crossed;
    }
    dial->position_mdeg = angle % FULL_TURN_MDEG;
    dial->candidate = angle_mode(center / ZVP_DIAL_STEP_MDEG);
    uint64_t detents = dial->detents + crossed;
    dial->detents = detents > UINT32_MAX ? UINT32_MAX : (uint32_t)detents;
}

static void advance_motion(zvp_mode_dial_t *dial, uint64_t now_ms)
{
    if (!dial->moving) {
        return;
    }
    uint64_t elapsed = elapsed_ms(now_ms, dial->motion_at_ms);
    dial->motion_at_ms = now_ms;
    if ((dial->writable & (dial->writable - 1u)) == 0u) {
        return;
    }
    int direction = dial->repeat_direction;
    int32_t level = dial->lever_level[direction > 0];
    if (level == ROCKER_LEVEL) {
        advance_rocker(dial, direction, elapsed);
        return;
    }
    /* Limit catch-up after a blocked UI thread. */
    if (elapsed > 120u) {
        elapsed = 120u;
    }
    int32_t speed = 48 + 6 * (level - 1) * (level - 1);
    const int32_t brake_mdeg = 8000;
    while (elapsed) {
        int32_t dt = elapsed > 8u ? 8 : (int32_t)elapsed;
        int32_t angle = dial->position_mdeg;
        int32_t near = nearest_center(dial, direction);
        int32_t distance = angle >= near ? angle - near : near - angle;
        int32_t eased = speed;
        if (distance < brake_mdeg) {
            eased -= speed * (brake_mdeg - distance) / (3 * brake_mdeg);
        }
        dial->position_mdeg = (angle + direction * eased * dt) % 360000;
        const int32_t center = nearest_center(dial, direction);
        zvp_mode_dial_mode_t candidate = angle_mode(center / ZVP_DIAL_STEP_MDEG);
        if (candidate != dial->candidate) {
            dial->candidate = candidate;
            ++dial->detents;
        }
        elapsed -= (uint64_t)dt;
    }
}

static void snap_motion(zvp_mode_dial_t *dial, uint64_t now_ms)
{
    advance_motion(dial, now_ms);
    if (dial->lever_level[dial->repeat_direction > 0] == ROCKER_LEVEL) {
        /* A slow refresh can move the internal angle ahead of the pose the
         * operator saw. The last submitted pose before release selects the stop. */
        for (unsigned i = 0; i < 2; i++) {
            zvp_mode_dial_pose_t pose = dial->presented[i];
            if (pose.at_ms && pose.at_ms <= now_ms) {
                dial->position_mdeg = pose.angle_mdeg;
                break;
            }
        }
    }
    const int32_t angle = dial->position_mdeg;
    const int32_t target = nearest_center(dial, dial->repeat_direction);
    const int32_t delta = target >= angle ? target - angle : angle - target;
    if (dial->writable) {
        dial->candidate = angle_mode(target / ZVP_DIAL_STEP_MDEG);
    }
    dial->moving = false;
    dial->snapping = true;
    dial->rotation_from_mdeg = angle;
    dial->rotation_target_mdeg = target;
    dial->animated_at_ms = now_ms;
    dial->animation_ms = 150u + (uint32_t)(delta < 45000 ? delta : 45000) / 500u;
}

static void step_detent(zvp_mode_dial_t *dial, int direction, uint64_t now_ms)
{
    int mode = (int)dial->candidate;
    int distance = 1;
    for (; distance < ZVP_DIAL_MODE_COUNT; ++distance) {
        mode = (mode + direction + ZVP_DIAL_MODE_COUNT) % ZVP_DIAL_MODE_COUNT;
        if (dial->writable & ZVP_DIAL_MODE_BIT(mode)) {
            break;
        }
    }
    if (distance == ZVP_DIAL_MODE_COUNT) {
        return; /* No other selectable stop in this direction. */
    }

    int32_t step = distance * ZVP_DIAL_STEP_MDEG;
    int32_t target = dial->rotation_target_mdeg + direction * step;
    int32_t from = zvp_mode_dial_rotation(dial, now_ms);
    int32_t travel = direction * (target - from);
    /* A second click can arrive mid-animation. Retarget from the visible
     * position, including when quickly reversing, without replaying a turn. */
    if (dial->wheel && (travel >= FULL_TURN_MDEG || travel <= -FULL_TURN_MDEG)) {
        from += ((target - from) / FULL_TURN_MDEG) * FULL_TURN_MDEG;
    } else if (!dial->wheel && (travel <= 0 || travel > step)) {
        from = dial->rotation_target_mdeg;
    }
    /* Keep coordinates bounded while preserving direction across the wrap. */
    int32_t normalized = target % 360000;
    dial->rotation_from_mdeg = from + normalized - target;
    dial->rotation_target_mdeg = normalized;
    dial->animated_at_ms = now_ms;
    dial->animation_ms = dial->wheel ? ZVP_DIAL_WHEEL_STEP_MS : ZVP_DIAL_ANIMATION_MS;
    dial->snapping = false;
    dial->candidate = (zvp_mode_dial_mode_t)mode;
    ++dial->detents;
}

static bool begin_selection(zvp_mode_dial_t *dial,
                            const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    if (!read_actual(dial, backend) || !dial->writable) {
        hide(dial);
        return false;
    }
    if (dial->phase != ZVP_DIAL_SELECTING) {
        dial->phase = ZVP_DIAL_SELECTING;
        dial->snapping = false;
        dial->late_mode = ZVP_DIAL_MODE_UNKNOWN;
        dial->candidate = dial->actual;
        dial->rotation_target_mdeg = (int32_t)dial->actual * ZVP_DIAL_STEP_MDEG;
        dial->rotation_from_mdeg = dial->rotation_target_mdeg;
        dial->animated_at_ms = now_ms;
        dial->animation_ms = 0;
        /* A new gesture, also one started over a result: only the center key
         * brings the strip, and an earlier PP choice is not carried over. */
        dial->pp_strip = false;
        dial->pp_user = ZVP_DIAL_PP_UNSET;
    }
    return true;
}

int zvp_mode_dial_pp_value(const zvp_mode_dial_t *dial)
{
    unsigned c = (unsigned)dial->candidate;
    if (c < ZVP_DIAL_MODE_COUNT && dial->preset_pp[c] >= 0) {
        return dial->preset_pp[c];
    }
    return dial->pp_user >= 0 ? dial->pp_user : dial->pp_actual;
}

bool zvp_mode_dial_pp_enabled(const zvp_mode_dial_t *dial)
{
    unsigned c = (unsigned)dial->candidate;
    if (!dial->pp_strip || c >= ZVP_DIAL_MODE_COUNT || dial->pp_actual < 0 || !dial->pp_writable) {
        return false;
    }
    if (dial->preset_pp[c] >= 0) {
        /* A different PP turns 1/2/3 into plain M. */
        return (dial->pp_modes & dial->writable & ZVP_DIAL_MODE_BIT(ZVP_DIAL_M)) != 0;
    }
    return (dial->pp_modes & ZVP_DIAL_MODE_BIT(c)) != 0;
}

int32_t zvp_mode_dial_pp_position(const zvp_mode_dial_t *dial, uint64_t now_ms)
{
    return wheel_slide(dial->pp_from_milli, dial->pp_target_milli,
                       elapsed_ms(now_ms, dial->pp_animated_at_ms));
}

/* Slide the strip to the PP it now points at, from wherever it is drawn. */
static void sync_pp(zvp_mode_dial_t *dial, uint64_t now_ms)
{
    int value = zvp_mode_dial_pp_value(dial);
    if (!dial->pp_strip || value < 0 || value * 1000 == dial->pp_target_milli) {
        return;
    }
    dial->pp_from_milli = zvp_mode_dial_pp_position(dial, now_ms);
    dial->pp_target_milli = value * 1000;
    dial->pp_animated_at_ms = now_ms;
}

static void move_to_mode(zvp_mode_dial_t *dial, zvp_mode_dial_mode_t mode, uint64_t now_ms)
{
    int forward = ((int)mode - (int)dial->candidate + ZVP_DIAL_MODE_COUNT) % ZVP_DIAL_MODE_COUNT;
    int direction = forward <= ZVP_DIAL_MODE_COUNT / 2 ? 1 : -1;
    for (unsigned i = 0; i < ZVP_DIAL_MODE_COUNT && dial->candidate != mode; ++i) {
        zvp_mode_dial_mode_t before = dial->candidate;
        step_detent(dial, direction, now_ms);
        if (dial->candidate == before) {
            break;
        }
    }
}

bool zvp_mode_dial_open_wheel(zvp_mode_dial_t *dial,
                              const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    /* CONFIRMED is already off screen (see zvp_mode_dial_driver_step). */
    if (dial->context == ZVP_DIAL_CONTEXT_NONE ||
        (dial->phase != ZVP_DIAL_HIDDEN && dial->phase != ZVP_DIAL_CONFIRMED) ||
        !begin_selection(dial, backend, now_ms)) return false;
    dial->wheel = true;
    dial->phase_at_ms = now_ms;
    dial->pp_strip = true;
    dial->pp_user = ZVP_DIAL_PP_UNSET;
    int value = zvp_mode_dial_pp_value(dial);
    dial->pp_target_milli = dial->pp_from_milli = value >= 0 ? value * 1000 : 0;
    dial->pp_animated_at_ms = 0;
    return true;
}

void zvp_mode_dial_wheel_steps(zvp_mode_dial_t *dial, int clicks, uint64_t now_ms)
{
    if (!dial->wheel || dial->phase != ZVP_DIAL_SELECTING || !clicks ||
        clicks < -32 || clicks > 32) return;
    int direction = clicks < 0 ? -1 : 1;
    while (clicks) {
        step_detent(dial, direction, now_ms);
        clicks -= direction;
    }
    dial->phase_at_ms = now_ms;
    sync_pp(dial, now_ms);
}

void zvp_mode_dial_pp_steps(zvp_mode_dial_t *dial, int clicks, uint64_t now_ms)
{
    if (!dial->pp_strip || !dial->wheel || dial->phase != ZVP_DIAL_SELECTING || !clicks ||
        clicks < -32 || clicks > 32) return;
    dial->phase_at_ms = now_ms; /* any turn keeps the session open */
    if (!zvp_mode_dial_pp_enabled(dial)) {
        return;
    }
    const int value = zvp_mode_dial_pp_value(dial);
    const int direction = clicks < 0 ? -1 : 1;
    int next = value;
    for (int n = clicks * direction; n > 0; --n) {
        int pp = next + direction;
        while (pp >= 0 && pp <= ZVP_DIAL_PP_TOP && !(dial->pp_writable & (1u << pp))) {
            pp += direction;
        }
        if (pp < 0 || pp > ZVP_DIAL_PP_TOP) {
            break; /* the strip ends at OFF and PP10 */
        }
        next = pp;
    }
    if (next == value) {
        return;
    }
    dial->pp_user = (int8_t)next;
    if (dial->preset_pp[dial->candidate] >= 0) {
        move_to_mode(dial, ZVP_DIAL_M, now_ms);
    }
    sync_pp(dial, now_ms);
}

bool zvp_mode_dial_press(zvp_mode_dial_t *dial, int direction,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    uint8_t bit = direction_bit(direction);
    if (!bit || (dial->context != ZVP_DIAL_CONTEXT_STILL &&
                 dial->context != ZVP_DIAL_CONTEXT_MOVIE)) {
        return false;
    }
    if (dial->phase == ZVP_DIAL_APPLYING || (dial->held & bit)) {
        return true;
    }
    if (!begin_selection(dial, backend, now_ms)) {
        return false;
    }
    if (dial->moving) {
        snap_motion(dial, now_ms);
    }
    step_detent(dial, direction, now_ms);
    dial->held |= bit;
    dial->repeat_direction = (int8_t)direction;
    dial->repeat_at_ms = now_ms + ZVP_DIAL_HOLD_MS;
    dial->released = false;
    return true;
}

static bool set_motion_level(zvp_mode_dial_t *dial, int direction, uint8_t level,
                             const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    uint8_t bit = direction_bit(direction);
    if (!bit || dial->context == ZVP_DIAL_CONTEXT_NONE) {
        return false;
    }
    if (dial->phase == ZVP_DIAL_APPLYING) {
        return true;
    }
    unsigned index = direction > 0;
    if (level == ROCKER_LEVEL && (dial->held & bit)) {
        return true;
    }
    advance_motion(dial, now_ms);
    if (!(dial->held & bit) && !begin_selection(dial, backend, now_ms)) {
        return false;
    }
    if (!dial->moving) {
        /* Sample a live wheel slide with its own curve before handing off
         * to the continuous rocker. */
        dial->position_mdeg = zvp_mode_dial_rotation(dial, now_ms);
        /* Re-grabbing during the return takes over at the current angle. */
        dial->snapping = false;
        dial->motion_at_ms = now_ms;
        dial->moving = true;
    }
    dial->wheel = false;
    if (dial->repeat_direction != direction || dial->lever_level[index] != level) {
        dial->presented[0].at_ms = dial->presented[1].at_ms = 0;
    }
    dial->held |= bit;
    dial->lever_level[index] = level;
    dial->repeat_direction = (int8_t)direction;
    if (dial->writable) {
        dial->candidate = angle_mode(nearest_center(dial, direction) / ZVP_DIAL_STEP_MDEG);
    }
    dial->released = false;
    return true;
}

bool zvp_mode_dial_rocker(zvp_mode_dial_t *dial, int direction,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    return set_motion_level(dial, direction, ROCKER_LEVEL, backend, now_ms);
}

bool zvp_mode_dial_lever(zvp_mode_dial_t *dial, int direction, uint8_t level,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms)
{
    if (!level || level > ZVP_DIAL_LEVER_MAX_LEVEL) {
        return false;
    }
    return set_motion_level(dial, direction, level, backend, now_ms);
}

void zvp_mode_dial_note_presented(zvp_mode_dial_t *dial, int32_t angle_mdeg, uint64_t at_ms)
{
    if (dial->moving && dial->lever_level[dial->repeat_direction > 0] == ROCKER_LEVEL &&
        (!dial->presented[0].at_ms || angle_mdeg != dial->presented[0].angle_mdeg)) {
        dial->presented[1] = dial->presented[0];
        dial->presented[0] = (zvp_mode_dial_pose_t){.at_ms = at_ms, .angle_mdeg = angle_mdeg};
    }
}

void zvp_mode_dial_release(zvp_mode_dial_t *dial, int direction, uint64_t now_ms)
{
    uint8_t bit = direction_bit(direction);
    if (dial->phase == ZVP_DIAL_SELECTING && (dial->held & bit)) {
        advance_motion(dial, now_ms);
        dial->held &= (uint8_t)~bit;
        if (dial->held == 0) {
            if (dial->moving) {
                snap_motion(dial, now_ms);
            }
            dial->repeat_direction = 0;
            dial->released_at_ms = now_ms;
            dial->released = true;
        } else if (dial->repeat_direction == direction) {
            bool other_continuous = dial->lever_level[direction < 0] != 0;
            if (dial->moving && !other_continuous) {
                snap_motion(dial, now_ms);
            } else if (!dial->moving && other_continuous) {
                dial->position_mdeg = zvp_mode_dial_rotation(dial, now_ms);
                dial->snapping = false;
                dial->motion_at_ms = now_ms;
                dial->moving = true;
            }
            dial->repeat_direction = (int8_t)-direction;
            dial->repeat_at_ms = now_ms + ZVP_DIAL_HOLD_MS;
            dial->presented[0].at_ms = dial->presented[1].at_ms = 0;
        }
        dial->lever_level[direction > 0] = 0;
    }
}

void zvp_mode_dial_cancel(zvp_mode_dial_t *dial)
{
    if (dial->phase != ZVP_DIAL_APPLYING) {
        hide(dial);
    }
}

bool zvp_mode_dial_confirm(zvp_mode_dial_t *dial,
                           const zvp_mode_dial_backend_t *backend, uint64_t now_ms,
                           zvp_mode_dial_request_t *request)
{
    if (dial->phase != ZVP_DIAL_SELECTING || !request) {
        return false;
    }

    const bool was_moving = dial->moving;
    if (was_moving) {
        snap_motion(dial, now_ms);
    }
    if (!read_actual(dial, backend)) {
        hide(dial);
        return false;
    }
    /* The strip's PP rides on P/A/S/M. 1/2/3 bring their own, AUTO takes none. */
    int8_t pp = ZVP_DIAL_PP_UNSET;
    unsigned c = (unsigned)dial->candidate;
    if (dial->pp_strip && c < ZVP_DIAL_MODE_COUNT && dial->preset_pp[c] < 0 &&
        (dial->pp_modes & ZVP_DIAL_MODE_BIT(c)) && dial->pp_user >= 0 &&
        dial->pp_user != dial->pp_actual) {
        pp = dial->pp_user;
    }
    if (dial->candidate == dial->actual && (dial->exact || dial->wheel) && pp < 0) {
        if (was_moving) {
            stop_motion(dial);
            dial->released = true;
            dial->released_at_ms = now_ms;
            return false;
        }
        hide(dial); /* already there: nothing to apply */
        return false;
    }
    if (!(dial->writable & ZVP_DIAL_MODE_BIT(dial->candidate)) ||
        (pp >= 0 && !(dial->pp_writable & (1u << pp)))) {
        reject(dial, now_ms);
        return false;
    }

    dial->pending = (zvp_mode_dial_request_t){
        .context = dial->context,
        .generation = dial->generation,
        .id = ++dial->next_id,
        .mode = dial->candidate,
        .picture_profile = pp,
    };
    dial->phase = ZVP_DIAL_APPLYING;
    dial->phase_at_ms = now_ms;
    dial->apply_timeout_ms = ZVP_DIAL_TIMEOUT_MS;
    stop_motion(dial);
    dial->released = false;
    *request = dial->pending;
    return true;
}

bool zvp_mode_dial_tick(zvp_mode_dial_t *dial,
                        const zvp_mode_dial_backend_t *backend, uint64_t now_ms,
                        zvp_mode_dial_request_t *request)
{
    advance_motion(dial, now_ms);
    if (dial->phase == ZVP_DIAL_SELECTING && dial->wheel &&
        elapsed_ms(now_ms, dial->phase_at_ms) >= ZVP_DIAL_WHEEL_IDLE_MS) {
        hide(dial);
        return false;
    }
    if (dial->phase == ZVP_DIAL_SELECTING) {
        sync_pp(dial, now_ms); /* W/T can take over a center-key session */
    }
    if (dial->phase == ZVP_DIAL_SELECTING && !dial->moving && dial->repeat_direction &&
        now_ms >= dial->repeat_at_ms) {
        if (!read_actual(dial, backend) || !dial->writable) {
            hide(dial);
            return false;
        }
        step_detent(dial, dial->repeat_direction, now_ms);
        /* Resume with one step after a stalled UI tick, without a burst. */
        dial->repeat_at_ms = now_ms + ZVP_DIAL_REPEAT_MS;
    }
    if (dial->phase == ZVP_DIAL_SELECTING && dial->released &&
        elapsed_ms(now_ms, dial->released_at_ms) >= ZVP_DIAL_SETTLE_MS) {
        return zvp_mode_dial_confirm(dial, backend, now_ms, request);
    }
    if (dial->phase == ZVP_DIAL_APPLYING &&
        elapsed_ms(now_ms, dial->phase_at_ms) >= dial->apply_timeout_ms) {
        (void)read_actual(dial, backend);
        reject(dial, now_ms);
        /* The setter was dispatched; a slow camera may still commit it. */
        dial->late_mode = dial->pending.mode;
        dial->late_pp = dial->pending.picture_profile;
    } else if (dial->phase == ZVP_DIAL_REJECTED &&
               (unsigned)dial->late_mode < ZVP_DIAL_MODE_COUNT &&
               read_actual(dial, backend) && dial->actual == dial->late_mode && dial->exact &&
               (dial->late_pp < 0 || dial->pp_actual == dial->late_pp)) {
        dial->phase = ZVP_DIAL_CONFIRMED;
        dial->phase_at_ms = now_ms;
        dial->late_mode = ZVP_DIAL_MODE_UNKNOWN;
    } else if (dial->phase == ZVP_DIAL_CONFIRMED &&
               elapsed_ms(now_ms, dial->phase_at_ms) >= ZVP_DIAL_CONFIRM_MS) {
        hide(dial);
    } else if (dial->phase == ZVP_DIAL_REJECTED &&
               elapsed_ms(now_ms, dial->phase_at_ms) >= ZVP_DIAL_REJECT_MS) {
        hide(dial);
    }
    return false;
}

bool zvp_mode_dial_request_is_current(const zvp_mode_dial_t *dial,
                                      const zvp_mode_dial_request_t *request)
{
    return request && dial->phase == ZVP_DIAL_APPLYING &&
           request->id == dial->pending.id && request->context == dial->context &&
           request->generation == dial->generation && request->mode == dial->pending.mode &&
           request->picture_profile == dial->pending.picture_profile;
}

void zvp_mode_dial_set_apply_timeout(zvp_mode_dial_t *dial, uint32_t timeout_ms)
{
    if (dial->phase == ZVP_DIAL_APPLYING && timeout_ms > dial->apply_timeout_ms) {
        dial->apply_timeout_ms = timeout_ms;
    }
}

void zvp_mode_dial_complete(zvp_mode_dial_t *dial,
                            const zvp_mode_dial_backend_t *backend,
                            const zvp_mode_dial_request_t *request, bool accepted,
                            uint64_t now_ms)
{
    if (!zvp_mode_dial_request_is_current(dial, request)) {
        return;
    }

    bool readable = read_actual(dial, backend);
    if (!accepted || !readable || dial->actual != request->mode || !dial->exact ||
        (request->picture_profile >= 0 && dial->pp_actual != request->picture_profile) ||
        elapsed_ms(now_ms, dial->phase_at_ms) >= dial->apply_timeout_ms) {
        reject(dial, now_ms);
        return;
    }
    dial->phase = ZVP_DIAL_CONFIRMED;
    dial->phase_at_ms = now_ms;
}
