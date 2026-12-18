#include "zvp_abi.h"
#include "zvp_core.h"
#include "zvp_mode_dial.h"
#include "zvp_mode_dial_layout.h"

#include <assert.h>
#include <stdio.h>

typedef struct {
    zvp_mode_dial_mode_t active;
    bool exact;
    uint8_t writable;
    unsigned reads;
    bool readable;
} mock_camera_t;

static bool read_mode(void *user, zvp_mode_dial_reading_t *reading)
{
    mock_camera_t *camera = user;
    camera->reads++;
    if (!camera->readable) {
        return false;
    }
    reading->active = camera->active;
    reading->exact = camera->exact;
    reading->writable = camera->writable;
    return true;
}

static mock_camera_t test_camera(void)
{
    mock_camera_t camera = {
        .active = ZVP_DIAL_P,
        .exact = true,
        .writable = ZVP_DIAL_ALL_MODES,
        .readable = true,
    };
    return camera;
}

static void step(zvp_mode_dial_t *dial, const zvp_mode_dial_backend_t *backend,
                 int direction, uint64_t now)
{
    assert(zvp_mode_dial_press(dial, direction, backend, now));
    zvp_mode_dial_release(dial, direction, now + 10u);
}

static void test_wrap_and_animation(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    /* W from P wraps to AUTO: P -> A -> S -> M -> 1 -> 2 -> 3 -> AUTO -> P. */
    step(&dial, &backend, -1, 0u);
    assert(dial.phase == ZVP_DIAL_SELECTING);
    assert(dial.actual == ZVP_DIAL_P && dial.candidate == ZVP_DIAL_AUTO);
    const int32_t middle_w = zvp_mode_dial_rotation(&dial, ZVP_DIAL_ANIMATION_MS / 2u);
    const int32_t end_w = zvp_mode_dial_rotation(&dial, ZVP_DIAL_ANIMATION_MS);
    assert(end_w == -ZVP_DIAL_STEP_MDEG);
    assert(middle_w < 0 && middle_w > end_w);

    zvp_mode_dial_cancel(&dial);
    camera.active = ZVP_DIAL_AUTO;
    step(&dial, &backend, 1, 250u);
    assert(dial.actual == ZVP_DIAL_AUTO && dial.candidate == ZVP_DIAL_P);
    const int32_t start_t = zvp_mode_dial_rotation(&dial, 250u);
    const int32_t middle_t = zvp_mode_dial_rotation(&dial, 250u + ZVP_DIAL_ANIMATION_MS / 2u);
    const int32_t end_t = zvp_mode_dial_rotation(&dial, 250u + ZVP_DIAL_ANIMATION_MS);
    assert(end_t - start_t == ZVP_DIAL_STEP_MDEG);
    assert(start_t < middle_t && middle_t < end_t);
}

static void test_release_debounce_and_single_request(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_request_t request;
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_MOVIE, 9u);

    step(&dial, &backend, 1, 0u);
    assert(dial.actual == ZVP_DIAL_P && dial.candidate == ZVP_DIAL_A);
    assert(!zvp_mode_dial_tick(&dial, &backend, 10u + ZVP_DIAL_SETTLE_MS - 1u, &request));
    step(&dial, &backend, 1, 10u + ZVP_DIAL_SETTLE_MS - 1u);
    assert(dial.candidate == ZVP_DIAL_S);
    const uint64_t final_press = 2u * ZVP_DIAL_SETTLE_MS;
    assert(zvp_mode_dial_press(&dial, -1, &backend, final_press));
    assert(dial.candidate == ZVP_DIAL_A);
    const uint64_t final_release = final_press + ZVP_DIAL_HOLD_MS - 1u;
    assert(!zvp_mode_dial_tick(&dial, &backend, final_release, &request));
    zvp_mode_dial_release(&dial, -1, final_release);
    const uint64_t commit_at = final_release + ZVP_DIAL_SETTLE_MS;
    assert(!zvp_mode_dial_tick(&dial, &backend, commit_at - 1u, &request));
    assert(zvp_mode_dial_tick(&dial, &backend, commit_at, &request));
    assert(dial.phase == ZVP_DIAL_APPLYING);
    assert(request.context == ZVP_DIAL_CONTEXT_MOVIE && request.generation == 9u);
    assert(request.id != 0u && request.mode == ZVP_DIAL_A);
    assert(dial.actual == ZVP_DIAL_P);
    zvp_mode_dial_request_t extra;
    assert(!zvp_mode_dial_tick(&dial, &backend, commit_at + 1u, &extra));
    assert(!zvp_mode_dial_confirm(&dial, &backend, commit_at + 2u, &extra));
    /* Lever presses while applying are owned but do not move the dial. */
    assert(zvp_mode_dial_press(&dial, 1, &backend, commit_at + 3u));
    zvp_mode_dial_release(&dial, 1, commit_at + 3u);
    assert(dial.candidate == ZVP_DIAL_A);

    const unsigned before_readback = camera.reads;
    camera.active = ZVP_DIAL_A;
    const uint64_t confirm_at = commit_at + 4u;
    zvp_mode_dial_complete(&dial, &backend, &request, true, confirm_at);
    assert(camera.reads == before_readback + 1u);
    assert(dial.phase == ZVP_DIAL_CONFIRMED && dial.actual == ZVP_DIAL_A);
    assert(!zvp_mode_dial_tick(&dial, &backend, confirm_at + ZVP_DIAL_CONFIRM_MS - 1u, &extra));
    assert(dial.phase == ZVP_DIAL_CONFIRMED);
    assert(!zvp_mode_dial_tick(&dial, &backend, confirm_at + ZVP_DIAL_CONFIRM_MS, &extra));
    assert(dial.phase == ZVP_DIAL_HIDDEN);
}

