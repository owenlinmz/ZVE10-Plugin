#ifndef ZVP_MODE_DIAL_DRIVER_H
#define ZVP_MODE_DIAL_DRIVER_H

/*
 * Glue between the input thread, the pure dial state machine (zvp_mode_dial.c)
 * and the stock camera settings.
 *
 * The physical MODE button selects the category. In that category, the dial
 * applies exposure through ModelCamera and, for 1/2/3, Picture Profile through
 * the stock setting manager. Each requested value must match its readback.
 *
 * Threading: producers (input thread, InputService::createEvent) only push
 * timestamped events. zvp_mode_dial_driver_step() runs on the UI thread and is
 * the only place that reads or writes the camera.
 */

#include "zvp_mode_dial.h"

#include <stdbool.h>
#include <stdint.h>

/* Stock exposure-mode raw values (model 11 info 15 param 300 / exec 16 param 298).
 * P/A/S/M are confirmed by WrapperSettingUtil::getExposureMode (1..4 -> 21..24)
 * and by the movie exposure selector, which writes the same 1..4.
 * Intelligent Auto has no value of its own in that model: ZVP_EXP_RAW_AUTO stays 0, so
 * the default AUTO detent is drawn dimmed and navigation skips it. */
#define ZVP_EXP_RAW_P 1
#define ZVP_EXP_RAW_A 2
#define ZVP_EXP_RAW_S 3
#define ZVP_EXP_RAW_M 4
#ifndef ZVP_EXP_RAW_AUTO
#define ZVP_EXP_RAW_AUTO 0
#endif
/* Plug-in code for Intelligent Auto. The stock Shoot Mode menu stores photo
 * AUTO as 1 and movie AUTO as 40 in backup 0x010708bf. The exposure model can
 * keep its previous value during the engine restart. S&Q skips this detent. */
#define ZVP_EXP_CODE_IAUTO 0x101

bool zvp_mode_dial_mode_from_raw(int32_t raw, zvp_mode_dial_mode_t *out_mode);
/* Plain exposure positions only. Numbered shortcuts use the scene table. */
int32_t zvp_mode_dial_raw_from_mode(zvp_mode_dial_mode_t mode);

/* Shooting category, in the order of the stock MODE key cycle (backup 0x01071d27 + 1). */
typedef enum {
    ZVP_DIAL_CATEGORY_UNKNOWN = 0,
    ZVP_DIAL_CATEGORY_STILL,
    ZVP_DIAL_CATEGORY_MOVIE,
    ZVP_DIAL_CATEGORY_SQ,
} zvp_mode_dial_category_t;

#define ZVP_DIAL_PP_KEEP ZVP_DIAL_PP_UNSET /* leave the picture profile as it is */
#define ZVP_DIAL_PP_OFF 0     /* 1..10 = PP1..PP10 */
#define ZVP_DIAL_PP_MAX ZVP_DIAL_PP_TOP

typedef struct {
    int32_t exposure_raw;   /* zero means the exposure value is unverified */
    int8_t picture_profile; /* ZVP_DIAL_PP_KEEP, ZVP_DIAL_PP_OFF or 1..10 */
} zvp_mode_dial_scene_t;

/* P/A/S/M/AUTO preserve PP. 1/2/3 select M plus PP Off/PP7/PP8. */
void zvp_mode_dial_default_scenes(zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT]);

typedef enum {
    ZVP_DIAL_EV_NONE = 0,
    ZVP_DIAL_EV_W_PRESS,
    ZVP_DIAL_EV_W_RELEASE,
    ZVP_DIAL_EV_T_PRESS,
    ZVP_DIAL_EV_T_RELEASE,
    ZVP_DIAL_EV_CONFIRM,
    ZVP_DIAL_EV_CANCEL,
    ZVP_DIAL_EV_W_ROCKER,
    ZVP_DIAL_EV_T_ROCKER,
    ZVP_DIAL_EV_OPEN_WHEEL,
    ZVP_DIAL_EV_WHEEL,
    ZVP_DIAL_EV_PP_WHEEL, /* top control dial: Picture Profile strip */
} zvp_mode_dial_event_kind_t;

typedef struct {
    uint8_t kind;
    int8_t clicks;
    uint64_t at_ms;
} zvp_mode_dial_event_t;

#define ZVP_DIAL_EVENT_QUEUE_SIZE 32u /* power of two */

/* Bounded multi-producer / single-consumer queue (per-slot sequence numbers). */
typedef struct {
    struct {
        uint32_t seq;
        uint8_t kind;
        int8_t clicks;
        uint64_t at_ms;
    } slots[ZVP_DIAL_EVENT_QUEUE_SIZE];
    uint32_t head;
    uint32_t tail;
    uint32_t dropped;
} zvp_mode_dial_event_queue_t;

