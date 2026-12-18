/* The sequence-numbered queue follows Dmitry Vyukov's bounded MPMC queue.
 * Copyright (c) 2010-2011 Dmitry Vyukov. All rights reserved.
 * Its Simplified BSD terms are in THIRD_PARTY_LICENSES.md. */
#include "zvp_mode_dial_driver.h"
#include "zvp_core.h"

#include <string.h>

#define QUEUE_MASK (ZVP_DIAL_EVENT_QUEUE_SIZE - 1u)

_Static_assert((ZVP_DIAL_EVENT_QUEUE_SIZE & QUEUE_MASK) == 0u,
               "event queue size must be a power of two");

bool zvp_mode_dial_mode_from_raw(int32_t raw, zvp_mode_dial_mode_t *out_mode)
{
    zvp_mode_dial_mode_t mode;
    switch (raw) {
    case ZVP_EXP_RAW_P: mode = ZVP_DIAL_P; break;
    case ZVP_EXP_RAW_A: mode = ZVP_DIAL_A; break;
    case ZVP_EXP_RAW_S: mode = ZVP_DIAL_S; break;
    case ZVP_EXP_RAW_M: mode = ZVP_DIAL_M; break;
    default:
        if (ZVP_EXP_RAW_AUTO > 0 && raw == ZVP_EXP_RAW_AUTO) {
            mode = ZVP_DIAL_AUTO;
            break;
        }
        return false;
    }
    if (out_mode) {
        *out_mode = mode;
    }
    return true;
}

int32_t zvp_mode_dial_raw_from_mode(zvp_mode_dial_mode_t mode)
{
    switch (mode) {
    case ZVP_DIAL_P: return ZVP_EXP_RAW_P;
    case ZVP_DIAL_A: return ZVP_EXP_RAW_A;
    case ZVP_DIAL_S: return ZVP_EXP_RAW_S;
    case ZVP_DIAL_M: return ZVP_EXP_RAW_M;
    case ZVP_DIAL_AUTO: return ZVP_EXP_RAW_AUTO > 0 ? ZVP_EXP_RAW_AUTO : 0;
    default: return 0;
    }
}

void zvp_mode_dial_default_scenes(zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT])
{
    for (unsigned mode = 0; mode < ZVP_DIAL_MODE_COUNT; ++mode) {
        scenes[mode] = (zvp_mode_dial_scene_t){
            .exposure_raw = zvp_mode_dial_raw_from_mode((zvp_mode_dial_mode_t)mode),
            .picture_profile = ZVP_DIAL_PP_KEEP,
        };
    }
    scenes[ZVP_DIAL_MEMORY_1] = (zvp_mode_dial_scene_t){ZVP_EXP_RAW_M, ZVP_DIAL_PP_OFF};
    scenes[ZVP_DIAL_MEMORY_2] = (zvp_mode_dial_scene_t){ZVP_EXP_RAW_M, 7};
    scenes[ZVP_DIAL_MEMORY_3] = (zvp_mode_dial_scene_t){ZVP_EXP_RAW_M, 8};
}

void zvp_mode_dial_queue_init(zvp_mode_dial_event_queue_t *q)
{
    memset(q, 0, sizeof(*q));
    for (uint32_t i = 0u; i < ZVP_DIAL_EVENT_QUEUE_SIZE; ++i) {
        q->slots[i].seq = i;
    }
}

