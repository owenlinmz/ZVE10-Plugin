#include "zvp_abi.h"
#include "zvp_core.h"
#include "zvp_mode_dial_driver.h"
#include "zvp_mode_dial_layout.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Stand-in for exposure model 11, Picture Profile and the body MODE selection. */
typedef struct {
    int32_t raw;        /* exposure mode in the selected category */
    int pp;             /* 0 = off, 1..10 */
    uint8_t category;
    bool readable;
    bool apply_ok;
    bool pp_ok;
    bool async;          /* setters accepted, model updates later */
    int32_t requested;
    int requested_pp;
    unsigned reads;
    unsigned writes;
    unsigned pp_writes;
} mock_camera_t;

static bool mock_read(void *user, int32_t *out_raw)
{
    mock_camera_t *m = user;
    m->reads++;
    if (!m->readable) {
        return false;
    }
    *out_raw = m->raw;
    return true;
}

static bool mock_apply(void *user, int32_t raw)
{
    mock_camera_t *m = user;
    if (!m->apply_ok) {
        return false;
    }
    m->writes++;
    m->requested = raw;
    if (!m->async) {
        m->raw = raw;
    }
    return true;
}

static bool mock_read_pp(void *user, int *out_pp)
{
    mock_camera_t *m = user;
    if (!m->pp_ok) {
        return false;
    }
    *out_pp = m->pp;
    return true;
}

static bool mock_apply_pp(void *user, int pp)
{
    mock_camera_t *m = user;
    if (!m->pp_ok) {
        return false;
    }
    m->pp_writes++;
    m->requested_pp = pp;
    if (!m->async) {
        m->pp = pp;
    }
    return true;
}

static bool mock_read_category(void *user, uint8_t *out)
{
    mock_camera_t *m = user;
    *out = m->category;
    return m->category != ZVP_DIAL_CATEGORY_UNKNOWN;
}

typedef struct {
    mock_camera_t cam;
    zvp_mode_dial_driver_t drv;
    zvp_mode_dial_event_queue_t queue;
    zvp_mode_dial_env_t env;
    zvp_mode_dial_step_result_t out;
} rig_t;

static void rig_init(rig_t *r, uint8_t category, int32_t raw, int pp)
{
    memset(r, 0, sizeof(*r));
    r->cam = (mock_camera_t){
        .raw = raw, .pp = pp, .category = category,
        .readable = true, .apply_ok = true, .pp_ok = true,
    };
    zvp_mode_dial_driver_ops_t ops = {
        mock_read, mock_apply, mock_read_pp, mock_apply_pp,
        mock_read_category, &r->cam,
    };
    zvp_mode_dial_driver_init(&r->drv, &ops);
    zvp_mode_dial_queue_init(&r->queue);
    r->env = (zvp_mode_dial_env_t){ .enabled = true, .standby = true, .category = category };
}

static void rig_step(rig_t *r, uint64_t now)
{
    r->env.category = r->cam.category;
    zvp_mode_dial_driver_step(&r->drv, &r->env, &r->queue, now, &r->out);
}

static void push(rig_t *r, uint8_t kind, uint64_t at)
{
    assert(zvp_mode_dial_queue_push(&r->queue, kind, at));
}

static void turn(rig_t *r, int detents, uint64_t at)
{
    uint8_t press = detents > 0 ? ZVP_DIAL_EV_T_PRESS : ZVP_DIAL_EV_W_PRESS;
    uint8_t release = detents > 0 ? ZVP_DIAL_EV_T_RELEASE : ZVP_DIAL_EV_W_RELEASE;
    int count = detents > 0 ? detents : -detents;
    for (int i = 0; i < count; ++i) {
        push(r, press, at + (uint64_t)i * 20u);
        push(r, release, at + (uint64_t)i * 20u + 10u);
    }
}

static void test_raw_mapping_and_scenes(void)
{
    zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
    zvp_mode_dial_default_scenes(scenes);
    for (int mode = ZVP_DIAL_P; mode <= ZVP_DIAL_M; ++mode) {
        zvp_mode_dial_mode_t read_mode = ZVP_DIAL_MODE_UNKNOWN;
        assert(zvp_mode_dial_mode_from_raw(mode + 1, &read_mode));
        assert(read_mode == (zvp_mode_dial_mode_t)mode);
        assert(scenes[mode].exposure_raw == mode + 1);
        assert(scenes[mode].picture_profile == ZVP_DIAL_PP_KEEP);
    }
    const int profiles[] = {ZVP_DIAL_PP_OFF, 7, 8};
    for (int i = 0; i < 3; ++i) {
        const zvp_mode_dial_scene_t *scene = &scenes[ZVP_DIAL_MEMORY_1 + i];
        assert(scene->exposure_raw == ZVP_EXP_RAW_M);
        assert(scene->picture_profile == profiles[i]);
    }
    assert(scenes[ZVP_DIAL_AUTO].exposure_raw == 0);
    assert(scenes[ZVP_DIAL_AUTO].picture_profile == ZVP_DIAL_PP_KEEP);
    assert(!zvp_mode_dial_mode_from_raw(0, NULL));
}

static void test_queue_order_overflow_and_actions(void)
{
    zvp_mode_dial_event_queue_t q;
    zvp_mode_dial_event_t ev;
    zvp_mode_dial_queue_init(&q);
    assert(!zvp_mode_dial_queue_pending(&q) && !zvp_mode_dial_queue_pop(&q, &ev));

    /* Wrap the ring several times. */
    for (uint32_t round = 0u; round < 3u; ++round) {
        for (uint32_t i = 0u; i < ZVP_DIAL_EVENT_QUEUE_SIZE; ++i) {
            assert(zvp_mode_dial_queue_push(&q, (uint8_t)(1u + i % 6u), round * 100u + i));
        }
        assert(!zvp_mode_dial_queue_push(&q, ZVP_DIAL_EV_CANCEL, 999u));
        for (uint32_t i = 0u; i < ZVP_DIAL_EVENT_QUEUE_SIZE; ++i) {
            assert(zvp_mode_dial_queue_pending(&q));
            assert(zvp_mode_dial_queue_pop(&q, &ev));
            assert(ev.kind == (uint8_t)(1u + i % 6u) && ev.at_ms == round * 100u + i);
        }
        assert(!zvp_mode_dial_queue_pop(&q, &ev));
    }
    assert(q.dropped == 3u);

    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS, true, 1u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_W, false, 2u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_T, true, 3u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_T, false, 4u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_CONFIRM | ZVP_ACT_CONSUME_SYS, true, 5u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_MODE_DIAL_CANCEL, true, 6u);
    zvp_mode_dial_queue_push_actions(&q, ZVP_ACT_CONSUME_SYS | ZVP_ACT_NAV_UP, true, 7u);
    static const uint8_t kinds[] = {
        ZVP_DIAL_EV_W_PRESS, ZVP_DIAL_EV_W_RELEASE, ZVP_DIAL_EV_T_PRESS,
        ZVP_DIAL_EV_T_RELEASE, ZVP_DIAL_EV_CONFIRM, ZVP_DIAL_EV_CANCEL,
    };
    for (size_t i = 0; i < sizeof(kinds); ++i) {
        assert(zvp_mode_dial_queue_pop(&q, &ev));
        assert(ev.kind == kinds[i] && ev.at_ms == i + 1u);
    }
    assert(!zvp_mode_dial_queue_pop(&q, &ev));
}

static void test_reading_places_camera_state(void)
{
    rig_t r;
    zvp_mode_dial_reading_t reading;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 8);
    rig_step(&r, 0u);
    assert(zvp_mode_dial_driver_read(&r.drv, &reading));
    assert(reading.active == ZVP_DIAL_M && reading.exact);
    assert(reading.writable == (ZVP_DIAL_ALL_MODES & ~ZVP_DIAL_MODE_BIT(ZVP_DIAL_AUTO)));

    r.cam.pp_ok = false;
    rig_step(&r, 10u);
    assert(zvp_mode_dial_driver_read(&r.drv, &reading));
    assert(reading.active == ZVP_DIAL_M && reading.exact);
    assert(r.out.ready && reading.writable == ZVP_DIAL_PASM_MODES);

    r.cam.raw = 6; /* unknown original mode, shown near unverified AUTO */
    assert(zvp_mode_dial_driver_read(&r.drv, &reading));
    assert(reading.active == ZVP_DIAL_AUTO && !reading.exact);
    assert(r.drv.last_raw == 6);

    r.cam.readable = false;
    assert(!zvp_mode_dial_driver_read(&r.drv, &reading));
}