static void test_availability_rejection_and_cancellation(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_request_t request;
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);

    assert(!zvp_mode_dial_press(&dial, 1, &backend, 0u));
    assert(camera.reads == 0u);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
    camera.readable = false;
    assert(!zvp_mode_dial_press(&dial, -1, &backend, 10u));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    /* Missing A is skipped. A late loss of S rejects the pending choice. */
    camera.readable = true;
    camera.writable = ZVP_DIAL_MODE_BIT(ZVP_DIAL_P) | ZVP_DIAL_MODE_BIT(ZVP_DIAL_S);
    step(&dial, &backend, 1, 40u);
    assert(dial.candidate == ZVP_DIAL_S && dial.writable == camera.writable);
    camera.writable = ZVP_DIAL_MODE_BIT(ZVP_DIAL_P) | ZVP_DIAL_MODE_BIT(ZVP_DIAL_A);
    assert(!zvp_mode_dial_confirm(&dial, &backend, 80u, &request));
    assert(dial.phase == ZVP_DIAL_REJECTED && dial.candidate == ZVP_DIAL_S);
    assert(!zvp_mode_dial_tick(&dial, &backend, 80u + ZVP_DIAL_REJECT_MS - 1u, &request));
    assert(dial.phase == ZVP_DIAL_REJECTED);
    assert(!zvp_mode_dial_tick(&dial, &backend, 80u + ZVP_DIAL_REJECT_MS, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    /* A new press during the rejection feedback starts over from the camera state. */
    step(&dial, &backend, 1, 1000u);
    assert(dial.candidate == ZVP_DIAL_A);
    camera.writable = ZVP_DIAL_MODE_BIT(ZVP_DIAL_P);
    assert(!zvp_mode_dial_confirm(&dial, &backend, 1020u, &request));
    assert(dial.phase == ZVP_DIAL_REJECTED);
    camera.writable = ZVP_DIAL_ALL_MODES;
    step(&dial, &backend, -1, 1030u);
    assert(dial.phase == ZVP_DIAL_SELECTING && dial.candidate == ZVP_DIAL_AUTO);

    /* Back on the exact current detent: nothing to apply. */
    zvp_mode_dial_cancel(&dial);
    step(&dial, &backend, 1, 1100u);
    step(&dial, &backend, -1, 1120u);
    assert(dial.candidate == ZVP_DIAL_P);
    assert(!zvp_mode_dial_confirm(&dial, &backend, 1140u, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    camera.writable = ZVP_DIAL_MODE_BIT(ZVP_DIAL_P);
    uint32_t detents = dial.detents;
    step(&dial, &backend, -1, 1160u);
    assert(dial.candidate == ZVP_DIAL_P && dial.detents == detents);
    assert(!zvp_mode_dial_confirm(&dial, &backend, 1180u, &request));
    camera.writable = 0u;
    assert(!zvp_mode_dial_press(&dial, 1, &backend, 1190u));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    /* Near a detent but not exactly on it (e.g. P with a picture profile on):
     * settling on that detent applies it. */
    camera.writable = ZVP_DIAL_ALL_MODES;
    camera.exact = false;
    step(&dial, &backend, 1, 1200u);
    step(&dial, &backend, -1, 1220u);
    assert(zvp_mode_dial_confirm(&dial, &backend, 1240u, &request));
    assert(request.mode == ZVP_DIAL_P && dial.phase == ZVP_DIAL_APPLYING);
    camera.exact = true;
    zvp_mode_dial_complete(&dial, &backend, &request, true, 1250u);
    assert(dial.phase == ZVP_DIAL_CONFIRMED);

    camera.active = ZVP_DIAL_S;
    step(&dial, &backend, -1, 1500u);
    assert(dial.actual == ZVP_DIAL_S && dial.candidate == ZVP_DIAL_A);
    zvp_mode_dial_cancel(&dial);
    assert(!zvp_mode_dial_tick(&dial, &backend, 3000u, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    assert(zvp_mode_dial_press(&dial, -1, &backend, 3010u));
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_NONE, 2u);
    zvp_mode_dial_release(&dial, -1, 3020u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 4000u, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);
    assert(!zvp_mode_dial_press(&dial, -1, &backend, 4010u));
}

static void test_failure_timeout_and_late_results(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_request_t rejected, mismatch, inexact, expired, slow, fresh;
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    step(&dial, &backend, 1, 0u);
    assert(zvp_mode_dial_confirm(&dial, &backend, 20u, &rejected));
    const unsigned before_reject = camera.reads;
    zvp_mode_dial_complete(&dial, &backend, &rejected, false, 25u);
    assert(camera.reads == before_reject + 1u);
    assert(dial.phase == ZVP_DIAL_REJECTED);

    step(&dial, &backend, 1, 30u);
    assert(zvp_mode_dial_confirm(&dial, &backend, 50u, &mismatch));
    camera.active = ZVP_DIAL_S;
    zvp_mode_dial_complete(&dial, &backend, &mismatch, true, 55u);
    assert(dial.phase == ZVP_DIAL_REJECTED);
    assert(dial.actual == ZVP_DIAL_S);

    /* The right detent but not every setting of it (e.g. profile not written). */
    step(&dial, &backend, 1, 60u);
    assert(dial.candidate == ZVP_DIAL_M);
    assert(zvp_mode_dial_confirm(&dial, &backend, 70u, &inexact));
    camera.active = ZVP_DIAL_M;
    camera.exact = false;
    zvp_mode_dial_complete(&dial, &backend, &inexact, true, 75u);
    assert(dial.phase == ZVP_DIAL_REJECTED);
    camera.active = ZVP_DIAL_S;
    camera.exact = true;

    step(&dial, &backend, 1, 100u);
    assert(dial.actual == ZVP_DIAL_S && dial.candidate == ZVP_DIAL_M);
    assert(zvp_mode_dial_confirm(&dial, &backend, 120u, &expired));
    const unsigned before_timeout = camera.reads;
    const uint64_t time_out = 120u + ZVP_DIAL_TIMEOUT_MS;
    assert(!zvp_mode_dial_tick(&dial, &backend, time_out - 1u, &fresh));
    assert(dial.phase == ZVP_DIAL_APPLYING);
    assert(!zvp_mode_dial_tick(&dial, &backend, time_out, &fresh));
    assert(camera.reads == before_timeout + 1u);
    assert(dial.phase == ZVP_DIAL_REJECTED);
    assert(!zvp_mode_dial_request_is_current(&dial, &expired));
    /* Still S: the rejection stays. Then the stock setter commits late (r107). */
    assert(!zvp_mode_dial_tick(&dial, &backend, time_out + 5u, &fresh));
    assert(dial.phase == ZVP_DIAL_REJECTED && dial.late_mode == ZVP_DIAL_M);
    camera.active = ZVP_DIAL_M;
    assert(!zvp_mode_dial_tick(&dial, &backend, time_out + 10u, &fresh));
    assert(dial.phase == ZVP_DIAL_CONFIRMED && dial.late_mode == ZVP_DIAL_MODE_UNKNOWN);
    camera.active = ZVP_DIAL_S;

    /* A slower scene (still/movie switch) extends its own deadline only. */
    zvp_mode_dial_set_apply_timeout(&dial, 4000u);
    assert(dial.apply_timeout_ms == ZVP_DIAL_TIMEOUT_MS);
    step(&dial, &backend, 1, 2000u);
    assert(zvp_mode_dial_confirm(&dial, &backend, 2010u, &slow));
    zvp_mode_dial_set_apply_timeout(&dial, 4000u);
    zvp_mode_dial_set_apply_timeout(&dial, 100u);
    assert(dial.apply_timeout_ms == 4000u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 2010u + ZVP_DIAL_TIMEOUT_MS, &fresh));
    assert(dial.phase == ZVP_DIAL_APPLYING);
    camera.active = ZVP_DIAL_M;
    zvp_mode_dial_complete(&dial, &backend, &slow, true, 2010u + 3000u);
    assert(dial.phase == ZVP_DIAL_CONFIRMED);
    camera.active = ZVP_DIAL_S;

    step(&dial, &backend, -1, 6000u);
    assert(zvp_mode_dial_confirm(&dial, &backend, 6030u, &fresh));
    assert(dial.apply_timeout_ms == ZVP_DIAL_TIMEOUT_MS); /* reset per request */
    assert(fresh.id != expired.id && zvp_mode_dial_request_is_current(&dial, &fresh));
    const unsigned before_stale = camera.reads;
    zvp_mode_dial_complete(&dial, &backend, &expired, true, 6031u);
    assert(camera.reads == before_stale && dial.phase == ZVP_DIAL_APPLYING);

    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 2u);
    assert(dial.phase == ZVP_DIAL_HIDDEN);
    assert(!zvp_mode_dial_request_is_current(&dial, &fresh));
    zvp_mode_dial_complete(&dial, &backend, &fresh, true, 6032u);
    assert(camera.reads == before_stale && dial.phase == ZVP_DIAL_HIDDEN);
}

static void test_visible_layout_and_active_marker(void)
{
    mock_camera_t camera = test_camera();
    camera.writable = ZVP_DIAL_ALL_MODES & ~ZVP_DIAL_MODE_BIT(ZVP_DIAL_AUTO);
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_layout_t layout;
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);
    assert(!zvp_mode_dial_layout(&dial, 0u, 640, 480, &layout));

    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
    step(&dial, &backend, -1, 0u);
    assert(dial.candidate == ZVP_DIAL_MEMORY_3);
    assert(zvp_mode_dial_rotation(&dial, ZVP_DIAL_ANIMATION_MS) -
           zvp_mode_dial_rotation(&dial, 0u) == -2 * ZVP_DIAL_STEP_MDEG);
    assert(!zvp_mode_dial_layout(&dial, 0u, 0, 480, &layout));
    assert(zvp_mode_dial_layout(&dial, ZVP_DIAL_ANIMATION_MS, 640, 480, &layout));
    assert(layout.center.x == 320 && layout.center.y == 240);
    assert(layout.radius > 0 && layout.radius < layout.center.y);
    assert(layout.step_mdeg == 45000);
    for (unsigned mode = 0; mode < ZVP_DIAL_MODE_COUNT; ++mode) {
        assert(layout.modes[mode].present); /* all eight detents, always */
        assert(layout.modes[mode].writable == (mode != ZVP_DIAL_AUTO));
    }
    const zvp_mode_dial_mark_t *top = &layout.modes[ZVP_DIAL_MEMORY_3];
    assert(top->selected && !top->active);
    assert(top->label.x == layout.center.x && top->label.y < layout.center.y);
    assert(top->marker.y > top->label.y);
    /* The unavailable AUTO still occupies its physical position left of the pointer. */
    assert(layout.modes[ZVP_DIAL_MEMORY_2].label.x > layout.center.x);
    assert(layout.modes[ZVP_DIAL_AUTO].label.x < layout.center.x);
    assert(!layout.modes[ZVP_DIAL_AUTO].selected);
    assert(layout.modes[ZVP_DIAL_P].label.x < layout.center.x);
    assert(layout.modes[ZVP_DIAL_P].active && !layout.modes[ZVP_DIAL_P].selected);
    /* Opposite the pointer: S, four detents away. */
    assert(layout.modes[ZVP_DIAL_S].label.x == layout.center.x);
    assert(layout.modes[ZVP_DIAL_S].label.y > layout.center.y);
    zvp_mode_dial_cancel(&dial);
    assert(!zvp_mode_dial_layout(&dial, 200u, 640, 480, &layout));
}

static void test_rapid_raw_input_direction_and_commit(void)
{
    const struct {
        uint32_t key;
        bool press;
        uint64_t at_ms;
    } packets[] = {
        { ZVP_KEY_ZOOM_T,     true,   0u },
        { ZVP_KEY_ZOOM_T_AUX, true,   1u },
        { ZVP_KEY_ZOOM_T,     true,   2u }, /* repeated main press */
        { ZVP_KEY_ZOOM_T,     false, 10u },
        { ZVP_KEY_ZOOM_T_AUX, false, 11u },
        { ZVP_KEY_ZOOM_T_AUX, true,  19u }, /* auxiliary precedes main */
        { ZVP_KEY_ZOOM_T,     true,  20u },
        { ZVP_KEY_ZOOM_T_AUX, false, 29u },
        { ZVP_KEY_ZOOM_T,     false, 30u },
        { ZVP_KEY_ZOOM_W,     true,  40u },
        { ZVP_KEY_ZOOM_W_AUX, true,  41u },
        { ZVP_KEY_ZOOM_W,     false, 50u },
        { ZVP_KEY_ZOOM_W_AUX, false, 51u },
    };
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_input_state_t input;
    zvp_mode_dial_t dial;
    zvp_input_init(&input, 0u);
    zvp_input_set_zoom_map(&input, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    zvp_input_set_mode_dial_ready(&input, true);
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    unsigned presses = 0;
    unsigned releases = 0;
    for (size_t i = 0; i < sizeof(packets) / sizeof(packets[0]); ++i) {
        uint32_t action = zvp_input_process_key(&input, packets[i].key,
                                                packets[i].press, packets[i].at_ms);
        assert(action & ZVP_ACT_CONSUME_SYS);
        uint32_t edge = action & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T);
        if (!edge) {
            continue;
        }
        int direction = edge == ZVP_ACT_MODE_DIAL_W ? -1 : 1;
        if (packets[i].press) {
            ++presses;
            assert(zvp_mode_dial_press(&dial, direction, &backend, packets[i].at_ms));
            const int32_t start = zvp_mode_dial_rotation(&dial, packets[i].at_ms);
            const int32_t end = zvp_mode_dial_rotation(&dial,
                                                       packets[i].at_ms + ZVP_DIAL_ANIMATION_MS);
            const int32_t travel = direction * (end - start);
            assert(travel > 0 && travel <= ZVP_DIAL_STEP_MDEG);
        } else {
            ++releases;
            zvp_mode_dial_release(&dial, direction, packets[i].at_ms);
        }
    }
    assert(presses == 3u && releases == 3u);
    assert(dial.actual == ZVP_DIAL_P && dial.candidate == ZVP_DIAL_A);
    zvp_mode_dial_request_t request;
    assert(!zvp_mode_dial_tick(&dial, &backend, 50u + ZVP_DIAL_SETTLE_MS - 1u, &request));
    assert(zvp_mode_dial_tick(&dial, &backend, 50u + ZVP_DIAL_SETTLE_MS, &request));
    assert(request.mode == ZVP_DIAL_A);
    zvp_mode_dial_request_t duplicate;
    assert(!zvp_mode_dial_tick(&dial, &backend, 51u + ZVP_DIAL_SETTLE_MS, &duplicate));
}

static void test_full_cycle_and_overlapping_releases(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    static const zvp_mode_dial_mode_t cycle[] = {
        ZVP_DIAL_A, ZVP_DIAL_S, ZVP_DIAL_M, ZVP_DIAL_MEMORY_1,
        ZVP_DIAL_MEMORY_2, ZVP_DIAL_MEMORY_3, ZVP_DIAL_AUTO, ZVP_DIAL_P,
    };
    zvp_mode_dial_request_t request;
    zvp_mode_dial_t dial;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
    uint64_t now = 0u;
    for (size_t i = 0; i < sizeof(cycle) / sizeof(cycle[0]); ++i) {
        step(&dial, &backend, 1, now);
        assert(dial.candidate == cycle[i]);
        now += 20u;
    }
    /* A full turn lands on the current detent: nothing is applied. */
    assert(zvp_mode_dial_rotation(&dial, now + ZVP_DIAL_ANIMATION_MS) == 0);
    assert(!zvp_mode_dial_tick(&dial, &backend, now + ZVP_DIAL_SETTLE_MS, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);

    assert(zvp_mode_dial_press(&dial, 1, &backend, 5000u));
    assert(zvp_mode_dial_press(&dial, -1, &backend, 5001u));
    zvp_mode_dial_release(&dial, 1, 5002u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 5100u, &request));
    assert(dial.phase == ZVP_DIAL_SELECTING);
    zvp_mode_dial_release(&dial, -1, 5900u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 5900u + ZVP_DIAL_SETTLE_MS, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);
}

static void test_eight_detents_and_long_hold(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = { read_mode, &camera };
    zvp_mode_dial_t dial;
    zvp_mode_dial_request_t request;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    assert(zvp_mode_dial_press(&dial, 1, &backend, 10u));
    assert(dial.candidate == ZVP_DIAL_A && dial.detents == 1u);
    uint64_t now = 10u + ZVP_DIAL_HOLD_MS;
    assert(!zvp_mode_dial_tick(&dial, &backend, now - 1u, &request));
    assert(dial.detents == 1u);
    for (int mode = ZVP_DIAL_S; mode <= ZVP_DIAL_MEMORY_3; ++mode) {
        assert(!zvp_mode_dial_tick(&dial, &backend, now, &request));
        assert(dial.candidate == (zvp_mode_dial_mode_t)mode);
        assert(zvp_mode_dial_rotation(&dial, now + ZVP_DIAL_ANIMATION_MS) -
               zvp_mode_dial_rotation(&dial, now) == ZVP_DIAL_STEP_MDEG);
        now += ZVP_DIAL_REPEAT_MS;
    }
    zvp_mode_dial_release(&dial, 1, now - 1u);
    assert(!zvp_mode_dial_tick(&dial, &backend, now, &request));
    assert(dial.candidate == ZVP_DIAL_MEMORY_3 && dial.detents == 6u);
    assert(!zvp_mode_dial_tick(&dial, &backend, now - 2u + ZVP_DIAL_SETTLE_MS, &request));
    assert(zvp_mode_dial_tick(&dial, &backend, now - 1u + ZVP_DIAL_SETTLE_MS, &request));
    assert(request.mode == ZVP_DIAL_MEMORY_3);
    camera.active = ZVP_DIAL_MEMORY_3;
    now += ZVP_DIAL_SETTLE_MS;
    zvp_mode_dial_complete(&dial, &backend, &request, true, now);
    assert(dial.actual == ZVP_DIAL_MEMORY_3 && dial.phase == ZVP_DIAL_CONFIRMED);

    /* Clockwise from 3 skips AUTO, and reversing skips it in the other direction. */
    camera.writable = ZVP_DIAL_ALL_MODES & ~ZVP_DIAL_MODE_BIT(ZVP_DIAL_AUTO);
    step(&dial, &backend, 1, now + 5u);
    assert(dial.candidate == ZVP_DIAL_P);
    assert(zvp_mode_dial_rotation(&dial, now + 5u + ZVP_DIAL_ANIMATION_MS) -
           zvp_mode_dial_rotation(&dial, now + 5u) == 2 * ZVP_DIAL_STEP_MDEG);
    step(&dial, &backend, -1, now + 200u);
    assert(dial.candidate == ZVP_DIAL_MEMORY_3);
    zvp_mode_dial_cancel(&dial);
    now += 300u;

    assert(zvp_mode_dial_press(&dial, -1, &backend, now + 5u));
    assert(dial.candidate == ZVP_DIAL_MEMORY_2);
    now += 5u + ZVP_DIAL_HOLD_MS + 2000u;
    assert(!zvp_mode_dial_tick(&dial, &backend, now, &request));
    assert(dial.candidate == ZVP_DIAL_MEMORY_1 && dial.detents == 10u);
    assert(zvp_mode_dial_rotation(&dial, now + ZVP_DIAL_ANIMATION_MS) -
           zvp_mode_dial_rotation(&dial, now) == -ZVP_DIAL_STEP_MDEG);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_NONE, 2u);
    assert(!zvp_mode_dial_tick(&dial, &backend, now + 5000u, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN && dial.detents == 10u);
}

static void test_continuous_speed_and_reversal(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = {read_mode, &camera};
    zvp_mode_dial_t dial;
    zvp_mode_dial_request_t request;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    assert(zvp_mode_dial_lever(&dial, 1, 1, &backend, 0u));
    assert(!zvp_mode_dial_tick(&dial, &backend, 100u, &request));
    int32_t slow_angle = zvp_mode_dial_rotation(&dial, 100u);
    assert(slow_angle > 0 && slow_angle < ZVP_DIAL_STEP_MDEG / 2);
    assert(zvp_mode_dial_lever(&dial, 1, 8, &backend, 100u));
    assert(zvp_mode_dial_rotation(&dial, 100u) == slow_angle);
    assert(!zvp_mode_dial_tick(&dial, &backend, 200u, &request));
    int32_t fast_angle = zvp_mode_dial_rotation(&dial, 200u);
    assert(fast_angle - slow_angle > slow_angle * 3);
    assert(zvp_mode_dial_lever(&dial, -1, 4, &backend, 200u));
    assert(zvp_mode_dial_rotation(&dial, 200u) == fast_angle);
    zvp_mode_dial_release(&dial, 1, 200u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 300u, &request));
    assert(zvp_mode_dial_rotation(&dial, 300u) < fast_angle);
    zvp_mode_dial_cancel(&dial);
    assert(!zvp_mode_dial_tick(&dial, &backend, 2000u, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);
}

static void test_binary_rocker_moves_at_fixed_speed_until_release(void)
{
    const uint64_t ticks_ms[] = {20u, 69u, 127u, 249u, 250u, 251u, 499u, 500u,
                                 700u, 924u, 1000u, 3999u, 4000u, 4001u, 8450u};
    const uint64_t release_ms = ticks_ms[sizeof ticks_ms / sizeof *ticks_ms - 1u];
    for (int direction = -1; direction <= 1; direction += 2) {
        mock_camera_t camera = test_camera();
        const zvp_mode_dial_backend_t backend = {read_mode, &camera};
        zvp_mode_dial_t dial;
        zvp_mode_dial_request_t request;
        zvp_mode_dial_init(&dial);
        zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

        assert(zvp_mode_dial_rocker(&dial, direction, &backend, 0u));
        assert(dial.phase == ZVP_DIAL_SELECTING && dial.moving);
        for (unsigned i = 0; i < sizeof ticks_ms / sizeof *ticks_ms; i++) {
            uint64_t now = ticks_ms[i];
            assert(zvp_mode_dial_rocker(&dial, direction, &backend, now));
            assert(!zvp_mode_dial_tick(&dial, &backend, now, &request));
            /* First frame, detent crossings, and a delayed callback use the same speed. */
            int32_t travel = (int32_t)now * 90;
            assert(zvp_mode_dial_rotation(&dial, now) == direction * (travel % 360000));
            assert(dial.detents == (unsigned)(travel + ZVP_DIAL_STEP_MDEG / 2 - 1) / ZVP_DIAL_STEP_MDEG);
        }
        assert(dial.detents == 17u);

        int32_t angle = zvp_mode_dial_rotation(&dial, release_ms);
        zvp_mode_dial_release(&dial, direction, release_ms);
        assert(!dial.moving && dial.snapping && dial.released);
        assert(zvp_mode_dial_rotation(&dial, release_ms) == angle);
        assert(!zvp_mode_dial_tick(&dial, &backend, release_ms + ZVP_DIAL_SETTLE_MS - 1u, &request));
        assert(zvp_mode_dial_tick(&dial, &backend, release_ms + ZVP_DIAL_SETTLE_MS, &request));
        assert(request.mode == dial.candidate && request.mode != ZVP_DIAL_P);
    }
}

static void test_short_binary_rocker_release_returns_to_origin(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = {read_mode, &camera};
    zvp_mode_dial_t dial;
    zvp_mode_dial_request_t request;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

    assert(zvp_mode_dial_rocker(&dial, -1, &backend, 0u));
    assert(!zvp_mode_dial_tick(&dial, &backend, 80u, &request));
    int32_t angle = zvp_mode_dial_rotation(&dial, 80u);
    assert(angle < 0 && angle > -ZVP_DIAL_STEP_MDEG / 2);
    zvp_mode_dial_release(&dial, -1, 80u);
    assert(dial.snapping && dial.candidate == ZVP_DIAL_P);
    assert(zvp_mode_dial_rotation(&dial, 80u) == angle);
    assert(zvp_mode_dial_rotation(&dial, 80u + dial.animation_ms) == 0);
    assert(!zvp_mode_dial_tick(&dial, &backend, 80u + ZVP_DIAL_SETTLE_MS, &request));
    assert(dial.phase == ZVP_DIAL_HIDDEN);
}

static void test_rocker_reversal_during_snap(void)
{
    for (int direction = -1; direction <= 1; direction += 2) {
        mock_camera_t camera = test_camera();
        const zvp_mode_dial_backend_t backend = {read_mode, &camera};
        zvp_mode_dial_t dial;
        zvp_mode_dial_request_t request;
        zvp_mode_dial_init(&dial);
        zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
        assert(zvp_mode_dial_rocker(&dial, direction, &backend, 0u));
        assert(!zvp_mode_dial_tick(&dial, &backend, 340u, &request));
        zvp_mode_dial_note_presented(&dial, dial.position_mdeg, 345u);
        zvp_mode_dial_release(&dial, direction, 350u);
        int32_t at_grab = zvp_mode_dial_rotation(&dial, 420u);
        assert(dial.snapping && direction * at_grab > 30600 && direction * at_grab < 45000);

        assert(zvp_mode_dial_rocker(&dial, -direction, &backend, 420u));
        assert(dial.moving && !dial.snapping && !dial.released);
        assert(zvp_mode_dial_rotation(&dial, 420u) == at_grab);
        assert(!zvp_mode_dial_tick(&dial, &backend, 720u, &request));
        assert(dial.position_mdeg == at_grab - direction * 27000);
        zvp_mode_dial_release(&dial, -direction, 720u);
        assert(dial.rotation_from_mdeg == at_grab - direction * 27000);
        assert(dial.candidate == ZVP_DIAL_P);
        assert(!zvp_mode_dial_tick(&dial, &backend, 350u + ZVP_DIAL_SETTLE_MS, &request));
        assert(dial.phase == ZVP_DIAL_SELECTING);
        assert(!zvp_mode_dial_tick(&dial, &backend, 720u + ZVP_DIAL_SETTLE_MS, &request));
        assert(dial.phase == ZVP_DIAL_HIDDEN);
    }
}

static void test_binary_rocker_snaps_to_last_pose_before_release(void)
{
    for (unsigned later_frame_is_visible = 0; later_frame_is_visible <= 1; later_frame_is_visible++) {
        mock_camera_t camera = test_camera();
        const zvp_mode_dial_backend_t backend = {read_mode, &camera};
        zvp_mode_dial_t dial;
        zvp_mode_dial_request_t request;
        zvp_mode_dial_init(&dial);
        zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);

        assert(zvp_mode_dial_rocker(&dial, 1, &backend, 100u));
        assert(!zvp_mode_dial_tick(&dial, &backend, 240u, &request));
        int32_t early_angle = dial.position_mdeg;
        assert(early_angle > 0 && early_angle < ZVP_DIAL_STEP_MDEG / 2);
        zvp_mode_dial_note_presented(&dial, early_angle, 310u);

        assert(!zvp_mode_dial_tick(&dial, &backend, 370u, &request));
        int32_t later_angle = dial.position_mdeg;
        assert(later_angle > ZVP_DIAL_STEP_MDEG / 2 && later_angle < ZVP_DIAL_STEP_MDEG);
        zvp_mode_dial_note_presented(&dial, later_angle, 390u);

        /* The release can arrive while the later frame is still being drawn. */
        uint64_t released_at = later_frame_is_visible ? 395u : 385u;
        zvp_mode_dial_release(&dial, 1, released_at);
        assert(dial.rotation_from_mdeg == (later_frame_is_visible ? later_angle : early_angle));
        assert(dial.candidate == (later_frame_is_visible ? ZVP_DIAL_A : ZVP_DIAL_P));
        assert(zvp_mode_dial_tick(&dial, &backend, released_at + ZVP_DIAL_SETTLE_MS, &request) ==
               (later_frame_is_visible != 0));
    }
}