void zvp_mode_dial_queue_init(zvp_mode_dial_event_queue_t *q);
bool zvp_mode_dial_queue_push(zvp_mode_dial_event_queue_t *q, uint8_t kind, uint64_t at_ms);
bool zvp_mode_dial_queue_wheel(zvp_mode_dial_event_queue_t *q, int32_t clicks, uint64_t at_ms);
bool zvp_mode_dial_queue_pp_wheel(zvp_mode_dial_event_queue_t *q, int32_t clicks, uint64_t at_ms);
/* Queue a press/release edge from the owned physical W/T rocker. */
bool zvp_mode_dial_queue_rocker(zvp_mode_dial_event_queue_t *q, int direction,
                                bool pressed, uint64_t at_ms);
bool zvp_mode_dial_queue_pop(zvp_mode_dial_event_queue_t *q, zvp_mode_dial_event_t *out);
bool zvp_mode_dial_queue_pending(const zvp_mode_dial_event_queue_t *q);
/* Translates the ZVP_ACT_MODE_DIAL_* bits of one key packet into queued events. */
void zvp_mode_dial_queue_push_actions(zvp_mode_dial_event_queue_t *q, uint32_t actions,
                                      bool is_press, uint64_t at_ms);

typedef struct {
    /* Exposure mode getter/setter: false when the model cannot be read or called. */
    bool (*read_raw)(void *user, int32_t *out_raw);
    bool (*apply_raw)(void *user, int32_t raw);
    /* Picture profile: 0 = off, 1..10 = PP1..PP10. NULL when unavailable. */
    bool (*read_pp)(void *user, int *out_pp);
    bool (*apply_pp)(void *user, int pp);
    /* Shooting category as the stock MODE key cycle stores it. NULL when unavailable. */
    bool (*read_category)(void *user, uint8_t *out_category);
    void *user;
} zvp_mode_dial_driver_ops_t;

typedef struct {
    bool enabled;     /* at least one dial input is enabled */
    bool standby;     /* shooting standby with nothing in front of the live view */
    bool interrupted; /* playback, recording, power off or the plugin menu: stop applying */
    uint8_t category; /* live shooting category (zvp_mode_dial_category_t) */
} zvp_mode_dial_env_t;

typedef struct {
    bool ready;    /* new lever presses may be owned by the dial */
    bool visible;  /* draw the overlay: a selection or a rejection, not a write in flight */
    bool applied;  /* a camera write happened during this step */
    bool confirmed;/* the readback matched a request during this step */
} zvp_mode_dial_step_result_t;

typedef struct {
    uint8_t category;
    bool raw_sent;
    bool pp_sent;
} zvp_mode_dial_apply_t;

typedef struct {
    zvp_mode_dial_t dial;
    zvp_mode_dial_driver_ops_t ops;
    zvp_mode_dial_backend_t backend;
    zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT];
    zvp_mode_dial_env_t env;
    bool available;
    uint32_t generation;
    bool ready;
    bool pending_valid;
    zvp_mode_dial_request_t pending;
    zvp_mode_dial_apply_t apply;
    int8_t waiting_direction; /* owned rocker still held while a prior write was pending */
    uint64_t rocker_start_ms;
    uint64_t last_ms;
    uint32_t input_dropped;
    int32_t last_raw;
    int last_pp;
    uint8_t last_category;
    /* Diagnostics */
    uint32_t applies;
    uint32_t apply_failures;
    uint32_t confirms;
    uint32_t unknown_raw_reads;
} zvp_mode_dial_driver_t;

void zvp_mode_dial_driver_init(zvp_mode_dial_driver_t *drv,
                               const zvp_mode_dial_driver_ops_t *ops);
/* Replace the scene table (e.g. map 1/2/3 to other picture profiles). */
void zvp_mode_dial_driver_set_scenes(zvp_mode_dial_driver_t *drv,
                                     const zvp_mode_dial_scene_t scenes[ZVP_DIAL_MODE_COUNT]);
/* The current camera state as the dial sees it (for logs and the overlay caption). */
bool zvp_mode_dial_driver_read(zvp_mode_dial_driver_t *drv, zvp_mode_dial_reading_t *reading);
void zvp_mode_dial_driver_step(zvp_mode_dial_driver_t *drv, const zvp_mode_dial_env_t *env,
                               zvp_mode_dial_event_queue_t *queue, uint64_t now_ms,
                               zvp_mode_dial_step_result_t *out);

#endif