static void test_presets_and_plain_m_in_each_category(void)
{
    const uint8_t categories[] = {
        ZVP_DIAL_CATEGORY_STILL, ZVP_DIAL_CATEGORY_MOVIE, ZVP_DIAL_CATEGORY_SQ,
    };
    const int profiles[] = {ZVP_DIAL_PP_OFF, 7, 8};
    for (unsigned category = 0; category < sizeof(categories) / sizeof(categories[0]); ++category) {
        for (int i = 0; i < 3; ++i) {
            rig_t r;
            rig_init(&r, categories[category], ZVP_EXP_RAW_P, 4);
            rig_step(&r, 0u);
            turn(&r, 4 + i, 10u);
            push(&r, ZVP_DIAL_EV_CONFIRM, 150u);
            rig_step(&r, 160u);
            assert(r.out.confirmed &&
                   r.drv.dial.actual == (zvp_mode_dial_mode_t)(ZVP_DIAL_MEMORY_1 + i));
            assert(r.cam.category == categories[category] && r.cam.raw == ZVP_EXP_RAW_M);
            assert(r.cam.pp == profiles[i] && r.cam.writes == 1u && r.cam.pp_writes == 1u);

            /* Select plain M. It shares the exposure value and preserves the current PP. */
            rig_step(&r, 2000u);
            turn(&r, -(1 + i), 2010u);
            push(&r, ZVP_DIAL_EV_CONFIRM, 2080u);
            rig_step(&r, 2090u);
            assert(r.out.confirmed && r.drv.dial.actual == ZVP_DIAL_M);
            assert(r.cam.category == categories[category] && r.cam.pp == profiles[i]);
            assert(r.cam.writes == 1u && r.cam.pp_writes == 1u);

            /* Plain S changes exposure and preserves PP too. */
            rig_step(&r, 3000u);
            turn(&r, -1, 3010u);
            push(&r, ZVP_DIAL_EV_CONFIRM, 3040u);
            rig_step(&r, 3050u);
            assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_S);
            assert(r.cam.category == categories[category] && r.cam.pp == profiles[i]);
        }
    }
}

static void test_picture_profile_waits_for_m_and_mode_change_stops_it(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_MOVIE, ZVP_EXP_RAW_A, ZVP_DIAL_PP_OFF);
    r.cam.async = true;
    rig_step(&r, 0u);
    turn(&r, 4, 10u); /* A -> 2 */
    push(&r, ZVP_DIAL_EV_CONFIRM, 110u);
    rig_step(&r, 115u);
    assert(r.drv.pending_valid && r.cam.requested == ZVP_EXP_RAW_M && r.cam.pp_writes == 0u);
    r.cam.raw = r.cam.requested;
    rig_step(&r, 125u);
    assert(r.cam.pp_writes == 1u && r.cam.requested_pp == 7 && !r.out.confirmed);
    r.cam.pp = r.cam.requested_pp;
    rig_step(&r, 140u);
    assert(r.out.confirmed && r.cam.category == ZVP_DIAL_CATEGORY_MOVIE);

    /* The body is switched while a second request waits for its M readback. */
    r.cam.raw = ZVP_EXP_RAW_A;
    rig_step(&r, 2000u);
    turn(&r, 5, 2010u); /* A -> 3 */
    push(&r, ZVP_DIAL_EV_CONFIRM, 2130u);
    rig_step(&r, 2140u);
    assert(r.drv.pending_valid && r.cam.pp_writes == 1u);
    r.cam.category = ZVP_DIAL_CATEGORY_SQ;
    r.cam.raw = r.cam.requested;
    rig_step(&r, 2150u);
    assert(!r.drv.pending_valid && !r.out.visible && !r.out.confirmed);
    assert(r.cam.category == ZVP_DIAL_CATEGORY_SQ && r.cam.pp_writes == 1u);
}

static void test_auto_is_skipped_when_unavailable(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);
    turn(&r, -1, 10u); /* P -> 3, past AUTO */
    rig_step(&r, 30u);
    assert(r.drv.dial.candidate == ZVP_DIAL_MEMORY_3 && r.out.visible);
    turn(&r, 1, 50u); /* 3 -> P, past AUTO */
    rig_step(&r, 70u); /* the UI shows the release before its settle delay ends */
    rig_step(&r, 60u + ZVP_DIAL_SETTLE_MS);
    assert(r.cam.writes == 0u && r.cam.pp_writes == 0u);
    assert(r.cam.raw == ZVP_EXP_RAW_P);
    assert(!r.out.visible && r.out.ready);

    /* A verified AUTO raw can be supplied through the scene table. */
    zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
    zvp_mode_dial_default_scenes(scenes);
    scenes[ZVP_DIAL_AUTO].exposure_raw = 9;
    zvp_mode_dial_driver_set_scenes(&r.drv, scenes);
    turn(&r, -1, 2000u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 2020u);
    rig_step(&r, 2030u);
    assert(r.out.confirmed && r.cam.raw == 9);

    rig_t sq;
    rig_init(&sq, ZVP_DIAL_CATEGORY_SQ, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    zvp_mode_dial_driver_set_scenes(&sq.drv, scenes);
    rig_step(&sq, 0u);
    turn(&sq, -1, 10u);
    rig_step(&sq, 25u);
    assert(sq.drv.dial.candidate == ZVP_DIAL_MEMORY_3);
    push(&sq, ZVP_DIAL_EV_CONFIRM, 30u);
    rig_step(&sq, 40u);
    assert(sq.out.confirmed && sq.cam.raw == ZVP_EXP_RAW_M && sq.cam.pp == 8);
}

static void test_iauto_scene(uint8_t category)
{
    zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
    zvp_mode_dial_default_scenes(scenes);
    scenes[ZVP_DIAL_AUTO].exposure_raw = ZVP_EXP_CODE_IAUTO;

    /* P -> AUTO is one W detent; the runtime reports iAuto as the plug-in code. */
    rig_t r;
    rig_init(&r, category, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    zvp_mode_dial_driver_set_scenes(&r.drv, scenes);
    rig_step(&r, 0u);
    zvp_mode_dial_reading_t reading;
    assert(zvp_mode_dial_driver_read(&r.drv, &reading));
    assert(reading.writable == ZVP_DIAL_ALL_MODES);
    turn(&r, -1, 10u);
    rig_step(&r, 25u);
    assert(r.drv.dial.candidate == ZVP_DIAL_AUTO);
    push(&r, ZVP_DIAL_EV_CONFIRM, 30u);
    rig_step(&r, 40u);
    assert(r.out.confirmed && r.drv.dial.actual == ZVP_DIAL_AUTO);
    assert(r.cam.raw == ZVP_EXP_CODE_IAUTO && r.cam.pp == ZVP_DIAL_PP_OFF);
    assert(zvp_mode_dial_driver_read(&r.drv, &reading));
    assert(reading.active == ZVP_DIAL_AUTO && reading.exact);

    /* AUTO -> P is one T detent and writes plain P. */
    rig_step(&r, 2000u);
    turn(&r, 1, 2010u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 2030u);
    rig_step(&r, 2040u);
    assert(r.out.confirmed && r.drv.dial.actual == ZVP_DIAL_P && r.cam.raw == ZVP_EXP_RAW_P);
    assert(r.cam.writes == 2u);

    /* AUTO -> 2 waits for the engine to restart before it writes PP7. */
    rig_t slow;
    rig_init(&slow, category, ZVP_EXP_CODE_IAUTO, ZVP_DIAL_PP_OFF);
    zvp_mode_dial_driver_set_scenes(&slow.drv, scenes);
    slow.cam.async = true;
    rig_step(&slow, 0u);
    turn(&slow, -2, 10u);
    push(&slow, ZVP_DIAL_EV_CONFIRM, 50u);
    rig_step(&slow, 60u);
    assert(slow.drv.dial.phase == ZVP_DIAL_APPLYING && slow.cam.requested == ZVP_EXP_RAW_M);
    zvp_mode_dial_set_apply_timeout(&slow.drv.dial, 12000u);
    rig_step(&slow, 7000u);
    assert(slow.drv.dial.phase == ZVP_DIAL_APPLYING && slow.cam.pp_writes == 0u);
    slow.cam.raw = slow.cam.requested;
    rig_step(&slow, 7010u);
    assert(slow.cam.pp_writes == 1u && slow.cam.requested_pp == 7 && !slow.out.confirmed);
    slow.cam.pp = slow.cam.requested_pp;
    rig_step(&slow, 7100u);
    assert(slow.out.confirmed && slow.drv.dial.actual == ZVP_DIAL_MEMORY_2);

}

static void test_async_readback_and_timeout(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    r.cam.async = true;
    rig_step(&r, 0u);

    turn(&r, 1, 10u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 30u);
    rig_step(&r, 40u);
    assert(r.out.applied && !r.out.confirmed);
    /* The confirm closes the disc at once: the camera catches up behind it. */
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && !r.out.visible && r.out.ready);
    turn(&r, 1, 50u); /* absorbed while applying */
    rig_step(&r, 70u);
    assert(r.drv.dial.candidate == ZVP_DIAL_A && r.cam.writes == 1u && !r.out.visible);

    r.cam.raw = r.cam.requested; /* the model catches up */
    rig_step(&r, 120u);
    assert(r.out.confirmed && r.drv.dial.phase == ZVP_DIAL_CONFIRMED && !r.out.visible);
    rig_step(&r, 1000u);
    assert(!r.out.visible);

    /* A write that never lands is rejected after the timeout. */
    turn(&r, 1, 1010u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 1030u);
    rig_step(&r, 1040u);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.cam.requested == ZVP_EXP_RAW_S);
    rig_step(&r, 1030u + ZVP_DIAL_TIMEOUT_MS - 1u);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.cam.writes == 2u);
    rig_step(&r, 1030u + ZVP_DIAL_TIMEOUT_MS);
    /* Only a failure brings the disc back, to show what the camera kept. */
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED && r.drv.confirms == 1u && r.out.visible);
    /* A late landing while the rejection is shown is reported as what the camera
     * did (QEMU r107: the stock getter caught up after the deadline). The request
     * itself stays closed: nothing is written again. */
    r.cam.raw = ZVP_EXP_RAW_S;
    rig_step(&r, 1030u + ZVP_DIAL_TIMEOUT_MS + 10u);
    assert(r.drv.dial.phase == ZVP_DIAL_CONFIRMED && r.drv.confirms == 1u && !r.out.visible);
    assert(!r.drv.pending_valid && r.cam.writes == 2u);
    rig_step(&r, 1030u + ZVP_DIAL_TIMEOUT_MS + 10u + ZVP_DIAL_CONFIRM_MS);
    assert(!r.out.visible && r.cam.writes == 2u);

    /* A write that never lands at all is still rejected, then hidden. */
    turn(&r, 1, 5000u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 5020u);
    rig_step(&r, 5030u);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.cam.writes == 3u);
    rig_step(&r, 5020u + ZVP_DIAL_TIMEOUT_MS);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED);
    rig_step(&r, 5020u + ZVP_DIAL_TIMEOUT_MS + ZVP_DIAL_REJECT_MS);
    assert(!r.out.visible && r.cam.writes == 3u);
}

