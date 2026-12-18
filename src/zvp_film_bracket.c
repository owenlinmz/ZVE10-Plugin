#include "zvp_film_bracket.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void fbrk_log(const zvp_fbrk_ctx_t *ctx, const char *msg)
{
    if (ctx && ctx->ops.log_msg && msg) {
        ctx->ops.log_msg(msg);
    }
}

static void fbrk_set_status(zvp_fbrk_ctx_t *ctx, const char *msg)
{
    if (!ctx || !msg) {
        return;
    }
    snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s", msg);
}

static uint32_t fbrk_read_write_seq(const zvp_fbrk_ctx_t *ctx)
{
    return (ctx && ctx->ops.get_write_still_seq) ? ctx->ops.get_write_still_seq() : 0u;
}

static uint32_t fbrk_read_exp_seq(const zvp_fbrk_ctx_t *ctx)
{
    return (ctx && ctx->ops.get_exposure_seq) ? ctx->ops.get_exposure_seq() : 0u;
}

static uint32_t fbrk_read_live_hits(const zvp_fbrk_ctx_t *ctx)
{
    return (ctx && ctx->ops.get_live_hits) ? ctx->ops.get_live_hits() : 0u;
}

void zvp_fbrk_default_config(zvp_fbrk_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    cfg->slot_a = 1;
    cfg->slot_b = 2;
    cfg->slot_c = 3;
}

void zvp_fbrk_set_config(zvp_fbrk_ctx_t *ctx, const zvp_fbrk_config_t *cfg)
{
    if (!ctx || !cfg) {
        return;
    }
    ctx->cfg = *cfg;
    if (ctx->cfg.slot_a < 0) {
        ctx->cfg.slot_a = 0;
    }
    if (ctx->cfg.slot_b < 0) {
        ctx->cfg.slot_b = 0;
    }
    if (ctx->cfg.slot_c < 0) {
        ctx->cfg.slot_c = ZVP_FBRK_SLOT_NONE;
    }
}

void zvp_fbrk_sanitize_config(zvp_fbrk_config_t *cfg, uint32_t num_slots)
{
    if (!cfg) {
        return;
    }
    uint32_t n = (num_slots > 0u) ? num_slots : 1u;
    if (cfg->slot_a < 0 || (uint32_t)cfg->slot_a >= n) {
        cfg->slot_a = 0;
    }
    if (cfg->slot_b < 0 || (uint32_t)cfg->slot_b >= n) {
        cfg->slot_b = (n > 1u) ? 1 : 0;
    }
    if (cfg->slot_c != ZVP_FBRK_SLOT_NONE) {
        if (cfg->slot_c < 0 || (uint32_t)cfg->slot_c >= n) {
            cfg->slot_c = ZVP_FBRK_SLOT_NONE;
        }
    }
}

int zvp_fbrk_slot_for_stage(const zvp_fbrk_ctx_t *ctx, uint8_t stage)
{
    if (!ctx) {
        return ZVP_FBRK_SLOT_NONE;
    }
    switch (stage) {
    case 0u: return (int)ctx->cfg.slot_a;
    case 1u: return (int)ctx->cfg.slot_b;
    case 2u: return (int)ctx->cfg.slot_c;
    default: return ZVP_FBRK_SLOT_NONE;
    }
}