static bool push_event(zvp_mode_dial_event_queue_t *q, uint8_t kind, int8_t clicks, uint64_t at_ms)
{
    uint32_t pos = __atomic_load_n(&q->tail, __ATOMIC_RELAXED);
    for (;;) {
        uint32_t seq = __atomic_load_n(&q->slots[pos & QUEUE_MASK].seq, __ATOMIC_ACQUIRE);
        int32_t diff = (int32_t)(seq - pos);
        if (diff == 0) {
            if (__atomic_compare_exchange_n(&q->tail, &pos, pos + 1u, true,
                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                break;
            }
        } else if (diff < 0) {
            __atomic_add_fetch(&q->dropped, 1u, __ATOMIC_RELAXED);
            return false;
        } else {
            pos = __atomic_load_n(&q->tail, __ATOMIC_RELAXED);
        }
    }
    q->slots[pos & QUEUE_MASK].kind = kind;
    q->slots[pos & QUEUE_MASK].clicks = clicks;
    q->slots[pos & QUEUE_MASK].at_ms = at_ms;
    __atomic_store_n(&q->slots[pos & QUEUE_MASK].seq, pos + 1u, __ATOMIC_RELEASE);
    return true;
}

bool zvp_mode_dial_queue_push(zvp_mode_dial_event_queue_t *q, uint8_t kind, uint64_t at_ms)
{
    return push_event(q, kind, 0, at_ms);
}

bool zvp_mode_dial_queue_wheel(zvp_mode_dial_event_queue_t *q, int32_t clicks, uint64_t at_ms)
{
    if (!clicks || clicks < -32 || clicks > 32) return false;
    return push_event(q, ZVP_DIAL_EV_WHEEL, (int8_t)clicks, at_ms);
}

bool zvp_mode_dial_queue_pp_wheel(zvp_mode_dial_event_queue_t *q, int32_t clicks, uint64_t at_ms)
{
    if (!clicks || clicks < -32 || clicks > 32) return false;
    return push_event(q, ZVP_DIAL_EV_PP_WHEEL, (int8_t)clicks, at_ms);
}

bool zvp_mode_dial_queue_rocker(zvp_mode_dial_event_queue_t *q, int direction,
                                bool pressed, uint64_t at_ms)
{
    if (direction != -1 && direction != 1) {
        return false;
    }
    const uint8_t kinds[2][2] = {
        {ZVP_DIAL_EV_W_RELEASE, ZVP_DIAL_EV_T_RELEASE},
        {ZVP_DIAL_EV_W_ROCKER, ZVP_DIAL_EV_T_ROCKER},
    };
    return zvp_mode_dial_queue_push(q, kinds[pressed][direction > 0], at_ms);
}

bool zvp_mode_dial_queue_pop(zvp_mode_dial_event_queue_t *q, zvp_mode_dial_event_t *out)
{
    uint32_t pos = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
    uint32_t seq = __atomic_load_n(&q->slots[pos & QUEUE_MASK].seq, __ATOMIC_ACQUIRE);
    if (seq != pos + 1u) {
        return false;
    }
    out->kind = q->slots[pos & QUEUE_MASK].kind;
    out->clicks = q->slots[pos & QUEUE_MASK].clicks;
    out->at_ms = q->slots[pos & QUEUE_MASK].at_ms;
    __atomic_store_n(&q->slots[pos & QUEUE_MASK].seq, pos + ZVP_DIAL_EVENT_QUEUE_SIZE,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&q->head, pos + 1u, __ATOMIC_RELAXED);
    return true;
}

bool zvp_mode_dial_queue_pending(const zvp_mode_dial_event_queue_t *q)
{
    uint32_t pos = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
    return __atomic_load_n(&q->slots[pos & QUEUE_MASK].seq, __ATOMIC_ACQUIRE) == pos + 1u;
}

void zvp_mode_dial_queue_push_actions(zvp_mode_dial_event_queue_t *q, uint32_t actions,
                                      bool is_press, uint64_t at_ms)
{
    if (actions & ZVP_ACT_MODE_DIAL_W) {
        (void)zvp_mode_dial_queue_push(q, is_press ? ZVP_DIAL_EV_W_PRESS : ZVP_DIAL_EV_W_RELEASE,
                                       at_ms);
    }
    if (actions & ZVP_ACT_MODE_DIAL_T) {
        (void)zvp_mode_dial_queue_push(q, is_press ? ZVP_DIAL_EV_T_PRESS : ZVP_DIAL_EV_T_RELEASE,
                                       at_ms);
    }
    if (actions & ZVP_ACT_MODE_DIAL_CONFIRM) {
        (void)zvp_mode_dial_queue_push(q, ZVP_DIAL_EV_CONFIRM, at_ms);
    }
    if (actions & ZVP_ACT_MODE_DIAL_CANCEL) {
        (void)zvp_mode_dial_queue_push(q, ZVP_DIAL_EV_CANCEL, at_ms);
    }
}

/* ---- Camera state ------------------------------------------------------- */

static bool current_category(zvp_mode_dial_driver_t *drv, uint8_t *out)
{
    uint8_t category = drv->env.category;
    if (drv->ops.read_category && !drv->ops.read_category(drv->ops.user, &category)) {
        return false;
    }
    if (category < ZVP_DIAL_CATEGORY_STILL || category > ZVP_DIAL_CATEGORY_SQ ||
        category != drv->env.category) {
        return false;
    }
    drv->last_category = category;
    *out = category;
    return true;
}

static bool read_profile(zvp_mode_dial_driver_t *drv, int *pp)
{
    return drv->ops.read_pp && drv->ops.read_pp(drv->ops.user, pp) &&
           *pp >= ZVP_DIAL_PP_OFF && *pp <= ZVP_DIAL_PP_MAX;
}

static bool scene_writable(const zvp_mode_dial_driver_t *drv, zvp_mode_dial_mode_t mode,
                           uint8_t category)
{
    const zvp_mode_dial_scene_t *scene = &drv->scenes[mode];
    /* The stock S&Q menu offers program exposure through P. */
    if (scene->exposure_raw <= 0 || !drv->ops.apply_raw ||
        (mode == ZVP_DIAL_AUTO && category == ZVP_DIAL_CATEGORY_SQ)) {
        return false;
    }
    return scene->picture_profile == ZVP_DIAL_PP_KEEP ||
           (drv->ops.apply_pp && drv->last_pp != ZVP_DIAL_PP_KEEP &&
            scene->picture_profile >= ZVP_DIAL_PP_OFF && scene->picture_profile <= ZVP_DIAL_PP_MAX);
}

static bool scene_matches(const zvp_mode_dial_scene_t *scene, int32_t raw, int pp)
{
    return scene->exposure_raw == raw &&
           (scene->picture_profile == ZVP_DIAL_PP_KEEP || scene->picture_profile == pp);
}

bool zvp_mode_dial_driver_read(zvp_mode_dial_driver_t *drv, zvp_mode_dial_reading_t *reading)
{
    uint8_t category;
    int32_t raw;
    if (!current_category(drv, &category) || !drv->ops.read_raw ||
        !drv->ops.read_raw(drv->ops.user, &raw) || raw <= 0) {
        return false;
    }
    int pp;
    drv->last_raw = raw;
    drv->last_pp = read_profile(drv, &pp) ? pp : ZVP_DIAL_PP_KEEP;

    zvp_mode_dial_mode_t active;
    bool exact = zvp_mode_dial_mode_from_raw(raw, &active);
    if (exact && active == ZVP_DIAL_AUTO && category == ZVP_DIAL_CATEGORY_SQ) {
        exact = false;
    }
    if (!exact) {
        active = ZVP_DIAL_AUTO;
        exact = category != ZVP_DIAL_CATEGORY_SQ &&
                scene_matches(&drv->scenes[active], raw, drv->last_pp);
    }
    if (!exact) {
        ++drv->unknown_raw_reads;
    }

    /* M overlaps all three shortcuts. Use the requested stop while it reads back,
     * then keep that stop only for as long as its exposure and PP still match. */
    zvp_mode_dial_mode_t preferred = drv->pending_valid &&
                                    zvp_mode_dial_request_is_current(&drv->dial, &drv->pending)
                                    ? drv->pending.mode : drv->dial.actual;
    if (preferred >= ZVP_DIAL_MEMORY_1 && preferred <= ZVP_DIAL_MEMORY_3 &&
        scene_matches(&drv->scenes[preferred], raw, drv->last_pp)) {
        active = preferred;
        exact = true;
    }

    uint8_t writable = 0;
    uint8_t pp_modes = 0;
    *reading = (zvp_mode_dial_reading_t){.active = active, .exact = exact};
    for (int mode = 0; mode < ZVP_DIAL_MODE_COUNT; ++mode) {
        const zvp_mode_dial_scene_t *scene = &drv->scenes[mode];
        if (scene_writable(drv, (zvp_mode_dial_mode_t)mode, category)) {
            writable |= (uint8_t)ZVP_DIAL_MODE_BIT(mode);
            /* Intelligent Auto has no Picture Profile in the stock menu. */
            if (scene->picture_profile == ZVP_DIAL_PP_KEEP && mode != ZVP_DIAL_AUTO &&
                scene->exposure_raw >= ZVP_EXP_RAW_P && scene->exposure_raw <= ZVP_EXP_RAW_M) {
                pp_modes |= (uint8_t)ZVP_DIAL_MODE_BIT(mode);
            }
        }
        if (scene->picture_profile >= ZVP_DIAL_PP_OFF && scene->picture_profile <= ZVP_DIAL_PP_MAX) {
            reading->preset_modes |= (uint8_t)ZVP_DIAL_MODE_BIT(mode);
            reading->preset_pp[mode] = scene->picture_profile;
        }
    }
    reading->writable = writable;
    if (drv->last_pp != ZVP_DIAL_PP_KEEP) {
        reading->pp_known = true;
        reading->pp = (int8_t)drv->last_pp;
        reading->pp_writable = drv->ops.apply_pp ? (uint16_t)ZVP_DIAL_PP_ALL : 0u;
        reading->pp_modes = pp_modes;
    }
    return true;
}

static bool backend_read(void *user, zvp_mode_dial_reading_t *reading)
{
    return zvp_mode_dial_driver_read(user, reading);
}

void zvp_mode_dial_driver_init(zvp_mode_dial_driver_t *drv,
                               const zvp_mode_dial_driver_ops_t *ops)
{
    memset(drv, 0, sizeof(*drv));
    zvp_mode_dial_init(&drv->dial);
    if (ops) {
        drv->ops = *ops;
    }
    drv->backend.read = backend_read;
    drv->backend.user = drv;
    drv->last_pp = ZVP_DIAL_PP_KEEP;
    zvp_mode_dial_default_scenes(drv->scenes);
}

void zvp_mode_dial_driver_set_scenes(zvp_mode_dial_driver_t *drv,
                                     const zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT])
{
    memcpy(drv->scenes, scenes, sizeof(drv->scenes));
}