static void test_interruptions(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_A, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);
    uint32_t gen = r.drv.generation;

    turn(&r, 1, 10u);
    rig_step(&r, 30u);
    assert(r.out.visible);

    /* Recording / playback: hide, drop the gesture, no write. */
    r.env.interrupted = true;
    zvp_mode_dial_driver_step(&r.drv, &r.env, &r.queue, 50u, &r.out);
    assert(!r.out.visible && !r.out.ready && r.drv.generation == gen + 1u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 60u);
    zvp_mode_dial_driver_step(&r.drv, &r.env, &r.queue, 2000u, &r.out);
    assert(r.cam.writes == 0u && !r.out.visible);
    r.env.interrupted = false;
    rig_step(&r, 2010u);
    assert(r.out.ready && !r.out.visible && r.drv.generation == gen + 2u);

    /* Away from shooting standby (camera menu), selection cannot start. */
    r.env.standby = false;
    rig_step(&r, 3010u);
    assert(!r.out.ready);
    turn(&r, 1, 3020u);
    rig_step(&r, 3040u);
    assert(!r.out.visible);
    r.env.standby = true;

    /* Feature switched off: never ready. */
    r.env.enabled = false;
    zvp_mode_dial_driver_step(&r.drv, &r.env, &r.queue, 3100u, &r.out);
    assert(!r.out.ready && !r.out.visible);
}

static void test_external_category_change_cancels_selection(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_MOVIE, ZVP_EXP_RAW_P, 7);
    rig_step(&r, 0u);
    turn(&r, 1, 10u);
    rig_step(&r, 30u);
    assert(r.out.visible && r.drv.dial.candidate == ZVP_DIAL_A);

    r.cam.category = ZVP_DIAL_CATEGORY_STILL;
    push(&r, ZVP_DIAL_EV_CONFIRM, 40u);
    rig_step(&r, 50u);
    assert(!r.out.visible && r.out.ready);
    assert(r.cam.writes == 0u && r.cam.pp_writes == 0u);
}

static void test_unreadable_and_failed_writes(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    r.cam.readable = false;
    rig_step(&r, 0u);
    assert(!r.out.ready);
    turn(&r, 1, 10u);
    rig_step(&r, 30u);
    assert(!r.out.visible);

    r.cam.readable = true;
    r.cam.apply_ok = false;
    rig_step(&r, 50u);
    assert(r.out.ready);
    turn(&r, 1, 60u);
    push(&r, ZVP_DIAL_EV_CONFIRM, 80u);
    rig_step(&r, 90u);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED && r.drv.apply_failures == 1u);
    assert(r.cam.raw == ZVP_EXP_RAW_P);

    /* Unknown category: not ready at all. */
    r.cam.apply_ok = true;
    r.cam.category = ZVP_DIAL_CATEGORY_UNKNOWN;
    rig_step(&r, 2000u);
    assert(!r.out.ready && !r.out.visible);
}

static void test_stalled_ui_replays_deadlines_in_order(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);

    /* The UI thread stalls; the settle deadline (100 + 600) lies between two events. */
    push(&r, ZVP_DIAL_EV_T_PRESS, 50u);
    push(&r, ZVP_DIAL_EV_T_RELEASE, 100u);
    push(&r, ZVP_DIAL_EV_T_PRESS, 900u);
    push(&r, ZVP_DIAL_EV_T_RELEASE, 950u);
    rig_step(&r, 1000u);
    assert(r.cam.writes == 1u && r.cam.raw == ZVP_EXP_RAW_A);
    assert(r.drv.dial.phase == ZVP_DIAL_SELECTING);
    assert(r.drv.dial.actual == ZVP_DIAL_A && r.drv.dial.candidate == ZVP_DIAL_S);

    /* Events stamped before the previous step are clamped, not replayed backwards. */
    push(&r, ZVP_DIAL_EV_CANCEL, 500u);
    rig_step(&r, 1010u);
    assert(!r.out.visible && r.drv.last_ms == 1010u);

    /* r109: the UI sees a release only after its settle delay; the MENU press that
     * followed arrives one tick later and must still cancel. */
    push(&r, ZVP_DIAL_EV_W_PRESS, 2000u);
    push(&r, ZVP_DIAL_EV_W_RELEASE, 2050u);
    rig_step(&r, 3000u);
    assert(r.drv.dial.phase == ZVP_DIAL_SELECTING && r.cam.writes == 1u);
    push(&r, ZVP_DIAL_EV_CANCEL, 2052u);
    rig_step(&r, 3020u);
    assert(!r.out.visible && r.cam.writes == 1u && r.cam.raw == ZVP_EXP_RAW_A);

    /* Without a cancel the late release still commits, ZVP_DIAL_LATE_SETTLE_MS later. */
    push(&r, ZVP_DIAL_EV_W_PRESS, 4000u);
    push(&r, ZVP_DIAL_EV_W_RELEASE, 4050u);
    rig_step(&r, 5000u);
    rig_step(&r, 5000u + ZVP_DIAL_LATE_SETTLE_MS - 1u);
    assert(r.drv.dial.phase == ZVP_DIAL_SELECTING && r.cam.writes == 1u);
    rig_step(&r, 5000u + ZVP_DIAL_LATE_SETTLE_MS);
    assert(r.cam.writes == 2u && r.cam.raw == ZVP_EXP_RAW_P);
}

static void test_long_hold_skips_unavailable_detents(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);
    push(&r, ZVP_DIAL_EV_T_PRESS, 0u);
    rig_step(&r, 10u);
    assert(r.drv.dial.candidate == ZVP_DIAL_A);
    static const zvp_mode_dial_mode_t next[] = {
        ZVP_DIAL_S, ZVP_DIAL_M, ZVP_DIAL_MEMORY_1, ZVP_DIAL_MEMORY_2,
        ZVP_DIAL_MEMORY_3, ZVP_DIAL_P, ZVP_DIAL_A,
    };
    for (unsigned i = 0; i < sizeof(next) / sizeof(next[0]); ++i) {
        rig_step(&r, ZVP_DIAL_HOLD_MS + i * ZVP_DIAL_REPEAT_MS);
        assert(r.drv.dial.candidate == next[i]);
    }
    uint64_t released = ZVP_DIAL_HOLD_MS + 6u * ZVP_DIAL_REPEAT_MS + 5u;
    push(&r, ZVP_DIAL_EV_T_RELEASE, released);
    rig_step(&r, released + 10u);
    rig_step(&r, released + ZVP_DIAL_SETTLE_MS);
    assert(r.cam.writes == 1u && r.cam.raw == ZVP_EXP_RAW_A && r.cam.pp_writes == 0u);
}