void zvp_fbrk_init(zvp_fbrk_ctx_t *ctx, const zvp_fbrk_platform_ops_t *ops)
{
    if (!ctx) {
        return;
    }
    zvp_fbrk_platform_ops_t local_ops;
    if (ops) {
        local_ops = *ops;
    } else {
        memset(&local_ops, 0, sizeof(local_ops));
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->ops = local_ops;
    zvp_fbrk_default_config(&ctx->cfg);
    ctx->state = ZVP_FBRK_IDLE;
    ctx->last_err = ZVP_FBRK_ERR_NONE;
    ctx->saved_sel = 0;
    ctx->state_enter_ms = 0u;
    fbrk_set_status(ctx, "idle");
    ctx->initialized = true;
}

bool zvp_fbrk_is_active(const zvp_fbrk_ctx_t *ctx)
{
    return ctx && ctx->initialized && ctx->state != ZVP_FBRK_IDLE;
}

static void fbrk_release_shutter_if_held(zvp_fbrk_ctx_t *ctx)
{
    if (ctx && ctx->shutter_pressed && ctx->ops.trigger_shutter) {
        int rc = ctx->ops.trigger_shutter(false, false, true);
        char logb[96];
        snprintf(logb, sizeof(logb), "[fbrk] force release BT shutter rc=%d", rc);
        fbrk_log(ctx, logb);
        ctx->shutter_pressed = false;
    }
}

static void fbrk_restore_saved_slot(zvp_fbrk_ctx_t *ctx)
{
    if (ctx && ctx->temp_slot_active && ctx->ops.restore_active_slot) {
        int rrc = ctx->ops.restore_active_slot();
        char logb[112];
        snprintf(logb, sizeof(logb), "[fbrk] restore active slot (saved_sel=%d) rc=%d",
                 ctx->saved_sel, rrc);
        fbrk_log(ctx, logb);
        ctx->temp_slot_active = false;
    }
}

int zvp_fbrk_cancel(zvp_fbrk_ctx_t *ctx, zvp_fbrk_err_t err)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    zvp_fbrk_state_t prev = ctx->state;
    bool was_active = (prev != ZVP_FBRK_IDLE);
    fbrk_release_shutter_if_held(ctx);
    fbrk_restore_saved_slot(ctx);

    ctx->progress = 0u;
    ctx->cur_slot_idx = 0u;
    ctx->shots_total = 0u;
    ctx->state = ZVP_FBRK_IDLE;
    ctx->last_err = err;
    fbrk_set_status(ctx, "idle");
    if (was_active || err != ZVP_FBRK_ERR_NONE) {
        char logb[128];
        snprintf(logb, sizeof(logb), "[fbrk] cancel from=%s err=%s(%d) saved_sel=%d",
                 zvp_fbrk_state_name(prev), zvp_fbrk_err_name(err), (int)err, ctx->saved_sel);
        fbrk_log(ctx, logb);
    }
    return 0;
}

int zvp_fbrk_arm(zvp_fbrk_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    if (ctx->state != ZVP_FBRK_IDLE) {
        return -EBUSY;
    }
    if (ctx->ops.is_focus_bracket_running && ctx->ops.is_focus_bracket_running()) {
        ctx->last_err = ZVP_FBRK_ERR_FB_RUNNING;
        fbrk_log(ctx, "[fbrk] arm refused: focus bracket running");
        return -EBUSY;
    }
    if (ctx->ops.is_playback_open && ctx->ops.is_playback_open()) {
        ctx->last_err = ZVP_FBRK_ERR_IN_PLAYBACK;
        fbrk_log(ctx, "[fbrk] arm refused: in playback");
        return -EPERM;
    }
    if (ctx->ops.is_movie_recording && ctx->ops.is_movie_recording()) {
        ctx->last_err = ZVP_FBRK_ERR_RECORDING;
        fbrk_log(ctx, "[fbrk] arm refused: movie recording");
        return -EPERM;
    }
    if (!ctx->ops.apply_temp_slot || !ctx->ops.restore_active_slot) {
        ctx->last_err = ZVP_FBRK_ERR_LUT_FAILED;
        return -ENOSYS;
    }

    zvp_fbrk_config_t cfg = ctx->cfg;
    if (cfg.slot_a < 0) cfg.slot_a = 0;
    if (cfg.slot_b < 0) cfg.slot_b = 0;
    if (cfg.slot_c < 0) cfg.slot_c = ZVP_FBRK_SLOT_NONE;
    ctx->cfg = cfg;

    int saved = ctx->ops.get_active_sel ? ctx->ops.get_active_sel() : 0;
    if (saved < 0) {
        saved = 0;
    }

    int rc = ctx->ops.apply_temp_slot((int)cfg.slot_a);
    if (rc != 0) {
        ctx->last_err = ZVP_FBRK_ERR_LUT_FAILED;
        char logb[96];
        snprintf(logb, sizeof(logb), "[fbrk] arm apply slot A=%d failed rc=%d",
                 (int)cfg.slot_a, rc);
        fbrk_log(ctx, logb);
        return rc;
    }

    ctx->saved_sel = saved;
    ctx->temp_slot_active = true;
    ctx->shots_total = (cfg.slot_c >= 0) ? 3u : 2u;
    ctx->progress = 0u;
    ctx->cur_slot_idx = 0u;
    ctx->shutter_pressed = false;
    ctx->base_write_seq = fbrk_read_write_seq(ctx);
    ctx->base_exp_seq = fbrk_read_exp_seq(ctx);
    ctx->live_hits_base = fbrk_read_live_hits(ctx);
    ctx->last_live_hits = ctx->live_hits_base;
    ctx->state = ZVP_FBRK_ARMED;
    ctx->state_enter_ms = now_ms;
    ctx->last_err = ZVP_FBRK_ERR_NONE;
    fbrk_set_status(ctx, "armed");

    char logb[144];
    snprintf(logb, sizeof(logb),
             "[fbrk] armed saved_sel=%d slots A=%d B=%d C=%d shots=%u w=%u e=%u",
             ctx->saved_sel, (int)cfg.slot_a, (int)cfg.slot_b, (int)cfg.slot_c,
             (unsigned)ctx->shots_total,
             (unsigned)ctx->base_write_seq, (unsigned)ctx->base_exp_seq);
    fbrk_log(ctx, logb);
    return 0;
}