/* ---- Applying one scene -------------------------------------------------- */

static void finish(zvp_mode_dial_driver_t *drv, bool accepted, uint64_t at_ms,
                   zvp_mode_dial_step_result_t *out)
{
    zvp_mode_dial_complete(&drv->dial, &drv->backend, &drv->pending, accepted, at_ms);
    drv->pending_valid = false;
    if (!accepted) {
        ++drv->apply_failures;
    } else if (drv->dial.phase == ZVP_DIAL_CONFIRMED) {
        ++drv->confirms;
        out->confirmed = true;
    }
}

static void advance(zvp_mode_dial_driver_t *drv, uint64_t at_ms, zvp_mode_dial_step_result_t *out)
{
    if (!drv->pending_valid) {
        return;
    }
    if (!zvp_mode_dial_request_is_current(&drv->dial, &drv->pending)) {
        drv->pending_valid = false;
        return;
    }

    uint8_t category;
    if (!drv->env.standby || !current_category(drv, &category) || category != drv->apply.category) {
        return;
    }

    const zvp_mode_dial_scene_t *scene = &drv->scenes[drv->pending.mode];
    int32_t raw;
    if (!drv->ops.read_raw(drv->ops.user, &raw) || raw <= 0) {
        return;
    }
    if (raw != scene->exposure_raw) {
        if (drv->apply.raw_sent) {
            return;
        }
        if (!drv->ops.apply_raw(drv->ops.user, scene->exposure_raw)) {
            finish(drv, false, at_ms, out);
            return;
        }
        drv->apply.raw_sent = true;
        out->applied = true;
        if (!drv->ops.read_raw(drv->ops.user, &raw) || raw != scene->exposure_raw) {
            return;
        }
    }

    /* Wait for the exposure mode before requesting the profile, since PP can be
     * unavailable in the previous one. Recheck the physical MODE selection first.
     * A numbered detent brings its own PP; P/A/S/M may carry the strip's. */
    const int target_pp = drv->pending.picture_profile != ZVP_DIAL_PP_KEEP
                          ? drv->pending.picture_profile : scene->picture_profile;
    if (target_pp != ZVP_DIAL_PP_KEEP) {
        int pp;
        if (!current_category(drv, &category) || !read_profile(drv, &pp)) {
            return;
        }
        if (pp != target_pp) {
            if (drv->apply.pp_sent) {
                return;
            }
            if (!drv->ops.apply_pp(drv->ops.user, target_pp)) {
                finish(drv, false, at_ms, out);
                return;
            }
            drv->apply.pp_sent = true;
            out->applied = true;
            if (!read_profile(drv, &pp) || pp != target_pp) {
                return;
            }
        }
    }
    finish(drv, true, at_ms, out);
}