static void test_input_ownership_for_mode_dial(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0u);

    /* Selecting the dial on one end keeps the other end independent. */
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_WB);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_MODE_DIAL && st.zoom_t_func == ZVP_ZOOM_FUNC_WB);
    assert(zvp_zoom_func_target_keycode(&st, true) == 0u);
    assert(zvp_zoom_func_target_keycode(&st, false) == ZVP_KEY_CUSTOM4);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_STOCK && st.zoom_t_func == ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(zvp_zoom_func_target_keycode(&st, true) == 0u);
    assert(zvp_zoom_func_target_keycode(&st, false) == 0u);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_LABEL_ZH), "虚拟模式拨盘") == 0);
    assert(strcmp(zvp_zoom_func_label(ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_LABEL_EN), "Virtual Mode Dial") == 0);

    /* Not ready (recording, camera menu ...): the lever stays a stock zoom lever. */
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 0u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, true, 1u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 5u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T_AUX, false, 6u) == ZVP_ACT_NONE);

    zvp_input_set_mode_dial_ready(&st, true);
    uint32_t a = zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 10u);
    assert(a == (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, true, 11u) == ZVP_ACT_CONSUME_SYS);
    /* Readiness drops mid-gesture: the release still belongs to the dial. */
    zvp_input_set_mode_dial_ready(&st, false);
    a = zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 20u);
    assert(a == (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W_AUX, false, 21u) == ZVP_ACT_CONSUME_SYS);

    /* ENTER / MENU / shutter only act while the overlay is visible. */
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 30u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 31u) == ZVP_ACT_NONE);
    assert(!zvp_input_has_active_overlay(&st));
    zvp_input_set_mode_dial_visible(&st, true);
    assert(zvp_input_has_active_overlay(&st));
    a = zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 40u);
    assert(a == (ZVP_ACT_MODE_DIAL_CONFIRM | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 41u) == ZVP_ACT_CONSUME_SYS);
    zvp_input_set_mode_dial_visible(&st, false); /* dial closes while ENTER is held */
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 50u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 51u) == ZVP_ACT_NONE);

    zvp_input_set_mode_dial_visible(&st, true);
    a = zvp_input_process_key(&st, ZVP_KEY_MENU, true, 60u);
    assert(a == (ZVP_ACT_MODE_DIAL_CANCEL | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 61u) == ZVP_ACT_CONSUME_SYS);
    /* Half-press cancels but still reaches the camera. */
    assert(zvp_input_process_key(&st, 0x15010020u, true, 70u) == ZVP_ACT_MODE_DIAL_CANCEL);
    assert(zvp_input_process_key(&st, 0x15010020u, false, 71u) == ZVP_ACT_NONE);
    /* Other keys pass through. */
    assert(zvp_input_process_key(&st, ZVP_KEY_UP, true, 80u) == ZVP_ACT_NONE);
    zvp_input_set_mode_dial_visible(&st, false);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, true, 90u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, 0x15010020u, true, 91u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 92u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, 0x15010020u, false, 93u) == ZVP_ACT_NONE);

    /* r208: hidden at the confirm, but the write is still in flight. MENU must not
     * open the stock menu over a half-written mode + PP; ENTER is swallowed too.
     * Both acts are no-ops while applying. The shutter is the user's at once. */
    zvp_input_set_mode_dial_applying(&st, true);
    assert(!zvp_input_has_active_overlay(&st));
    a = zvp_input_process_key(&st, ZVP_KEY_MENU, true, 100u);
    assert(a == (ZVP_ACT_MODE_DIAL_CANCEL | ZVP_ACT_CONSUME_SYS));
    zvp_input_set_mode_dial_applying(&st, false); /* lands while MENU is held */
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 101u) == ZVP_ACT_CONSUME_SYS);
    zvp_input_set_mode_dial_applying(&st, true);
    a = zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 102u);
    assert(a == (ZVP_ACT_MODE_DIAL_CONFIRM | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 103u) == ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, 0x15010020u, true, 104u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, 0x15010020u, false, 105u) == ZVP_ACT_NONE);
    zvp_input_set_mode_dial_applying(&st, false);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, true, 110u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 111u) == ZVP_ACT_NONE);

    /* Menu picks: each end changes independently without clearing the other end. */
    zvp_input_select_zoom_func(&st, true, ZVP_ZOOM_FUNC_WB);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_WB && st.zoom_t_func == ZVP_ZOOM_FUNC_MODE_DIAL);
    zvp_input_select_zoom_func(&st, false, ZVP_ZOOM_FUNC_ZEBRA);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_WB && st.zoom_t_func == ZVP_ZOOM_FUNC_ZEBRA);
    zvp_input_select_zoom_func(&st, false, ZVP_ZOOM_FUNC_MODE_DIAL);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_WB && st.zoom_t_func == ZVP_ZOOM_FUNC_MODE_DIAL);
    /* Verify unbound W keeps acting as WB while bound T drives Mode Dial. */
    zvp_input_set_mode_dial_ready(&st, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 120u) == (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 121u) == (ZVP_ACT_ZOOM_W_REMAP | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, true, 122u) == (ZVP_ACT_MODE_DIAL_T | ZVP_ACT_CONSUME_SYS));
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_T, false, 123u) == (ZVP_ACT_MODE_DIAL_T | ZVP_ACT_CONSUME_SYS));
    zvp_input_set_mode_dial_ready(&st, false);
    zvp_input_select_zoom_func(&st, false, ZVP_ZOOM_FUNC_DISABLE);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_WB && st.zoom_t_func == ZVP_ZOOM_FUNC_DISABLE);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_STOCK, ZVP_ZOOM_FUNC_STOCK);
    assert(st.zoom_w_func == ZVP_ZOOM_FUNC_STOCK && st.zoom_t_func == ZVP_ZOOM_FUNC_STOCK);
}

static void test_input_to_driver_end_to_end(void)
{
    rig_t r;
    zvp_input_state_t st;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_S, ZVP_DIAL_PP_OFF);
    zvp_input_init(&st, 0u);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);

    rig_step(&r, 0u);
    zvp_input_set_mode_dial_ready(&st, r.out.ready);
    zvp_input_set_mode_dial_visible(&st, r.out.visible);

    const struct { uint32_t key; bool press; uint64_t at; } pkts[] = {
        { ZVP_KEY_ZOOM_T, true, 10u },  { ZVP_KEY_ZOOM_T_AUX, true, 11u },
        { ZVP_KEY_ZOOM_T, false, 30u }, { ZVP_KEY_ZOOM_T_AUX, false, 31u },
    };
    for (size_t i = 0; i < sizeof(pkts) / sizeof(pkts[0]); ++i) {
        uint32_t a = zvp_input_process_key(&st, pkts[i].key, pkts[i].press, pkts[i].at);
        assert(a & ZVP_ACT_CONSUME_SYS);
        zvp_mode_dial_queue_push_actions(&r.queue, a, pkts[i].press, pkts[i].at);
    }
    rig_step(&r, 40u);
    zvp_input_set_mode_dial_visible(&st, r.out.visible);
    assert(r.out.visible && r.drv.dial.candidate == ZVP_DIAL_M);

    uint32_t a = zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 50u);
    zvp_mode_dial_queue_push_actions(&r.queue, a, true, 50u);
    a = zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 70u);
    assert(a == ZVP_ACT_CONSUME_SYS);
    rig_step(&r, 80u);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_M);

    /* A camera that reads back late: hidden at the confirm, MENU held off until
     * the write lands, then the stock menu is the user's again. */
    r.cam.async = true;
    zvp_input_set_mode_dial_visible(&st, r.out.visible);
    for (uint64_t at = 200u; at < 220u; at += 10u) {
        a = zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, at == 200u, at);
        zvp_mode_dial_queue_push_actions(&r.queue, a, at == 200u, at);
    }
    rig_step(&r, 230u);
    zvp_input_set_mode_dial_visible(&st, r.out.visible);
    assert(r.out.visible && r.drv.dial.candidate == ZVP_DIAL_S);
    a = zvp_input_process_key(&st, ZVP_KEY_ENTER, true, 240u);
    zvp_mode_dial_queue_push_actions(&r.queue, a, true, 240u);
    rig_step(&r, 250u);
    zvp_input_set_mode_dial_visible(&st, r.out.visible);
    zvp_input_set_mode_dial_applying(&st, r.drv.dial.phase == ZVP_DIAL_APPLYING);
    assert(!r.out.visible && r.drv.dial.phase == ZVP_DIAL_APPLYING);
    assert(zvp_input_process_key(&st, ZVP_KEY_ENTER, false, 260u) == ZVP_ACT_CONSUME_SYS);
    a = zvp_input_process_key(&st, ZVP_KEY_MENU, true, 270u);
    zvp_mode_dial_queue_push_actions(&r.queue, a, true, 270u);
    assert(a & ZVP_ACT_CONSUME_SYS);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 280u) == ZVP_ACT_CONSUME_SYS);
    rig_step(&r, 290u);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.drv.pending_valid); /* MENU did not cut it */
    r.cam.raw = r.cam.requested;
    rig_step(&r, 300u);
    zvp_input_set_mode_dial_visible(&st, r.out.visible);
    zvp_input_set_mode_dial_applying(&st, r.drv.dial.phase == ZVP_DIAL_APPLYING);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_S && !r.out.visible);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, true, 310u) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_MENU, false, 320u) == ZVP_ACT_NONE);
}

static void test_libm_free_trig_matches_libm(void)
{
    for (int32_t a = -720000; a <= 720000; a += 125) {
        double s = 0.0;
        double c = 0.0;
        zvp_mode_dial_sin_cos(a, &s, &c);
        double r = (double)a * (3.14159265358979323846 / 180000.0);
        assert(fabs(s - sin(r)) < 1e-9);
        assert(fabs(c - cos(r)) < 1e-9);
    }
    assert(zvp_mode_dial_round(2.5) == 3 && zvp_mode_dial_round(-2.5) == -3);
    assert(zvp_mode_dial_round(-0.4) == 0 && zvp_mode_dial_round(0.49) == 0);
}