static bool fbrk_begin_switch(zvp_fbrk_ctx_t *ctx, uint8_t stage, uint64_t now_ms)
{
    int sel = zvp_fbrk_slot_for_stage(ctx, stage);
    if (sel == ZVP_FBRK_SLOT_NONE) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_LUT_FAILED);
        return false;
    }
    if (!ctx->ops.apply_temp_slot) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_LUT_FAILED);
        return false;
    }
    int rc = ctx->ops.apply_temp_slot(sel);
    if (rc != 0) {
        char logb[96];
        snprintf(logb, sizeof(logb), "[fbrk] switch stage=%u slot=%d failed rc=%d",
                 (unsigned)stage, sel, rc);
        fbrk_log(ctx, logb);
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_LUT_FAILED);
        return false;
    }
    ctx->cur_slot_idx = stage;
    ctx->temp_slot_active = true;
    ctx->live_hits_base = fbrk_read_live_hits(ctx);
    ctx->last_live_hits = ctx->live_hits_base;
    ctx->state = ZVP_FBRK_SWITCH_WAIT;
    ctx->state_enter_ms = now_ms;
    fbrk_set_status(ctx, "switching slot");
    {
        char logb[112];
        snprintf(logb, sizeof(logb), "[fbrk] switch stage=%u slot=%d live_base=%u",
                 (unsigned)stage, sel, (unsigned)ctx->live_hits_base);
        fbrk_log(ctx, logb);
    }
    return true;
}

static bool fbrk_begin_rearm(zvp_fbrk_ctx_t *ctx, uint64_t now_ms)
{
    int sel = (int)ctx->cfg.slot_a;
    if (!ctx->ops.apply_temp_slot) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_LUT_FAILED);
        return false;
    }
    int rc = ctx->ops.apply_temp_slot(sel);
    if (rc != 0) {
        char logb[96];
        snprintf(logb, sizeof(logb), "[fbrk] rearm apply slot A=%d failed rc=%d", sel, rc);
        fbrk_log(ctx, logb);
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_LUT_FAILED);
        return false;
    }
    ctx->cur_slot_idx = 0u;
    ctx->temp_slot_active = true;
    ctx->live_hits_base = fbrk_read_live_hits(ctx);
    ctx->last_live_hits = ctx->live_hits_base;
    ctx->state = ZVP_FBRK_REARM_WAIT;
    ctx->state_enter_ms = now_ms;
    fbrk_set_status(ctx, "rearming slot A");
    fbrk_log(ctx, "[fbrk] group done -> switch back slot A, wait frames");
    return true;
}