static void test_halfway_and_skipped_stop(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = {read_mode, &camera};
    zvp_mode_dial_t dial;
    zvp_mode_dial_request_t request;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
    const struct {
        int direction;
        int32_t travel;
        zvp_mode_dial_mode_t stop;
        int32_t end_angle;
        bool skip_auto;
    } cases[] = {
        { 1, 22050, ZVP_DIAL_P, 0, false },
        { 1, 22500, ZVP_DIAL_P, 0, false },
        { 1, 22950, ZVP_DIAL_A, 45000, false },
        {-1, 22500, ZVP_DIAL_P, 0, false },
        {-1, 22950, ZVP_DIAL_AUTO, -45000, false },
        {-1, 45000, ZVP_DIAL_P, 0, true },
        {-1, 45900, ZVP_DIAL_MEMORY_3, -90000, true },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        camera.writable = ZVP_DIAL_ALL_MODES;
        if (cases[i].skip_auto) {
            camera.writable &= ~ZVP_DIAL_MODE_BIT(ZVP_DIAL_AUTO);
        }
        assert(zvp_mode_dial_lever(&dial, cases[i].direction, 1, &backend, 100u));
        /* Put the disc exactly on both sides of the half-detent rule. */
        int32_t angle = cases[i].travel * cases[i].direction;
        dial.position_mdeg = angle;
        zvp_mode_dial_release(&dial, cases[i].direction, 100u);
        assert(dial.candidate == cases[i].stop && dial.snapping && !dial.moving);
        assert(zvp_mode_dial_rotation(&dial, 100u) == angle);
        int32_t near_start = zvp_mode_dial_rotation(&dial, 101u);
        int32_t middle = zvp_mode_dial_rotation(&dial, 100u + dial.animation_ms / 2u);
        int32_t end = zvp_mode_dial_rotation(&dial, 100u + dial.animation_ms);
        assert(end == cases[i].end_angle);
        if (end > angle) {
            assert(near_start >= angle && middle > near_start && middle < end);
        } else {
            assert(near_start <= angle && middle < near_start && middle > end);
        }
        assert(!zvp_mode_dial_tick(&dial, &backend, 100u + ZVP_DIAL_SETTLE_MS - 1u, &request));
        bool wrote = zvp_mode_dial_tick(&dial, &backend, 100u + ZVP_DIAL_SETTLE_MS, &request);
        assert(wrote == (cases[i].stop != ZVP_DIAL_P));
        if (wrote) {
            assert(request.mode == cases[i].stop);
            zvp_mode_dial_complete(&dial, &backend, &request, false, 701u);
        }
        zvp_mode_dial_cancel(&dial);
    }
}