static void test_rocker_press_shows_motion_before_release(void)
{
    for (int direction = -1; direction <= 1; direction += 2) {
        rig_t r;
        rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
        rig_step(&r, 0u);
        assert(zvp_mode_dial_queue_rocker(&r.queue, direction, true, 20u));
        rig_step(&r, 20u);
        zvp_mode_dial_layout_t layout;
        assert(r.out.visible && r.drv.dial.moving);
        assert(zvp_mode_dial_layout(&r.drv.dial, 20u, 640, 480, &layout));
        int32_t last_x = layout.modes[ZVP_DIAL_P].label.x;
        assert(last_x == layout.center.x);

        /* Follow the letter that starts at 12 o'clock. W goes left (CCW), T right (CW). */
        unsigned reads = r.cam.reads;
        for (uint64_t now = 60u; now <= 420u; now += 40u) {
            rig_step(&r, now);
            assert(r.out.visible && r.drv.dial.moving && r.cam.writes == 0u);
            assert(r.cam.reads == reads);
            assert(zvp_mode_dial_layout(&r.drv.dial, now, 640, 480, &layout));
            int32_t x = layout.modes[ZVP_DIAL_P].label.x;
            assert((x - last_x) * direction > 0);
            last_x = x;
        }

        assert(zvp_mode_dial_queue_rocker(&r.queue, direction, false, 440u));
        rig_step(&r, 440u);
        assert(r.out.visible && !r.drv.dial.moving && r.drv.dial.snapping && r.cam.writes == 0u);
    }
}

static void test_physical_rocker_replays_binary_packets(void)
{
    for (int direction = -1; direction <= 1; direction += 2) {
        rig_t r;
        rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
        /* Match the photo scene map after the stock AUTO check succeeds. */
        zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
        zvp_mode_dial_default_scenes(scenes);
        scenes[ZVP_DIAL_AUTO].exposure_raw = ZVP_EXP_CODE_IAUTO;
        zvp_mode_dial_driver_set_scenes(&r.drv, scenes);
        rig_step(&r, 0u);
        zvp_input_state_t st;
        zvp_input_init(&st, 0u);
        zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
        zvp_input_set_mode_dial_ready(&st, r.out.ready);
        uint32_t main = direction < 0 ? ZVP_KEY_ZOOM_W : ZVP_KEY_ZOOM_T;
        uint32_t aux = direction < 0 ? ZVP_KEY_ZOOM_W_AUX : ZVP_KEY_ZOOM_T_AUX;
        uint32_t action = direction < 0 ? ZVP_ACT_MODE_DIAL_W : ZVP_ACT_MODE_DIAL_T;
        for (uint64_t now = 10u; now <= 1270u; now += 20u) {
            uint32_t act = zvp_input_process_key(&st, main, true, now);
            assert(act == (ZVP_ACT_CONSUME_SYS | (now == 10u ? action : 0u)));
            if (act & action) {
                assert(zvp_mode_dial_queue_rocker(&r.queue, direction, true, now));
            }
            assert(zvp_input_process_key(&st, aux, true, now + 1u) == ZVP_ACT_CONSUME_SYS);
            rig_step(&r, now + 1u);
            assert(r.out.visible && r.drv.dial.moving && r.cam.writes == 0);
            assert(r.drv.dial.position_mdeg * direction == (int32_t)(now - 9u) * 90);
        }
        assert(r.drv.dial.detents == 3);
        assert(r.drv.dial.candidate == (direction > 0 ? ZVP_DIAL_M : ZVP_DIAL_MEMORY_2));
        uint32_t release = zvp_input_process_key(&st, main, false, 1280u);
        assert(release == (ZVP_ACT_CONSUME_SYS | action));
        assert(zvp_mode_dial_queue_rocker(&r.queue, direction, false, 1280u));
        rig_step(&r, 1280u);
        assert(r.drv.dial.snapping && !r.drv.dial.moving && r.cam.writes == 0);
        rig_step(&r, 1280u + ZVP_DIAL_SETTLE_MS);
        assert(r.out.confirmed);
    }
}

static void test_late_rocker_release_keeps_the_snap_visible(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);
    assert(zvp_mode_dial_queue_rocker(&r.queue, 1, true, 100u));
    rig_step(&r, 400u);
    zvp_mode_dial_note_presented(&r.drv.dial, 27000, 410u);
    assert(zvp_mode_dial_queue_rocker(&r.queue, 1, false, 420u));
    rig_step(&r, 640u);
    int32_t first = zvp_mode_dial_rotation(&r.drv.dial, 640u);
    assert(r.drv.dial.candidate == ZVP_DIAL_A && first > 27000 && first < 31500);
    int32_t next = zvp_mode_dial_rotation(&r.drv.dial, 690u);
    assert(next > first && next < 45000);
    assert(zvp_mode_dial_rotation(&r.drv.dial, 880u) == 45000);
    rig_step(&r, 1019u);
    assert(!r.cam.writes);
    rig_step(&r, 1020u);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_A);
}

static void test_physical_rocker_waits_for_in_flight_readback(void)
{
    for (unsigned released = 0; released <= 1; released++) {
        rig_t r;
        rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
        r.cam.async = true;
        rig_step(&r, 0u);
        turn(&r, 1, 10u);
        push(&r, ZVP_DIAL_EV_CONFIRM, 50u);
        rig_step(&r, 50u);
        assert(r.cam.requested == ZVP_EXP_RAW_A && r.drv.dial.phase == ZVP_DIAL_APPLYING);
        assert(zvp_mode_dial_queue_rocker(&r.queue, 1, true, 100u));
        rig_step(&r, 100u);
        assert(r.drv.waiting_direction == 1 && !r.drv.dial.moving);
        if (released) {
            assert(zvp_mode_dial_queue_rocker(&r.queue, 1, false, 200u));
        }
        r.cam.raw = r.cam.requested;
        rig_step(&r, 210u);
        assert(r.out.confirmed && r.drv.waiting_direction == 0);
        assert(r.drv.dial.moving == !released && r.cam.writes == 1);
    }
}

static void test_rocker_cancel_and_lost_release(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, ZVP_DIAL_PP_OFF);
    rig_step(&r, 0u);
    assert(zvp_mode_dial_queue_rocker(&r.queue, 1, true, 10u));
    rig_step(&r, 110u);
    assert(r.drv.dial.moving);
    assert(r.cam.writes == 0u);
    push(&r, ZVP_DIAL_EV_CANCEL, 120u);
    assert(zvp_mode_dial_queue_rocker(&r.queue, 1, false, 140u));
    rig_step(&r, 750u);
    assert(!r.out.visible && r.cam.writes == 0u);

    assert(zvp_mode_dial_queue_rocker(&r.queue, 1, true, 800u));
    rig_step(&r, 875u);
    for (unsigned i = 0; i < ZVP_DIAL_EVENT_QUEUE_SIZE; ++i) {
        push(&r, ZVP_DIAL_EV_NONE, 880u + i);
    }
    assert(!zvp_mode_dial_queue_rocker(&r.queue, 1, false, 990u));
    rig_step(&r, 1000u);
    assert(!r.out.visible && !r.drv.dial.moving && r.cam.writes == 0u);
}

static void test_cadence_feedback(void)
{
    zvp_mode_dial_cadence_t c = {0};
    for (int i = 0; i < 6; ++i) {
        zvp_mode_dial_check_cadence(&c, 90, 3, false);
        zvp_mode_dial_check_cadence(&c, 33, 12, false);
        zvp_mode_dial_check_cadence(&c, 5, 3, false);
        assert(!c.fast);
    }
    zvp_mode_dial_check_cadence(&c, 34, 5, false);
    zvp_mode_dial_check_cadence(&c, 33, 4, false);
    assert(!c.fast);
    zvp_mode_dial_check_cadence(&c, 32, 7, false);
    assert(c.fast);
    zvp_mode_dial_check_cadence(&c, 35, 5, true);
    zvp_mode_dial_check_cadence(&c, 17, 5, true);
    zvp_mode_dial_check_cadence(&c, 32, 13, true);
    assert(c.fast);
    zvp_mode_dial_check_cadence(&c, 16, 6, true);
    zvp_mode_dial_check_cadence(&c, 34, 5, true);
    assert(c.fast);
    zvp_mode_dial_check_cadence(&c, 31, 5, true);
    assert(!c.fast && c.backed_off && c.fast_frames == 6);
    for (int i = 0; i < 8; ++i) zvp_mode_dial_check_cadence(&c, 33, 3, false);
    assert(!c.fast);
    c = (zvp_mode_dial_cadence_t){.fast = true, .fast_frames = 2};
    zvp_mode_dial_check_cadence(&c, 60, 7, true);
    assert(!c.fast && c.backed_off);
}

static void test_rocker_direction_setting(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0);
    zvp_input_set_zoom_map(&st, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    zvp_input_set_mode_dial_ready(&st, true);
    for (int reverse = 0; reverse <= 1; ++reverse) {
        for (int w = 0; w <= 1; ++w) {
            st.dial_reverse = reverse;
            uint32_t button = w ? ZVP_KEY_ZOOM_W : ZVP_KEY_ZOOM_T;
            uint32_t edge = ZVP_ACT_CONSUME_SYS |
                            ((w != reverse) ? ZVP_ACT_MODE_DIAL_W : ZVP_ACT_MODE_DIAL_T);
            assert(zvp_input_process_key(&st, button, true, 0) == edge);
            assert(zvp_input_process_key(&st, button, true, 120) == ZVP_ACT_CONSUME_SYS);
            st.dial_reverse = !reverse;
            assert(zvp_input_process_key(&st, button, false, 250) == edge);
        }
    }
}