bool zvp_fbrk_tick(zvp_fbrk_ctx_t *ctx, uint64_t now_ms, bool menu_open)
{
    if (!ctx || !ctx->initialized || ctx->state == ZVP_FBRK_IDLE) {
        return false;
    }

    zvp_fbrk_state_t prev_state = ctx->state;
    uint8_t prev_progress = ctx->progress;

    /* 安全中断条件优先：打开主菜单 / 进入回放 / 开始录像 → 立即退出并恢复原滤镜 */
    if (menu_open) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_MENU_OPEN);
        return true;
    }
    if (ctx->ops.is_playback_open && ctx->ops.is_playback_open()) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_PLAYBACK_ENTER);
        return true;
    }
    if (ctx->ops.is_movie_recording && ctx->ops.is_movie_recording()) {
        (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_RECORDING_START);
        return true;
    }

    uint64_t elapsed = (now_ms >= ctx->state_enter_ms) ? (now_ms - ctx->state_enter_ms) : 0u;
    uint32_t write_seq = fbrk_read_write_seq(ctx);
    uint32_t exp_seq = fbrk_read_exp_seq(ctx);
    uint32_t live_hits = fbrk_read_live_hits(ctx);
    ctx->last_live_hits = live_hits;

    switch (ctx->state) {
    case ZVP_FBRK_ARMED:
        if (write_seq != ctx->base_write_seq) {
            /* 物理快门首张已写卡完成：直接切槽 B 补拍 */
            ctx->progress = 1u;
            fbrk_log(ctx, "[fbrk] physical shot #1 written -> switch slot B");
            (void)fbrk_begin_switch(ctx, 1u, now_ms);
        } else if (exp_seq != ctx->base_exp_seq) {
            /* 先捕获到曝光受理，必须等写卡落盘后再切槽，防止染花首张 JPG */
            ctx->state = ZVP_FBRK_WAIT_FIRST_WRITE;
            ctx->state_enter_ms = now_ms;
            fbrk_set_status(ctx, "waiting first write");
            fbrk_log(ctx, "[fbrk] first exposure seen, waiting write before switch");
        }
        break;

    case ZVP_FBRK_WAIT_FIRST_WRITE:
        if (write_seq != ctx->base_write_seq) {
            ctx->progress = 1u;
            fbrk_log(ctx, "[fbrk] first shot written -> switch slot B");
            (void)fbrk_begin_switch(ctx, 1u, now_ms);
        } else if (elapsed >= ZVP_FBRK_WRITE_TIMEOUT_MS) {
            (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_FIRST_WRITE_TIMEOUT);
        }
        break;

    case ZVP_FBRK_SWITCH_WAIT: {
        uint32_t delta = live_hits - ctx->live_hits_base;
        if (delta >= ZVP_FBRK_SETTLE_FRAMES || elapsed >= ZVP_FBRK_SWITCH_TIMEOUT_MS) {
            ctx->state = ZVP_FBRK_SHOOT_PRESS;
            ctx->state_enter_ms = now_ms;
            fbrk_set_status(ctx, "pressing shutter");
            char logb[112];
            snprintf(logb, sizeof(logb), "[fbrk] slot ready (%s frames=%u elapsed=%llums) -> press",
                     (delta >= ZVP_FBRK_SETTLE_FRAMES) ? "live" : "timeout",
                     (unsigned)delta, (unsigned long long)elapsed);
            fbrk_log(ctx, logb);
        }
        break;
    }

    case ZVP_FBRK_SHOOT_PRESS:
        if (!ctx->ops.trigger_shutter) {
            (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_SHUTTER_FAILED);
            break;
        }
        {
            int rc = ctx->ops.trigger_shutter(false, true, false);
            if (rc != 0) {
                char logb[96];
                snprintf(logb, sizeof(logb), "[fbrk] BT S2 press failed rc=%d", rc);
                fbrk_log(ctx, logb);
                (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_SHUTTER_FAILED);
                break;
            }
        }
        ctx->shutter_pressed = true;
        ctx->base_exp_seq = exp_seq;
        ctx->state = ZVP_FBRK_SHOOT_WAIT_EXP;
        ctx->state_enter_ms = now_ms;
        fbrk_set_status(ctx, "waiting exposure");
        break;

    case ZVP_FBRK_SHOOT_WAIT_EXP:
        if (exp_seq != ctx->base_exp_seq) {
            ctx->state = ZVP_FBRK_SHOOT_RELEASE;
            ctx->state_enter_ms = now_ms;
            fbrk_set_status(ctx, "releasing shutter");
            fbrk_log(ctx, "[fbrk] exposure accepted -> release BT shutter");
        } else if (elapsed >= ZVP_FBRK_EXP_TIMEOUT_MS) {
            char logb[112];
            snprintf(logb, sizeof(logb), "[fbrk] exposure timeout %llums -> cancel",
                     (unsigned long long)elapsed);
            fbrk_log(ctx, logb);
            (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_EXP_TIMEOUT);
        }
        break;

    case ZVP_FBRK_SHOOT_RELEASE:
        if (elapsed >= ZVP_FBRK_S2_HOLD_MS) {
            if (ctx->ops.trigger_shutter) {
                (void)ctx->ops.trigger_shutter(false, false, true);
            }
            ctx->shutter_pressed = false;
            ctx->base_write_seq = write_seq;
            ctx->state = ZVP_FBRK_WAIT_WRITE;
            ctx->state_enter_ms = now_ms;
            fbrk_set_status(ctx, "waiting write");
        }
        break;

    case ZVP_FBRK_WAIT_WRITE:
        if (write_seq != ctx->base_write_seq) {
            if (ctx->progress < 0xFFu) {
                ctx->progress++;
            }
            char logb[112];
            snprintf(logb, sizeof(logb), "[fbrk] shot written progress=%u/%u",
                     (unsigned)ctx->progress, (unsigned)ctx->shots_total);
            fbrk_log(ctx, logb);
            if (ctx->progress < ctx->shots_total) {
                (void)fbrk_begin_switch(ctx, ctx->progress, now_ms);
            } else {
                (void)fbrk_begin_rearm(ctx, now_ms);
            }
        } else if (elapsed >= ZVP_FBRK_WRITE_TIMEOUT_MS) {
            char logb[112];
            snprintf(logb, sizeof(logb), "[fbrk] write timeout %llums -> cancel",
                     (unsigned long long)elapsed);
            fbrk_log(ctx, logb);
            (void)zvp_fbrk_cancel(ctx, ZVP_FBRK_ERR_WRITE_TIMEOUT);
        }
        break;

    case ZVP_FBRK_REARM_WAIT: {
        uint32_t delta = live_hits - ctx->live_hits_base;
        if (delta >= ZVP_FBRK_SETTLE_FRAMES || elapsed >= ZVP_FBRK_SWITCH_TIMEOUT_MS) {
            ctx->base_write_seq = write_seq;
            ctx->base_exp_seq = exp_seq;
            ctx->progress = 0u;
            ctx->cur_slot_idx = 0u;
            ctx->state = ZVP_FBRK_ARMED;
            ctx->state_enter_ms = now_ms;
            fbrk_set_status(ctx, "armed");
            char logb[128];
            snprintf(logb, sizeof(logb),
                     "[fbrk] rearmed (slot A ready) w=%u e=%u",
                     (unsigned)ctx->base_write_seq, (unsigned)ctx->base_exp_seq);
            fbrk_log(ctx, logb);
        }
        break;
    }

    case ZVP_FBRK_IDLE:
    default:
        break;
    }

    return (ctx->state != prev_state) || (ctx->progress != prev_progress);
}