static void test_confirm_while_lever_is_moving(void)
{
    mock_camera_t camera = test_camera();
    const zvp_mode_dial_backend_t backend = {read_mode, &camera};
    zvp_mode_dial_t dial;
    zvp_mode_dial_request_t request;
    zvp_mode_dial_init(&dial);
    zvp_mode_dial_set_context(&dial, ZVP_DIAL_CONTEXT_STILL, 1u);
    assert(zvp_mode_dial_lever(&dial, 1, 8, &backend, 0u));
    assert(!zvp_mode_dial_tick(&dial, &backend, 100u, &request));
    int32_t angle = zvp_mode_dial_rotation(&dial, 100u);
    assert(angle > 22500 && angle < 45000);
    assert(zvp_mode_dial_confirm(&dial, &backend, 100u, &request));
    assert(request.mode == ZVP_DIAL_A && !dial.moving);
    assert(zvp_mode_dial_rotation(&dial, 100u) == angle);
    zvp_mode_dial_release(&dial, 1, 125u);
    assert(!zvp_mode_dial_tick(&dial, &backend, 800u, &request));
    assert(dial.phase == ZVP_DIAL_APPLYING);
}

int main(void)
{
    test_continuous_speed_and_reversal();
    test_binary_rocker_moves_at_fixed_speed_until_release();
    test_short_binary_rocker_release_returns_to_origin();
    test_rocker_reversal_during_snap();
    test_binary_rocker_snaps_to_last_pose_before_release();
    test_halfway_and_skipped_stop();
    test_wrap_and_animation();
    test_release_debounce_and_single_request();
    test_availability_rejection_and_cancellation();
    test_failure_timeout_and_late_results();
    test_visible_layout_and_active_marker();
    test_rapid_raw_input_direction_and_commit();
    test_full_cycle_and_overlapping_releases();
    test_eight_detents_and_long_hold();
    test_confirm_while_lever_is_moving();
    puts("Virtual mode dial state and backend tests passed");
    return 0;
}