static void test_center_and_wheel_ownership(void)
{
    zvp_input_state_t st;
    zvp_input_init(&st, 0);
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 0) == ZVP_CENTER_PASS);
    assert(!zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_WHEEL));
    zvp_input_set_center_ready(&st, true);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, true, 1) == ZVP_ACT_NONE);
    assert(zvp_input_process_key(&st, ZVP_KEY_ZOOM_W, false, 2) == ZVP_ACT_NONE);
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 10) == ZVP_CENTER_CONSUME);
    assert(zvp_input_center_event(&st, ZVP_KEY_ENTER | 4u, 100) == ZVP_CENTER_CONSUME);
    assert(!zvp_input_center_tick(&st, 509));
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_RELEASE, 509) == ZVP_CENTER_REPLAY);
    assert(!zvp_input_center_tick(&st, 520));
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 600) == ZVP_CENTER_CONSUME);
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_RELEASE, 1100) == ZVP_CENTER_OPEN);
    assert(!zvp_input_center_tick(&st, 1200));
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 1300) == ZVP_CENTER_CONSUME);
    assert(zvp_input_center_tick(&st, 1800));
    assert(!zvp_input_center_tick(&st, 1833));
    zvp_input_set_mode_dial_visible(&st, true);
    zvp_input_set_center_ready(&st, false);
    st.dial_wheel_active = true;
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_RELEASE, 1900) == ZVP_CENTER_CONSUME);
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 2000) == ZVP_CENTER_PASS);
    assert(zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_WHEEL));
    assert(zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_WHEEL_R180));
    assert(zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_TOP));
    assert(zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_TOP_R180));
    assert(!zvp_input_owns_wheel(&st, ZVP_KEY_ZOOM_T));
    assert(!zvp_input_owns_wheel(&st, ZVP_KEY_RIGHT));
    st.menu_visible = true;
    assert(!zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_WHEEL));
    assert(!zvp_input_owns_wheel(&st, ZVP_KEY_DIAL_TOP));
    assert(zvp_input_process_dial(&st, ZVP_KEY_DIAL_TOP, -22) ==
           (ZVP_ACT_DIAL_PREV | ZVP_ACT_CONSUME_SYS));
    st.menu_visible = false;
    zvp_input_set_mode_dial_visible(&st, false);
    zvp_input_set_center_ready(&st, true);
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_PRESS, 2500) == ZVP_CENTER_CONSUME);
    zvp_input_set_center_ready(&st, false);
    assert(!zvp_input_center_tick(&st, 3000));
    assert(zvp_input_center_event(&st, ZVP_EV_ENTER_RELEASE, 3010) == ZVP_CENTER_CONSUME);
}

/* Same routing as the plug-in's enqueue_wheel_pulse(). */
static bool route_pulse(rig_t *r, uint32_t code, int32_t speed, uint64_t at)
{
    int step = zvp_input_wheel_step(code, speed);
    if (!step) return false;
    return zvp_input_dial_is_pp(code) ? zvp_mode_dial_queue_pp_wheel(&r->queue, step, at)
                                      : zvp_mode_dial_queue_wheel(&r->queue, step, at);
}

static void set_iauto(rig_t *r)
{
    zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
    zvp_mode_dial_default_scenes(scenes);
    scenes[ZVP_DIAL_AUTO].exposure_raw = ZVP_EXP_CODE_IAUTO;
    zvp_mode_dial_driver_set_scenes(&r->drv, scenes);
}

static void test_physical_dial_pulses(void)
{
    /* Pin the physical codes independently of the routing helper. On R208 the
     * rear wheel changed PP and the top dial changed modes on the camera. */
    static const uint32_t mode_codes[] = {0x15070040u, 0x150701C0u}; /* rear */
    static const uint32_t pp_codes[] = {0x15070030u, 0x150700D0u};   /* top */
    assert(mode_codes[0] == ZVP_KEY_DIAL_WHEEL && mode_codes[1] == ZVP_KEY_DIAL_WHEEL_R180);
    assert(pp_codes[0] == ZVP_KEY_DIAL_TOP && pp_codes[1] == ZVP_KEY_DIAL_TOP_R180);
    /* A camera menu trace: nine steps, each followed by a neutral packet. */
    static const int32_t speeds[] = {-22, -22, 22, 22, 22, 22, -22, -22, -22};
    static const zvp_mode_dial_mode_t expected[] = {
        ZVP_DIAL_AUTO, ZVP_DIAL_MEMORY_3, ZVP_DIAL_AUTO, ZVP_DIAL_P, ZVP_DIAL_A,
        ZVP_DIAL_S, ZVP_DIAL_A, ZVP_DIAL_P, ZVP_DIAL_AUTO
    };
    static const int pp_after[] = {0, 0, 1, 2, 3, 4, 3, 2, 1};
    assert(!zvp_input_wheel_step(ZVP_KEY_ZOOM_T, 1));
    assert(!zvp_input_wheel_step(ZVP_EV_ENTER_PRESS, 22));
    for (size_t i = 0; i < 4; ++i) {
        bool pp = i >= 2;
        uint32_t code = pp ? pp_codes[i - 2] : mode_codes[i];
        assert(zvp_input_dial_is_pp(code) == pp);
        assert(zvp_input_dial_is_pp(code | 10u) == pp && zvp_input_dial_is_pp(code | 11u) == pp);
        zvp_input_state_t st;
        zvp_input_init(&st, 0);
        st.dial_reverse = true; /* W/T reversal never changes either physical dial. */
        assert(!zvp_input_owns_wheel(&st, code));
        assert(zvp_input_wheel_step(code | 10u, 0) == 1);
        assert(zvp_input_wheel_step(code | 11u, 0) == -1);
        assert(!zvp_input_wheel_step(code | 2u, 1));
        assert(zvp_input_wheel_step(code, 64) == 1);
        assert(zvp_input_wheel_step(code, -64) == -1);
        assert(zvp_input_wheel_step(code, INT32_MIN) == -1);
        assert(zvp_input_wheel_step(code, INT32_MAX) == 1);
        rig_t r;
        rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
        set_iauto(&r);
        rig_step(&r, 0);
        push(&r, ZVP_DIAL_EV_OPEN_WHEEL, 10);
        rig_step(&r, 10);
        assert(r.drv.dial.pp_strip && zvp_mode_dial_pp_value(&r.drv.dial) == 0);
        st.dial_wheel_active = r.out.visible && r.drv.dial.wheel;
        assert(zvp_input_owns_wheel(&st, code));
        for (size_t j = 0; j < sizeof speeds / sizeof speeds[0]; ++j) {
            uint64_t now = 30u + j * 20u;
            assert(route_pulse(&r, code, speeds[j], now));
            assert(!route_pulse(&r, code, 0, now + 3));
            rig_step(&r, now + 5);
            if (pp) {
                /* The strip stops at OFF; the disc stays on P. */
                assert(r.drv.dial.candidate == ZVP_DIAL_P && r.drv.dial.detents == 0);
                assert(zvp_mode_dial_pp_value(&r.drv.dial) == pp_after[j]);
            } else {
                assert(r.drv.dial.candidate == expected[j] && r.drv.dial.detents == j + 1);
                assert(r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET);
            }
        }
        rig_step(&r, 500);
        assert(zvp_mode_dial_rotation(&r.drv.dial, 500) == (pp ? 0 : -ZVP_DIAL_STEP_MDEG));
        assert(zvp_mode_dial_pp_position(&r.drv.dial, 500) == (pp ? 1000 : 0));
        push(&r, ZVP_DIAL_EV_CANCEL, 600);
        rig_step(&r, 600);
        st.dial_wheel_active = r.out.visible && r.drv.dial.wheel;
        assert(!zvp_input_owns_wheel(&st, code));
        assert(!r.out.visible && !r.cam.writes && !r.cam.pp_writes && !r.drv.dial.pp_strip);
    }
}

static void open_center(rig_t *r, uint64_t at)
{
    rig_step(r, at);
    push(r, ZVP_DIAL_EV_OPEN_WHEEL, at + 1u);
    rig_step(r, at + 1u);
    assert(r->out.visible && r->drv.dial.wheel && r->drv.dial.pp_strip);
}

static void pp_turn(rig_t *r, int clicks, uint64_t at)
{
    assert(zvp_mode_dial_queue_pp_wheel(&r->queue, clicks, at));
    rig_step(r, at);
}

static void mode_turn(rig_t *r, int clicks, uint64_t at)
{
    assert(zvp_mode_dial_queue_wheel(&r->queue, clicks, at));
    rig_step(r, at);
}

static void confirm_at(rig_t *r, uint64_t at)
{
    push(r, ZVP_DIAL_EV_CONFIRM, at);
    rig_step(r, at);
}