static void dispatch(zvp_mode_dial_driver_t *drv, const zvp_mode_dial_request_t *request,
                     uint64_t at_ms, zvp_mode_dial_step_result_t *out)
{
    drv->pending = *request;
    drv->pending_valid = true;
    uint8_t category;
    const zvp_mode_dial_scene_t *scene = &drv->scenes[request->mode];
    bool strip_pp = request->picture_profile != ZVP_DIAL_PP_KEEP;
    if (!current_category(drv, &category) || !scene_writable(drv, request->mode, category) ||
        (strip_pp && (!drv->ops.apply_pp || drv->last_pp == ZVP_DIAL_PP_KEEP ||
                      scene->picture_profile != ZVP_DIAL_PP_KEEP || request->mode == ZVP_DIAL_AUTO ||
                      request->picture_profile < ZVP_DIAL_PP_OFF ||
                      request->picture_profile > ZVP_DIAL_PP_MAX))) {
        finish(drv, false, at_ms, out);
        return;
    }
    drv->apply = (zvp_mode_dial_apply_t){.category = category};
    ++drv->applies;
    advance(drv, at_ms, out);
}

static void run_tick(zvp_mode_dial_driver_t *drv, uint64_t at_ms,
                     zvp_mode_dial_step_result_t *out)
{
    zvp_mode_dial_request_t request;
    if (zvp_mode_dial_tick(&drv->dial, &drv->backend, at_ms, &request)) {
        dispatch(drv, &request, at_ms, out);
    }
    advance(drv, at_ms, out);
}

