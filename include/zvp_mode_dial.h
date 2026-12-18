#ifndef ZVP_MODE_DIAL_H
#define ZVP_MODE_DIAL_H

#include <stdbool.h>
#include <stdint.h>

#define ZVP_DIAL_SETTLE_MS 600u
#define ZVP_DIAL_WHEEL_IDLE_MS 6000u
#define ZVP_DIAL_WHEEL_STEP_MS 192u
/* Least time a stopped disc stays on screen before a late-seen release commits. */
#define ZVP_DIAL_LATE_SETTLE_MS 300u
#define ZVP_DIAL_ANIMATION_MS 190u /* must stay below ZVP_DIAL_REPEAT_MS */
#define ZVP_DIAL_HOLD_MS 400u
#define ZVP_DIAL_REPEAT_MS 210u
#define ZVP_DIAL_LEVER_MAX_LEVEL 8u /* first calibration of the Sony speed value */
/* The stock exposure setter commits through ObjCamera's queue; under QEMU (r107) the
 * getter caught up only after more than 1.2 s. A request that misses this deadline
 * still turns into CONFIRMED if the camera reads back the detent while the
 * rejection is on screen (see late_mode). */
#define ZVP_DIAL_TIMEOUT_MS 2000u
#define ZVP_DIAL_CONFIRM_MS 220u
#define ZVP_DIAL_REJECT_MS 900u

/* The eight physical detents, in clockwise order. The dial always shows all of them,
 * 45 degrees apart: P -> A -> S -> M -> 1 -> 2 -> 3 -> AUTO -> P. */
typedef enum {
    ZVP_DIAL_P = 0,
    ZVP_DIAL_A,
    ZVP_DIAL_S,
    ZVP_DIAL_M,
    ZVP_DIAL_MEMORY_1, /* labelled 1/2/3; M and Picture Profile shortcuts */
    ZVP_DIAL_MEMORY_2,
    ZVP_DIAL_MEMORY_3,
    ZVP_DIAL_AUTO,
    ZVP_DIAL_MODE_COUNT,
    ZVP_DIAL_MODE_UNKNOWN = ZVP_DIAL_MODE_COUNT,
} zvp_mode_dial_mode_t;

#define ZVP_DIAL_MODE_BIT(mode) (1u << (unsigned)(mode))
#define ZVP_DIAL_PASM_MODES ((1u << ZVP_DIAL_MEMORY_1) - 1u)
#define ZVP_DIAL_MOVIE_MODES (ZVP_DIAL_MODE_BIT(ZVP_DIAL_MEMORY_1) | \
                              ZVP_DIAL_MODE_BIT(ZVP_DIAL_MEMORY_2) | \
                              ZVP_DIAL_MODE_BIT(ZVP_DIAL_MEMORY_3))
#define ZVP_DIAL_ALL_MODES ((1u << ZVP_DIAL_MODE_COUNT) - 1u)
#define ZVP_DIAL_STEP_MDEG (360000 / ZVP_DIAL_MODE_COUNT)

/* Picture Profile strip shown with a center-key session: OFF, PP1..PP10.
 * A detent either keeps the strip's PP (P/A/S/M), fixes one (1/2/3), or
 * cannot take one (AUTO). */
#define ZVP_DIAL_PP_UNSET (-1)
#define ZVP_DIAL_PP_TOP 10
#define ZVP_DIAL_PP_ALL ((1u << (ZVP_DIAL_PP_TOP + 1)) - 1u)

/* Standby contexts. An external shooting category change invalidates a gesture. */
typedef enum {
    ZVP_DIAL_CONTEXT_NONE = 0,
    ZVP_DIAL_CONTEXT_STILL,
    ZVP_DIAL_CONTEXT_MOVIE,
} zvp_mode_dial_context_t;

typedef enum {
    ZVP_DIAL_HIDDEN = 0,
    ZVP_DIAL_SELECTING,
    ZVP_DIAL_APPLYING,
    ZVP_DIAL_CONFIRMED,
    ZVP_DIAL_REJECTED, /* brief feedback: the detent cannot be applied or did not read back */
} zvp_mode_dial_phase_t;

typedef struct {
    zvp_mode_dial_context_t context;
    uint32_t generation;
    uint32_t id;
    zvp_mode_dial_mode_t mode;
    int8_t picture_profile; /* PP chosen on the strip, or ZVP_DIAL_PP_UNSET */
} zvp_mode_dial_request_t;

/* What the camera reports for the dial. */
typedef struct {
    zvp_mode_dial_mode_t active; /* detent nearest to the camera's current state */
    bool exact;                  /* the camera matches every setting of that detent */
    uint8_t writable;            /* detents the backend can apply */
    /* Picture Profile. Zero-initialised fields mean "unknown" and "no presets". */
    bool pp_known;
    int8_t pp;                   /* camera PP 0..10 (0 = off) when pp_known */
    uint16_t pp_writable;        /* bit n: PPn can be applied; 0 = strip is read-only */
    uint8_t pp_modes;            /* detents that keep the PP chosen on the strip */
    uint8_t preset_modes;        /* detents that fix a PP (1/2/3) */
    int8_t preset_pp[ZVP_DIAL_MODE_COUNT]; /* that PP, for detents in preset_modes */
} zvp_mode_dial_reading_t;

typedef struct {
    bool (*read)(void *user, zvp_mode_dial_reading_t *reading);
    void *user;
} zvp_mode_dial_backend_t;

/* Per-hold feedback for the existing widget cadence switch. Reset on
 * every new hold. All timing is measured on the camera's UI thread. */
typedef struct {
    uint8_t streak;
    bool fast;
    bool backed_off;
    uint32_t fast_frames;
} zvp_mode_dial_cadence_t;