static void test_wheel_slide_frames(void)
{
    /* Delayed delivery, slow compositor, normal and fast widget callbacks.
     * Measure the two tracks separately so PP-only polling cannot hide here. */
    const uint32_t intervals[] = {16, 33, 100};
    for (unsigned pp = 0; pp <= 1; ++pp) {
        for (unsigned i = 0; i < sizeof intervals / sizeof intervals[0]; ++i) {
            rig_t r;
            rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
            open_center(&r, 0);
            unsigned reads = r.cam.reads;
            if (pp) assert(zvp_mode_dial_queue_pp_wheel(&r.queue, 1, 20));
            else assert(zvp_mode_dial_queue_wheel(&r.queue, 1, 20));
            const int32_t goal = pp ? 1000 : ZVP_DIAL_STEP_MDEG;
            unsigned intermediate = 0;
            int32_t prev = 0;
            for (uint64_t t = 240; t <= 740; t += intervals[i]) {
                rig_step(&r, t);
                const zvp_mode_dial_t *d = &r.drv.dial;
                int32_t pos = pp ? zvp_mode_dial_pp_position(d, t) : zvp_mode_dial_rotation(d, t);
                assert(d->candidate == (pp ? ZVP_DIAL_P : ZVP_DIAL_A));
                assert(zvp_mode_dial_pp_value(d) == (int)pp);
                assert(pos > prev && pos <= goal);
                assert((pos - prev) * 10 <= goal * 4);
                assert(!r.cam.writes && !r.cam.pp_writes);
                if (pos == goal) {
                    assert(!zvp_mode_dial_wheel_animating(d, t));
                    break;
                }
                if (!intermediate) assert(pos * 8 < goal);
                assert(zvp_mode_dial_wheel_animating(d, t) && r.cam.reads == reads);
                ++intermediate;
                prev = pos;
            }
            assert(intermediate >= (i == 0 ? 10u : i == 1 ? 5u : 3u));
            assert(!zvp_mode_dial_wheel_animating(&r.drv.dial, r.drv.last_ms));
        }
    }

    /* Queue a burst, reverse from the visible position and confirm before
     * either animation completes. No queued animation may delay the write. */
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
    open_center(&r, 0);
    mode_turn(&r, 1, 20);
    pp_turn(&r, 1, 38);
    rig_step(&r, 75);
    int32_t angle = zvp_mode_dial_rotation(&r.drv.dial, 75);
    int32_t strip = zvp_mode_dial_pp_position(&r.drv.dial, 75);
    assert(zvp_mode_dial_queue_wheel(&r.queue, 1, 80));
    assert(zvp_mode_dial_queue_wheel(&r.queue, -2, 105));
    assert(zvp_mode_dial_queue_pp_wheel(&r.queue, -1, 120));
    rig_step(&r, 260);
    assert(r.drv.dial.rotation_from_mdeg == angle && r.drv.dial.pp_from_milli == strip);
    assert(zvp_mode_dial_rotation(&r.drv.dial, 260) < angle);
    assert(zvp_mode_dial_pp_position(&r.drv.dial, 260) < strip);
    mode_turn(&r, 2, 280);
    pp_turn(&r, 4, 295);
    confirm_at(&r, 300);
    assert(r.out.confirmed && !r.out.visible && r.cam.raw == ZVP_EXP_RAW_S && r.cam.pp == 4);
    assert(r.cam.writes == 1 && r.cam.pp_writes == 1);

    /* Taking over a slide with T must not switch interpolation curves. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
    open_center(&r, 0);
    mode_turn(&r, 1, 20);
    angle = zvp_mode_dial_rotation(&r.drv.dial, 65);
    push(&r, ZVP_DIAL_EV_T_ROCKER, 65);
    rig_step(&r, 65);
    assert(r.drv.dial.moving && zvp_mode_dial_rotation(&r.drv.dial, 65) == angle);
    rig_step(&r, 165);
    assert(zvp_mode_dial_rotation(&r.drv.dial, 165) == angle + 9000);
}

static void test_pp_strip(void)
{
    rig_t r;

    /* PP alone, in M: no exposure write. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 3);
    open_center(&r, 0);
    assert(r.drv.dial.candidate == ZVP_DIAL_M && zvp_mode_dial_pp_enabled(&r.drv.dial));
    assert(r.drv.dial.pp_actual == 3 && zvp_mode_dial_pp_position(&r.drv.dial, 1) == 3000);
    pp_turn(&r, 1, 20);
    pp_turn(&r, 1, 40);
    int32_t half = zvp_mode_dial_pp_position(&r.drv.dial, 40 + ZVP_DIAL_WHEEL_STEP_MS / 2);
    assert(half > 4000 && half < 5000);
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == 5 && !r.cam.pp_writes);
    confirm_at(&r, 300);
    assert(r.out.confirmed && r.cam.pp == 5 && r.cam.pp_writes == 1 && !r.cam.writes);
    assert(r.drv.dial.phase == ZVP_DIAL_CONFIRMED && r.drv.dial.pp_actual == 5 && !r.out.visible);
    /* The result needs no time on screen: the session opens again at once. */
    open_center(&r, 310);
    assert(r.drv.dial.phase == ZVP_DIAL_SELECTING && zvp_mode_dial_pp_value(&r.drv.dial) == 5);
    push(&r, ZVP_DIAL_EV_CANCEL, 320);
    rig_step(&r, 320);
    assert(!r.out.visible && !r.drv.dial.pp_strip && r.cam.pp_writes == 1);

    /* Mode and PP together: exposure first, then PP. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
    open_center(&r, 0);
    mode_turn(&r, 1, 20);
    pp_turn(&r, 4, 40);
    assert(r.drv.dial.candidate == ZVP_DIAL_A && zvp_mode_dial_pp_value(&r.drv.dial) == 4);
    confirm_at(&r, 300);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_A && r.cam.pp == 4);
    assert(r.cam.writes == 1 && r.cam.pp_writes == 1);

    /* 1/2/3 show their PP. A different PP turns the disc to plain M. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 2);
    open_center(&r, 0);
    mode_turn(&r, -1, 20); /* AUTO is not writable here: P -> 3 */
    assert(r.drv.dial.candidate == ZVP_DIAL_MEMORY_3 && zvp_mode_dial_pp_value(&r.drv.dial) == 8);
    assert(zvp_mode_dial_pp_enabled(&r.drv.dial));
    rig_step(&r, 400);
    assert(zvp_mode_dial_pp_position(&r.drv.dial, 400) == 8000);
    pp_turn(&r, -1, 420);
    assert(r.drv.dial.candidate == ZVP_DIAL_M && r.drv.dial.pp_user == 7);
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == 7);
    confirm_at(&r, 900);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_M && r.cam.pp == 7);
    assert(r.drv.dial.actual == ZVP_DIAL_M);

    /* Passing a numbered detent shows its PP, then the turned PP comes back. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 2);
    open_center(&r, 0);
    pp_turn(&r, 1, 20);
    mode_turn(&r, -1, 40);
    assert(r.drv.dial.candidate == ZVP_DIAL_MEMORY_3 && zvp_mode_dial_pp_value(&r.drv.dial) == 8);
    mode_turn(&r, 1, 60);
    assert(r.drv.dial.candidate == ZVP_DIAL_P && zvp_mode_dial_pp_value(&r.drv.dial) == 3);
    confirm_at(&r, 300);
    assert(r.cam.raw == ZVP_EXP_RAW_P && r.cam.pp == 3 && !r.cam.writes && r.cam.pp_writes == 1);

    /* A numbered detent applies its own PP, whatever was turned before. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 2);
    open_center(&r, 0);
    pp_turn(&r, 3, 20);
    mode_turn(&r, -2, 40); /* P -> 3 -> 2 */
    assert(r.drv.dial.candidate == ZVP_DIAL_MEMORY_2 && zvp_mode_dial_pp_value(&r.drv.dial) == 7);
    confirm_at(&r, 300);
    assert(r.cam.raw == ZVP_EXP_RAW_M && r.cam.pp == 7);

    /* AUTO takes no PP: the strip stays still and nothing is written to PP. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 2);
    set_iauto(&r);
    open_center(&r, 0);
    pp_turn(&r, 2, 20);
    mode_turn(&r, -1, 40);
    assert(r.drv.dial.candidate == ZVP_DIAL_AUTO && !zvp_mode_dial_pp_enabled(&r.drv.dial));
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == 4);
    pp_turn(&r, 1, 60);
    assert(r.drv.dial.pp_user == 4 && r.drv.dial.candidate == ZVP_DIAL_AUTO);
    confirm_at(&r, 300);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_CODE_IAUTO && !r.cam.pp_writes && r.cam.pp == 2);

    /* The strip ends at OFF and PP10. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 0);
    open_center(&r, 0);
    pp_turn(&r, -1, 20);
    assert(r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET && zvp_mode_dial_pp_value(&r.drv.dial) == 0);
    confirm_at(&r, 100); /* nothing changed: close without writing */
    assert(!r.out.visible && !r.cam.writes && !r.cam.pp_writes);
    rig_init(&r, ZVP_DIAL_CATEGORY_MOVIE, ZVP_EXP_RAW_M, 9);
    open_center(&r, 0);
    pp_turn(&r, 5, 20);
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == ZVP_DIAL_PP_TOP);
    pp_turn(&r, 1, 40);
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == ZVP_DIAL_PP_TOP);
    confirm_at(&r, 300);
    assert(r.out.confirmed && r.cam.pp == ZVP_DIAL_PP_TOP && r.cam.pp_writes == 1);

    /* MENU cancels; a top-dial turn keeps an idle session open. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 1);
    open_center(&r, 0);
    pp_turn(&r, 3, 20);
    push(&r, ZVP_DIAL_EV_CANCEL, 40);
    rig_step(&r, 40);
    assert(!r.out.visible && !r.cam.pp_writes && r.cam.pp == 1);
    open_center(&r, 100);
    pp_turn(&r, 1, 100 + ZVP_DIAL_WHEEL_IDLE_MS - 1);
    rig_step(&r, 100 + ZVP_DIAL_WHEEL_IDLE_MS + 500);
    assert(r.out.visible && zvp_mode_dial_pp_value(&r.drv.dial) == 2);
    rig_step(&r, 100 + 2 * ZVP_DIAL_WHEEL_IDLE_MS);
    assert(!r.out.visible && !r.cam.pp_writes && r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET);

    /* PP that reads back late: rejected at the deadline, then reported as set. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 1);
    r.cam.async = true;
    open_center(&r, 0);
    pp_turn(&r, 1, 20);
    confirm_at(&r, 100);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.cam.requested_pp == 2);
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED && r.drv.dial.late_pp == 2);
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS + 10);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED);
    r.cam.pp = 2;
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS + 20);
    assert(r.drv.dial.phase == ZVP_DIAL_CONFIRMED && r.cam.pp_writes == 1);

    /* The exposure lands but PP reads back different: rejected, not confirmed. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 1);
    r.cam.async = true;
    open_center(&r, 0);
    mode_turn(&r, 3, 20);
    pp_turn(&r, 2, 40);
    confirm_at(&r, 300);
    r.cam.raw = r.cam.requested;
    rig_step(&r, 320);
    assert(r.drv.dial.phase == ZVP_DIAL_APPLYING && r.cam.requested_pp == 3);
    r.cam.pp = 4; /* a different profile reads back */
    rig_step(&r, 300 + ZVP_DIAL_TIMEOUT_MS);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED && !r.drv.confirms);

    /* PP cannot be read: the strip is dimmed and never written. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
    r.cam.pp_ok = false;
    open_center(&r, 0);
    assert(!zvp_mode_dial_pp_enabled(&r.drv.dial));
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == ZVP_DIAL_PP_UNSET);
    pp_turn(&r, 1, 20);
    assert(r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET);
    mode_turn(&r, 1, 40);
    confirm_at(&r, 300);
    assert(r.cam.raw == ZVP_EXP_RAW_A && !r.cam.pp_writes);

    /* A W/T session has no strip, and the top dial does nothing in it. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 1);
    rig_step(&r, 0);
    push(&r, ZVP_DIAL_EV_T_PRESS, 10);
    rig_step(&r, 10);
    assert(r.out.visible && !r.drv.dial.pp_strip);
    pp_turn(&r, 1, 20);
    assert(r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET);
    push(&r, ZVP_DIAL_EV_CANCEL, 30);
    rig_step(&r, 30);

    /* W/T taking over a center session keeps the chosen PP and applies it on
     * release. The physical dials go back to the camera. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 1);
    open_center(&r, 0);
    pp_turn(&r, 2, 20);
    push(&r, ZVP_DIAL_EV_T_ROCKER, 40);
    rig_step(&r, 40);
    assert(!r.drv.dial.wheel && r.drv.dial.pp_strip && zvp_mode_dial_pp_value(&r.drv.dial) == 3);
    pp_turn(&r, 1, 50);
    assert(zvp_mode_dial_pp_value(&r.drv.dial) == 3);
    push(&r, ZVP_DIAL_EV_T_RELEASE, 60);
    /* A 20 ms nudge snaps back to P; the release still applies PP3. */
    for (uint64_t t = 60; t <= 2000 && !r.out.confirmed; t += 10) rig_step(&r, t);
    assert(r.out.confirmed && r.cam.raw == ZVP_EXP_RAW_P && r.cam.pp == 3);
    assert(!r.cam.writes && r.cam.pp_writes == 1);

    /* A W/T gesture over a rejected result starts without the old PP. */
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_M, 1);
    r.cam.async = true;
    open_center(&r, 0);
    pp_turn(&r, 1, 20);
    confirm_at(&r, 100);
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS);
    assert(r.drv.dial.phase == ZVP_DIAL_REJECTED && r.cam.pp_writes == 1);
    r.cam.async = false;
    push(&r, ZVP_DIAL_EV_T_PRESS, 100 + ZVP_DIAL_TIMEOUT_MS + 10);
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS + 10);
    assert(r.drv.dial.phase == ZVP_DIAL_SELECTING && !r.drv.dial.pp_strip);
    assert(r.drv.dial.pp_user == ZVP_DIAL_PP_UNSET);
    push(&r, ZVP_DIAL_EV_CANCEL, 100 + ZVP_DIAL_TIMEOUT_MS + 20);
    rig_step(&r, 100 + ZVP_DIAL_TIMEOUT_MS + 20);
    assert(!r.out.visible && r.cam.pp_writes == 1 && r.cam.pp == 1);
}