static void begin_rocker(zvp_mode_dial_driver_t *drv, int direction, uint64_t at_ms)
{
    if (drv->dial.phase == ZVP_DIAL_APPLYING) {
        drv->waiting_direction = direction;
        return;
    }
    drv->waiting_direction = 0;
    if (zvp_mode_dial_rocker(&drv->dial, direction, &drv->backend, at_ms)) {
        drv->rocker_start_ms = at_ms;
    }
}

/* A wheel click changes the logical selection immediately. Start its slide
 * at the previous frame's pose, even when several clicks arrived together.
 * Queue latency must not eat up the slide. Keep the real event time for
 * inactivity, confirmation and all rocker operations. */
static void handle_event(zvp_mode_dial_driver_t *drv, const zvp_mode_dial_event_t *ev,
                         uint64_t at_ms, uint64_t frame_ms, zvp_mode_dial_step_result_t *out)
{
    zvp_mode_dial_request_t request;
    switch (ev->kind) {
    case ZVP_DIAL_EV_W_PRESS:
    case ZVP_DIAL_EV_T_PRESS: {
        int direction = ev->kind == ZVP_DIAL_EV_W_PRESS ? -1 : 1;
        (void)zvp_mode_dial_press(&drv->dial, direction, &drv->backend, at_ms);
        break;
    }
    case ZVP_DIAL_EV_W_ROCKER:
    case ZVP_DIAL_EV_T_ROCKER:
        begin_rocker(drv, ev->kind == ZVP_DIAL_EV_W_ROCKER ? -1 : 1, at_ms);
        break;
    case ZVP_DIAL_EV_W_RELEASE:
    case ZVP_DIAL_EV_T_RELEASE: {
        int direction = ev->kind == ZVP_DIAL_EV_W_RELEASE ? -1 : 1;
        if (drv->waiting_direction == direction) {
            drv->waiting_direction = 0;
        }
        zvp_mode_dial_release(&drv->dial, direction, at_ms);
        break;
    }
    case ZVP_DIAL_EV_OPEN_WHEEL:
        (void)zvp_mode_dial_open_wheel(&drv->dial, &drv->backend, at_ms);
        break;
    case ZVP_DIAL_EV_WHEEL:
    case ZVP_DIAL_EV_PP_WHEEL:
        if (drv->dial.wheel && drv->dial.phase == ZVP_DIAL_SELECTING) {
            if (ev->kind == ZVP_DIAL_EV_WHEEL)
                zvp_mode_dial_wheel_steps(&drv->dial, ev->clicks, frame_ms);
            else
                zvp_mode_dial_pp_steps(&drv->dial, ev->clicks, frame_ms);
            drv->dial.phase_at_ms = at_ms;
        }
        break;
    case ZVP_DIAL_EV_CONFIRM:
        drv->waiting_direction = 0;
        if (zvp_mode_dial_confirm(&drv->dial, &drv->backend, at_ms, &request)) {
            dispatch(drv, &request, at_ms, out);
        }
        break;
    case ZVP_DIAL_EV_CANCEL:
        drv->waiting_direction = 0;
        zvp_mode_dial_cancel(&drv->dial);
        break;
    default:
        break;
    }
}