const char *zvp_fbrk_state_name(zvp_fbrk_state_t st)
{
    switch (st) {
    case ZVP_FBRK_IDLE:             return "IDLE";
    case ZVP_FBRK_ARMED:            return "ARMED";
    case ZVP_FBRK_WAIT_FIRST_WRITE: return "WAIT_FIRST_WRITE";
    case ZVP_FBRK_SWITCH_WAIT:      return "SWITCH_WAIT";
    case ZVP_FBRK_SHOOT_PRESS:      return "SHOOT_PRESS";
    case ZVP_FBRK_SHOOT_WAIT_EXP:   return "SHOOT_WAIT_EXP";
    case ZVP_FBRK_SHOOT_RELEASE:    return "SHOOT_RELEASE";
    case ZVP_FBRK_WAIT_WRITE:       return "WAIT_WRITE";
    case ZVP_FBRK_REARM_WAIT:       return "REARM_WAIT";
    default:                        return "UNKNOWN";
    }
}

const char *zvp_fbrk_err_name(zvp_fbrk_err_t err)
{
    switch (err) {
    case ZVP_FBRK_ERR_NONE:              return "NONE";
    case ZVP_FBRK_ERR_IN_PLAYBACK:       return "IN_PLAYBACK";
    case ZVP_FBRK_ERR_RECORDING:         return "RECORDING";
    case ZVP_FBRK_ERR_FB_RUNNING:        return "FB_RUNNING";
    case ZVP_FBRK_ERR_LUT_FAILED:        return "LUT_FAILED";
    case ZVP_FBRK_ERR_SHUTTER_FAILED:    return "SHUTTER_FAILED";
    case ZVP_FBRK_ERR_EXP_TIMEOUT:       return "EXP_TIMEOUT";
    case ZVP_FBRK_ERR_WRITE_TIMEOUT:     return "WRITE_TIMEOUT";
    case ZVP_FBRK_ERR_FIRST_WRITE_TIMEOUT: return "FIRST_WRITE_TIMEOUT";
    case ZVP_FBRK_ERR_USER_CANCEL:       return "USER_CANCEL";
    case ZVP_FBRK_ERR_MENU_OPEN:         return "MENU_OPEN";
    case ZVP_FBRK_ERR_PLAYBACK_ENTER:    return "PLAYBACK_ENTER";
    case ZVP_FBRK_ERR_RECORDING_START:   return "RECORDING_START";
    default:                             return "UNKNOWN";
    }
}