static void test_wheel_selection_and_cancel(void)
{
    rig_t r;
    rig_init(&r, ZVP_DIAL_CATEGORY_STILL, ZVP_EXP_RAW_P, 0);
    rig_step(&r, 0);
    assert(!zvp_mode_dial_queue_wheel(&r.queue, INT32_MIN, 5));
    assert(!zvp_mode_dial_queue_wheel(&r.queue, 0, 5));
    assert(zvp_mode_dial_queue_wheel(&r.queue, 1, 10));
    rig_step(&r, 15);
    assert(!r.out.visible);
    push(&r, ZVP_DIAL_EV_OPEN_WHEEL, 20);
    rig_step(&r, 20);
    assert(r.out.visible && r.drv.dial.wheel && r.drv.dial.candidate == ZVP_DIAL_P);
    assert(zvp_mode_dial_queue_wheel(&r.queue, 1, 30));
    rig_step(&r, 64);
    int32_t pos = zvp_mode_dial_rotation(&r.drv.dial, 64);
    assert(pos > 0 && pos < ZVP_DIAL_STEP_MDEG && r.drv.dial.candidate == ZVP_DIAL_A);
    assert(zvp_mode_dial_queue_wheel(&r.queue, -1, 64));
    rig_step(&r, 64);
    assert(zvp_mode_dial_rotation(&r.drv.dial, 64) == pos);
    assert(r.drv.dial.candidate == ZVP_DIAL_P);
    assert(zvp_mode_dial_queue_wheel(&r.queue, 3, 100));
    assert(zvp_mode_dial_queue_wheel(&r.queue, -1, 101));
    rig_step(&r, 1700);
    assert(r.drv.dial.candidate == ZVP_DIAL_S && !r.cam.writes && !r.cam.pp_writes);
    push(&r, ZVP_DIAL_EV_CONFIRM, 1800);
    rig_step(&r, 1800);
    assert(r.cam.writes == 1 && r.cam.raw == ZVP_EXP_RAW_S && !r.drv.dial.wheel);
    rig_step(&r, 2400);
    push(&r, ZVP_DIAL_EV_OPEN_WHEEL, 2500);
    assert(zvp_mode_dial_queue_wheel(&r.queue, -1, 2700));
    rig_step(&r, 2700 + ZVP_DIAL_WHEEL_IDLE_MS);
    assert(!r.out.visible && r.cam.writes == 1);
    rig_init(&r, ZVP_DIAL_CATEGORY_SQ, ZVP_EXP_RAW_P, 0);
    rig_step(&r, 0);
    push(&r, ZVP_DIAL_EV_OPEN_WHEEL, 10);
    assert(zvp_mode_dial_queue_wheel(&r.queue, -1, 20));
    rig_step(&r, 220);
    assert(r.drv.dial.candidate == ZVP_DIAL_MEMORY_3);
    push(&r, ZVP_DIAL_EV_CANCEL, 250);
    rig_step(&r, 270);
    assert(!r.out.visible && !r.cam.writes && !r.cam.pp_writes);
    push(&r, ZVP_DIAL_EV_OPEN_WHEEL, 300);
    rig_step(&r, 350);
    r.cam.category = ZVP_DIAL_CATEGORY_STILL;
    push(&r, ZVP_DIAL_EV_CONFIRM, 400);
    rig_step(&r, 410);
    assert(!r.out.visible && !r.cam.writes && !r.cam.pp_writes);
}

int main(void)
{
    test_cadence_feedback();
    test_rocker_direction_setting();
    test_center_and_wheel_ownership();
    test_physical_dial_pulses();
    test_wheel_slide_frames();
    test_pp_strip();
    test_wheel_selection_and_cancel();
    test_rocker_press_shows_motion_before_release();
    test_physical_rocker_replays_binary_packets();
    test_late_rocker_release_keeps_the_snap_visible();
    test_physical_rocker_waits_for_in_flight_readback();
    test_rocker_cancel_and_lost_release();
    test_libm_free_trig_matches_libm();
    test_raw_mapping_and_scenes();
    test_queue_order_overflow_and_actions();
    test_reading_places_camera_state();
    test_presets_and_plain_m_in_each_category();
    test_picture_profile_waits_for_m_and_mode_change_stops_it();
    test_auto_is_skipped_when_unavailable();
    test_iauto_scene(ZVP_DIAL_CATEGORY_STILL);
    test_iauto_scene(ZVP_DIAL_CATEGORY_MOVIE);
    test_async_readback_and_timeout();
    test_interruptions();
    test_external_category_change_cancels_selection();
    test_unreadable_and_failed_writes();
    test_stalled_ui_replays_deadlines_in_order();
    test_long_hold_skips_unavailable_detents();
    test_input_ownership_for_mode_dial();
    test_input_to_driver_end_to_end();
    puts("Virtual mode dial driver tests passed");
    return 0;
}