/* Advance only the visual clock. The first draw gets up to one 60 Hz frame.
 * Absorb occasional slow ticks without jumping straight to the last pose.
 * After a long pause, finish an old slide rather than playing stale motion. */
static void pace_slide(uint64_t *start, uint64_t previous, uint64_t now, bool retargeted)
{
    if (previous < *start || previous - *start >= ZVP_DIAL_WHEEL_STEP_MS) return;
    uint64_t gap = now - previous;
    if (!retargeted && gap >= 256u) return;
    uint64_t limit = retargeted ? 16u : 56u;
    if (gap > limit) *start += gap - limit;
}

void zvp_mode_dial_driver_step(zvp_mode_dial_driver_t *drv, const zvp_mode_dial_env_t *env,
                               zvp_mode_dial_event_queue_t *queue, uint64_t now_ms,
                               zvp_mode_dial_step_result_t *out)
{
    zvp_mode_dial_step_result_t local;
    if (!out) {
        out = &local;
    }
    memset(out, 0, sizeof(*out));
    if (now_ms < drv->last_ms) {
        now_ms = drv->last_ms;
    }
    uint8_t previous_category = drv->env.category;
    if (env) {
        drv->env = *env;
    } else {
        memset(&drv->env, 0, sizeof(drv->env));
    }

    bool available = drv->env.enabled && drv->env.standby && !drv->env.interrupted &&
                     drv->env.category >= ZVP_DIAL_CATEGORY_STILL &&
                     drv->env.category <= ZVP_DIAL_CATEGORY_SQ;
    bool category_changed = previous_category != ZVP_DIAL_CATEGORY_UNKNOWN &&
                            previous_category != drv->env.category;
    if (available != drv->available || category_changed) {
        drv->available = available;
        ++drv->generation;
        zvp_mode_dial_set_context(&drv->dial,
                                  available ? ZVP_DIAL_CONTEXT_STILL : ZVP_DIAL_CONTEXT_NONE,
                                  drv->generation);
        drv->pending_valid = false;
        drv->waiting_direction = 0;
    }

    /* A dropped edge can leave the rocker held. Discard this batch and require
     * a new gesture before another write is possible. */
    uint32_t dropped = queue ? __atomic_load_n(&queue->dropped, __ATOMIC_ACQUIRE) : 0;
    bool input_lost = dropped != drv->input_dropped;
    drv->input_dropped = dropped;
    if (input_lost) {
        drv->waiting_direction = 0;
        zvp_mode_dial_cancel(&drv->dial);
    }
    zvp_mode_dial_event_t ev;
    const uint64_t frame_ms = drv->last_ms;
    const uint32_t detents = drv->dial.detents;
    const int32_t pp_target = drv->dial.pp_target_milli;
    bool release_last = false;
    while (queue && zvp_mode_dial_queue_pop(queue, &ev)) {
        if (!available || category_changed || input_lost) {
            continue;
        }
        uint64_t at_ms = ev.at_ms < drv->last_ms ? drv->last_ms : ev.at_ms;
        if (at_ms > now_ms) {
            at_ms = now_ms;
        }
        /* Settle, repeat and timeout deadlines that fell before this event come first. */
        run_tick(drv, at_ms, out);
        handle_event(drv, &ev, at_ms, frame_ms, out);
        drv->last_ms = at_ms;
        release_last = ev.kind == ZVP_DIAL_EV_W_RELEASE || ev.kind == ZVP_DIAL_EV_T_RELEASE;
    }
    if (drv->dial.wheel && drv->dial.phase == ZVP_DIAL_SELECTING) {
        zvp_mode_dial_t *d = &drv->dial;
        if (d->rotation_from_mdeg != d->rotation_target_mdeg)
            pace_slide(&d->animated_at_ms, frame_ms, now_ms, d->detents != detents);
        if (d->pp_from_milli != d->pp_target_milli)
            pace_slide(&d->pp_animated_at_ms, frame_ms, now_ms, d->pp_target_milli != pp_target);
    }
    /* A release reached this tick only after its settle delay had passed: the UI thread
     * fell behind, so the user has not yet seen where the disc stopped, and a MENU press
     * that followed may still be on its way. Commit no sooner than ZVP_DIAL_LATE_SETTLE_MS
     * from now (QEMU r109 committed a detent that MENU had cancelled). */
    if (release_last && drv->dial.phase == ZVP_DIAL_SELECTING && drv->dial.released &&
        now_ms >= drv->dial.released_at_ms + ZVP_DIAL_SETTLE_MS) {
        drv->dial.released_at_ms = now_ms + ZVP_DIAL_LATE_SETTLE_MS - ZVP_DIAL_SETTLE_MS;
    }
    /* A queued release must not consume the entire return animation before
     * the first frame. Preserve its chosen stop and the camera-write deadline. */
    if (release_last && drv->dial.phase == ZVP_DIAL_SELECTING && drv->dial.released &&
        drv->dial.snapping && now_ms - drv->dial.animated_at_ms > 33u) {
        drv->dial.animated_at_ms = now_ms - 33u;
    }

    bool ready = false;
    if (available) {
        run_tick(drv, now_ms, out);
        if (drv->waiting_direction && drv->dial.phase != ZVP_DIAL_APPLYING) {
            begin_rocker(drv, drv->waiting_direction, now_ms);
        }
        if (drv->dial.phase == ZVP_DIAL_APPLYING) {
            ready = true; /* latch a physical hold until the write finishes */
        } else if (drv->dial.moving || zvp_mode_dial_wheel_animating(&drv->dial, now_ms)) {
            /* The press read exposure and PP. Keep rendering without repeating
             * those reads on every frame. Confirmation reads the camera again. */
            ready = drv->dial.writable != 0u;
        } else if (drv->env.standby) {
            zvp_mode_dial_reading_t reading;
            /* Own the lever only while the camera state can be placed on the dial. */
            bool readable = zvp_mode_dial_driver_read(drv, &reading);
            ready = readable && reading.writable != 0u;
            if (drv->dial.phase == ZVP_DIAL_SELECTING || drv->dial.phase == ZVP_DIAL_HIDDEN) {
                drv->dial.writable = readable ? reading.writable : 0u;
            }
        }
    }
    drv->last_ms = now_ms;
    drv->ready = ready;
    out->ready = ready;
    /* A confirmed choice leaves the screen at once (r204 body: the readback takes
     * 440-490 ms per setting, 1.3-1.4 s around AUTO). The write finishes behind it,
     * and only a rejection brings the disc back to show what the camera kept. */
    out->visible = drv->dial.phase == ZVP_DIAL_SELECTING ||
                   drv->dial.phase == ZVP_DIAL_REJECTED;
}