void zvp_mode_dial_check_cadence(zvp_mode_dial_cadence_t *cadence,
                                 uint64_t interval_ms, uint64_t work_ms, bool fast_active);

typedef struct {
    uint64_t at_ms;
    int32_t angle_mdeg;
} zvp_mode_dial_pose_t;

typedef struct {
    zvp_mode_dial_phase_t phase;
    zvp_mode_dial_context_t context;
    uint32_t generation;
    zvp_mode_dial_mode_t actual;
    bool exact;
    uint8_t writable;
    zvp_mode_dial_mode_t candidate;
    uint8_t held;
    int8_t repeat_direction;
    uint8_t lever_level[2];
    bool moving;
    bool snapping;
    bool wheel; /* explicitly opened with the center key, never auto-apply */
    bool released;
    uint32_t detents;
    uint32_t apply_timeout_ms;
    uint64_t repeat_at_ms;
    uint64_t released_at_ms;
    uint64_t phase_at_ms;
    uint64_t animated_at_ms;
    uint64_t motion_at_ms;
    uint32_t animation_ms;
    int32_t position_mdeg;
    int32_t rotation_from_mdeg;
    int32_t rotation_target_mdeg;
    uint32_t next_id;
    zvp_mode_dial_request_t pending;
    zvp_mode_dial_mode_t late_mode; /* timed-out request that may still read back */
    zvp_mode_dial_pose_t presented[2];
    /* Picture Profile strip, only with a center-key session. */
    bool pp_strip;
    int8_t pp_actual;   /* camera PP at the last read, or UNSET */
    int8_t pp_user;     /* PP turned on the strip during this session, or UNSET */
    int8_t late_pp;
    uint16_t pp_writable;
    uint8_t pp_modes;
    int8_t preset_pp[ZVP_DIAL_MODE_COUNT];
    int32_t pp_from_milli; /* strip position, slot x 1000, animated like the disc */
    int32_t pp_target_milli;
    uint64_t pp_animated_at_ms;
} zvp_mode_dial_t;

void zvp_mode_dial_init(zvp_mode_dial_t *dial);
void zvp_mode_dial_set_context(zvp_mode_dial_t *dial,
                               zvp_mode_dial_context_t context, uint32_t generation);
bool zvp_mode_dial_open_wheel(zvp_mode_dial_t *dial,
                              const zvp_mode_dial_backend_t *backend, uint64_t now_ms);
void zvp_mode_dial_wheel_steps(zvp_mode_dial_t *dial, int clicks, uint64_t now_ms);
/* Top control dial during a center-key session: move along the PP strip.
 * Stops at OFF and PP10. On a numbered detent, a different PP moves the disc
 * to M, since 1/2/3 are M with a fixed PP. AUTO keeps the strip still. */
void zvp_mode_dial_pp_steps(zvp_mode_dial_t *dial, int clicks, uint64_t now_ms);
/* PP the strip points at: the detent's preset, the turned PP, or the camera's. */
int zvp_mode_dial_pp_value(const zvp_mode_dial_t *dial);
/* Whether the current candidate can take a PP from the strip (the strip is
 * drawn dimmed otherwise). Input also needs a center-key selection. */
bool zvp_mode_dial_pp_enabled(const zvp_mode_dial_t *dial);
/* Animated strip position in slots x 1000 (0 = OFF). */
int32_t zvp_mode_dial_pp_position(const zvp_mode_dial_t *dial, uint64_t now_ms);
bool zvp_mode_dial_press(zvp_mode_dial_t *dial, int direction,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms);
/* An on/off rocker turns at a fixed speed while held. */
bool zvp_mode_dial_rocker(zvp_mode_dial_t *dial, int direction,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms);
/* A nonzero level starts or updates continuous motion in the owned direction. */
bool zvp_mode_dial_lever(zvp_mode_dial_t *dial, int direction, uint8_t level,
                         const zvp_mode_dial_backend_t *backend, uint64_t now_ms);
/* Record a dial pose submitted to the camera, for snapping binary input on release. */
void zvp_mode_dial_note_presented(zvp_mode_dial_t *dial, int32_t angle_mdeg, uint64_t at_ms);
void zvp_mode_dial_release(zvp_mode_dial_t *dial, int direction, uint64_t now_ms);
void zvp_mode_dial_cancel(zvp_mode_dial_t *dial);

/* confirm/tick emit at most one request. The caller dispatches it via the native backend.
 * Navigation skips unavailable stops. A loss of availability after selecting
 * a detent is rejected by the final read, before any request is sent. */
bool zvp_mode_dial_confirm(zvp_mode_dial_t *dial,
                           const zvp_mode_dial_backend_t *backend, uint64_t now_ms,
                           zvp_mode_dial_request_t *request);
bool zvp_mode_dial_tick(zvp_mode_dial_t *dial,
                        const zvp_mode_dial_backend_t *backend, uint64_t now_ms,
                        zvp_mode_dial_request_t *request);
bool zvp_mode_dial_request_is_current(const zvp_mode_dial_t *dial,
                                      const zvp_mode_dial_request_t *request);
/* Allow a slower apply (for example one that switches still/movie first). */
void zvp_mode_dial_set_apply_timeout(zvp_mode_dial_t *dial, uint32_t timeout_ms);
void zvp_mode_dial_complete(zvp_mode_dial_t *dial,
                            const zvp_mode_dial_backend_t *backend,
                            const zvp_mode_dial_request_t *request, bool accepted,
                            uint64_t now_ms);
int32_t zvp_mode_dial_rotation(const zvp_mode_dial_t *dial, uint64_t now_ms);
bool zvp_mode_dial_wheel_animating(const zvp_mode_dial_t *dial, uint64_t now_ms);

#endif
