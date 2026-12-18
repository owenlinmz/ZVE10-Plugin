#include "zvp_focus_bracket.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void fb_log(const zvp_fb_ctx_t *ctx, const char *msg)
{
    if (ctx && ctx->ops.log_msg && msg) {
        ctx->ops.log_msg(msg);
    }
}

static void fb_set_status(zvp_fb_ctx_t *ctx, const char *msg)
{
    if (!ctx || !msg) {
        return;
    }
    snprintf(ctx->status_msg, sizeof(ctx->status_msg), "%s", msg);
}

static void fb_clamp_config(zvp_fb_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    if (cfg->shot_count < ZVP_FB_SHOTS_MIN) {
        cfg->shot_count = ZVP_FB_SHOTS_MIN;
    } else if (cfg->shot_count > ZVP_FB_SHOTS_MAX) {
        cfg->shot_count = ZVP_FB_SHOTS_MAX;
    }
    if (cfg->step_size < ZVP_FB_STEP_MIN) {
        cfg->step_size = ZVP_FB_STEP_MIN;
    } else if (cfg->step_size > ZVP_FB_STEP_MAX) {
        cfg->step_size = ZVP_FB_STEP_MAX;
    }
    if ((uint32_t)cfg->direction >= (uint32_t)ZVP_FB_DIR_COUNT) {
        cfg->direction = ZVP_FB_DIR_NEAR_TO_FAR;
    }
    if ((uint32_t)cfg->order >= (uint32_t)ZVP_FB_ORDER_COUNT) {
        cfg->order = ZVP_FB_ORDER_0_TO_PLUS;
    }
    if (cfg->settle_ms < ZVP_FB_SETTLE_MIN_MS) {
        cfg->settle_ms = ZVP_FB_SETTLE_MIN_MS;
    } else if (cfg->settle_ms > ZVP_FB_SETTLE_MAX_MS) {
        cfg->settle_ms = ZVP_FB_SETTLE_MAX_MS;
    }
    if ((uint32_t)cfg->focus_method >= (uint32_t)ZVP_FB_METHOD_COUNT) {
        cfg->focus_method = ZVP_FB_METHOD_AUTO;
    }
    if ((uint32_t)cfg->shutter_mode >= (uint32_t)ZVP_FB_SHUTTER_COUNT) {
        cfg->shutter_mode = ZVP_FB_SHUTTER_MODEL_EXEC;
    }
}

static void fb_cleanup_hw(zvp_fb_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    /* 实测 spd=0 为微步并非刹车，cleanup 仅清除软件标记，绝不再下发假 STOP(spd=0) */
    ctx->drive_active = false;
    if (ctx->shutter_keys_held && ctx->ops.trigger_shutter) {
        (void)ctx->ops.trigger_shutter(ctx->cfg.shutter_mode, false, false, true);
        ctx->shutter_keys_held = false;
    }
    if (ctx->switched_to_mf && ctx->ops.set_focus_mode) {
        int rc = ctx->ops.set_focus_mode(ctx->orig_focus_mode);
        ctx->switched_to_mf = false;
        char logb[96];
        snprintf(logb, sizeof(logb), "[fb] cleanup: restore fmode=%d rc=%d",
                 (int)ctx->orig_focus_mode, rc);
        fb_log(ctx, logb);
    }
}

static void fb_enter_state(zvp_fb_ctx_t *ctx, zvp_fb_state_t st, uint64_t now_ms)
{
    ctx->state = st;
    ctx->state_enter_ms = now_ms;
}

/* 增量档位(1..10) -> 估算的 fdist 偏移量。仅用于日志参考。 */
static int32_t fb_compute_increment_fd(int32_t base, uint8_t inc)
{
    if (base <= 0) base = ZVP_FB_FD_NEAR_END;
    if (inc < ZVP_FB_STEP_MIN) inc = ZVP_FB_STEP_MIN;
    if (inc > ZVP_FB_STEP_MAX) inc = ZVP_FB_STEP_MAX;
    int64_t s = (int64_t)base * (int64_t)inc / 200;
    if (s < 8) s = 8;
    if (s > (int64_t)ZVP_FB_FD_FAR_END / 4) s = ZVP_FB_FD_FAR_END / 4;
    return (int32_t)s;
}

/* 原厂式自动包围：此刻已切 MF。
 *   0→+   : 从当前焦点起，每张按 (spd, repeat) 向远驱动，拍满张数或触远限位即结束
 *   0→-→+ : 当前 / 近(K发) / 远(2K发) 三张，张数无效 */
static void fb_build_auto_targets(zvp_fb_ctx_t *ctx)
{
    if (!ctx->lens.focus_dist_valid) {
        fb_log(ctx, "[fb] auto bracket: no valid fdist, fallback blind step");
        ctx->auto_bracket = false;
        ctx->auto_three = false;
        ctx->preset_active = false;
        ctx->homing_pending = true;
        return;
    }
    int32_t base = ctx->lens.focus_dist;
    if (base <= 0) base = ZVP_FB_FD_NEAR_END;
    int32_t step = fb_compute_increment_fd(base, ctx->cfg.step_size);
    int spd = 0;
    uint8_t rep = 1u;
    zvp_fb_step_profile(ctx->cfg.step_size, &spd, &rep);

    ctx->auto_base_fd = base;
    ctx->auto_step_fd = step;
    ctx->auto_repeat_left = 0u;
    ctx->auto_step_pending = false;
    ctx->auto_last_fd = base;
    ctx->auto_stall = 0u;
    ctx->auto_retry = 0u;
    ctx->auto_step_pulse_ms = zvp_fb_calc_pulse_ms(ctx->cfg.step_size);
    ctx->preset_tol = ZVP_FB_PRESET_TOL;

    if (ctx->cfg.order == ZVP_FB_ORDER_0_MINUS_PLUS) {
        ctx->preset_count = 0u;
        ctx->preset_target = base;
        ctx->shots_planned = 3u;
        ctx->auto_bracket = false;
        ctx->auto_three = true;
    } else {
        uint16_t n = ctx->cfg.shot_count;
        if (n < ZVP_FB_SHOTS_MIN) n = ZVP_FB_SHOTS_MIN;
        if (n > ZVP_FB_SHOTS_MAX) n = ZVP_FB_SHOTS_MAX;
        ctx->preset_count = 0u;
        ctx->preset_target = base;
        ctx->shots_planned = n;   /* 触远限位会提前结束 */
        ctx->auto_bracket = true;
        ctx->auto_three = false;
    }
    ctx->preset_active = true;

    char logb[160];
    snprintf(logb, sizeof(logb),
             "[fb] auto bracket: base=%d inc=%u(spd=%d rep=%u) order=%d -> %u shots",
             (int)base, (unsigned)ctx->cfg.step_size, spd, (unsigned)rep,
             (int)ctx->cfg.order, (unsigned)ctx->shots_planned);
    fb_log(ctx, logb);
}

/* 归位优先：开拍前沿扫描反方向推到限位，保证后续每一步都有行程。 */
static void fb_begin_shoot_or_home(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    /* 首次进入（无手动预设点、无归位请求）：生成原厂式自动包围目标 */
    if (!ctx->preset_active && !ctx->homing_pending) {
        fb_build_auto_targets(ctx);
    }
    if (ctx->preset_active) {
        /* 预设/自动模式：第一张前直接闭环奔向 preset_target */
        fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
        return;
    }
    if (ctx->homing_pending) {
        ctx->homing_pending = false;
        ctx->homing = true;
        fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
        fb_log(ctx, "[fb] homing to opposite limit before sweep");
        return;
    }
    fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
}

void zvp_fb_step_profile(uint8_t step_size, int *out_speed, uint8_t *out_repeats)
{
    static const struct {
        int     spd;
        uint8_t rep;
    } k_prof[ZVP_FB_STEP_MAX] = {
        { 0, 1u }, /* 档位 1  -> ~0.025 m^-1 */
        { 0, 2u }, /* 档位 2  -> ~0.050 m^-1 */
        { 0, 3u }, /* 档位 3  -> ~0.075 m^-1 */
        { 2, 1u }, /* 档位 4  -> ~0.080 m^-1 */
        { 3, 1u }, /* 档位 5  -> ~0.20  m^-1 (默认) */
        { 3, 2u }, /* 档位 6  -> ~0.40  m^-1 */
        { 3, 3u }, /* 档位 7  -> ~0.60  m^-1 */
        { 3, 4u }, /* 档位 8  -> ~0.80  m^-1 */
        { 3, 6u }, /* 档位 9  -> ~1.20  m^-1 */
        { 3, 8u }, /* 档位 10 -> ~1.60  m^-1 */
    };
    if (step_size < ZVP_FB_STEP_MIN) step_size = ZVP_FB_STEP_MIN;
    if (step_size > ZVP_FB_STEP_MAX) step_size = ZVP_FB_STEP_MAX;
    if (out_speed)   *out_speed   = k_prof[step_size - 1u].spd;
    if (out_repeats) *out_repeats = k_prof[step_size - 1u].rep;
}

uint32_t zvp_fb_calc_pulse_ms(uint8_t step_size)
{
    uint8_t rep = 1u;
    zvp_fb_step_profile(step_size, NULL, &rep);
    return (uint32_t)rep * ZVP_FB_STEP_GAP_MS;
}

const char *zvp_fb_state_name(zvp_fb_state_t st)
{
    switch (st) {
    case ZVP_FB_STATE_IDLE:           return "IDLE";
    case ZVP_FB_STATE_PRECHECK:       return "PRECHECK";
    case ZVP_FB_STATE_SWITCH_MF_WAIT: return "SWITCH_MF";
    case ZVP_FB_STATE_SHOOT_S1:       return "SHOOT_S1";
    case ZVP_FB_STATE_SHOOT_S2:       return "SHOOT_S2";
    case ZVP_FB_STATE_SHOOT_ARM_WAIT: return "SHOOT_ARM";
    case ZVP_FB_STATE_SHOOT_REL:      return "SHOOT_REL";
    case ZVP_FB_STATE_WAIT_CAPTURE:   return "WAIT_CAPTURE";
    case ZVP_FB_STATE_STEP_START:     return "STEP_START";
    case ZVP_FB_STATE_STEP_STOP_WAIT: return "STEP_STOP";
    case ZVP_FB_STATE_SETTLE:         return "SETTLE";
    case ZVP_FB_STATE_DONE:           return "DONE";
    case ZVP_FB_STATE_ABORTED:        return "ABORTED";
    case ZVP_FB_STATE_ERROR:          return "ERROR";
    default:                          return "UNKNOWN";
    }
}

const char *zvp_fb_err_name(zvp_fb_err_t err)
{
    switch (err) {
    case ZVP_FB_ERR_NONE:               return "NONE";
    case ZVP_FB_ERR_NO_ELECTRONIC_LENS: return "NO_LENS";
    case ZVP_FB_ERR_IN_PLAYBACK:        return "IN_PLAYBACK";
    case ZVP_FB_ERR_FOCUS_CMD_FAILED:   return "FOCUS_CMD_FAILED";
    case ZVP_FB_ERR_SHUTTER_FAILED:     return "SHUTTER_FAILED";
    case ZVP_FB_ERR_CAPTURE_TIMEOUT:    return "CAPTURE_TIMEOUT";
    default:                            return "UNKNOWN";
    }
}

void zvp_fb_default_config(zvp_fb_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->shot_count     = ZVP_FB_SHOTS_DEFAULT;
    cfg->step_size      = ZVP_FB_STEP_DEFAULT;
    cfg->direction      = ZVP_FB_DIR_NEAR_TO_FAR;
    cfg->order          = ZVP_FB_ORDER_0_TO_PLUS;
    cfg->settle_ms      = ZVP_FB_SETTLE_DEFAULT;
    cfg->focus_method   = ZVP_FB_METHOD_AUTO;
    cfg->shutter_mode   = ZVP_FB_SHUTTER_MODEL_EXEC;
    cfg->auto_switch_mf = true;
}

void zvp_fb_init(zvp_fb_ctx_t *ctx, const zvp_fb_platform_ops_t *ops)
{
    if (!ctx) {
        return;
    }
    zvp_fb_platform_ops_t local_ops;
    if (ops) {
        local_ops = *ops;
    } else {
        memset(&local_ops, 0, sizeof(local_ops));
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->ops = local_ops;
    zvp_fb_default_config(&ctx->cfg);
    ctx->state = ZVP_FB_STATE_IDLE;
    ctx->last_err = ZVP_FB_ERR_NONE;
    fb_set_status(ctx, "ready");
    ctx->initialized = true;
}

void zvp_fb_set_config(zvp_fb_ctx_t *ctx, const zvp_fb_config_t *cfg)
{
    if (!ctx || !cfg) {
        return;
    }
    ctx->cfg = *cfg;
    fb_clamp_config(&ctx->cfg);
}

bool zvp_fb_is_running(const zvp_fb_ctx_t *ctx)
{
    if (!ctx) {
        return false;
    }
    return ctx->state != ZVP_FB_STATE_IDLE &&
           ctx->state != ZVP_FB_STATE_DONE &&
           ctx->state != ZVP_FB_STATE_ABORTED &&
           ctx->state != ZVP_FB_STATE_ERROR;
}

int zvp_fb_stop(zvp_fb_ctx_t *ctx, bool is_error, zvp_fb_err_t err_code)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    zvp_fb_state_t prev_st = ctx->state;
    fb_cleanup_hw(ctx);
    ctx->shots_planned = 0u;
    ctx->manual_step_pending = false;
    if (is_error) {
        ctx->state = ZVP_FB_STATE_ERROR;
        ctx->last_err = err_code;
        char msg[96];
        snprintf(msg, sizeof(msg), "err=%d(%s) shots=%u rc=%u",
                 (int)err_code, zvp_fb_err_name(err_code),
                 (unsigned)ctx->shots_done, (unsigned)ctx->last_diag_rc);
        fb_set_status(ctx, msg);
        char logb[128];
        snprintf(logb, sizeof(logb), "[fb] error stop: %s from=%s",
                 msg, zvp_fb_state_name(prev_st));
        fb_log(ctx, logb);
    } else if (zvp_fb_is_running(ctx)) {
        ctx->state = ZVP_FB_STATE_ABORTED;
        ctx->last_err = ZVP_FB_ERR_NONE;
        char msg[96];
        snprintf(msg, sizeof(msg), "aborted %u/%u", (unsigned)ctx->shots_done,
                 (unsigned)ctx->cfg.shot_count);
        fb_set_status(ctx, msg);
        char logb[128];
        snprintf(logb, sizeof(logb), "[fb] %s from=%s", msg, zvp_fb_state_name(prev_st));
        fb_log(ctx, logb);
    } else {
        ctx->state = ZVP_FB_STATE_IDLE;
        ctx->last_err = ZVP_FB_ERR_NONE;
    }
    return 0;
}

void zvp_fb_ack_finished(zvp_fb_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    if (ctx->state == ZVP_FB_STATE_DONE ||
        ctx->state == ZVP_FB_STATE_ABORTED ||
        ctx->state == ZVP_FB_STATE_ERROR) {
        ctx->state = ZVP_FB_STATE_IDLE;
        ctx->last_err = ZVP_FB_ERR_NONE;
        fb_set_status(ctx, "ready");
    }
}

int zvp_fb_start(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    if (zvp_fb_is_running(ctx)) {
        return -EBUSY;
    }
    /* 若还有挂起的「记录对焦点」请求，开拍前尽力完成一次，
     * 避免用户快速点「开始」时漏掉最后一个点。 */
    if (ctx->preset_add_pending) {
        (void)zvp_fb_preset_poll_pending(ctx, now_ms);
    }
    fb_clamp_config(&ctx->cfg);
    ctx->last_err = ZVP_FB_ERR_NONE;
    ctx->shots_done = 0u;
    ctx->shots_planned = ctx->preset_count > 0u ? ctx->preset_count : ctx->cfg.shot_count;
    ctx->hit_limit = false;
    ctx->switched_to_mf = false;
    ctx->manual_step_pending = false;
    ctx->drive_active = false;
    ctx->shutter_keys_held = false;
    ctx->exp_seen_for_shot = false;
    ctx->auto_bracket = false;
    ctx->auto_three = false;
    ctx->auto_repeat_left = 0u;
    ctx->auto_step_pending = false;
    ctx->auto_stall = 0u;
    ctx->auto_retry = 0u;
    ctx->auto_last_fd = 0;
    ctx->auto_step_pulse_ms = zvp_fb_calc_pulse_ms(ctx->cfg.step_size);
    ctx->preset_tol = ZVP_FB_PRESET_TOL;   /* 仅手动点模式使用 */
    ctx->preset_seek_start_ms = 0u;
    if (ctx->preset_count > 0u) {
        /* 手动预设点模式（兼容/测试）：第一张前直接奔向 preset_fd[0] */
        ctx->preset_active = true;
        ctx->preset_target = ctx->preset_fd[0];
        ctx->homing_pending = false;
        char logb[96];
        snprintf(logb, sizeof(logb), "[fb] preset mode: %u points, first=%d",
                 (unsigned)ctx->preset_count, (int)ctx->preset_target);
        fb_log(ctx, logb);
    } else {
        /* 原厂式自动包围：从当前对焦位置起步，切 MF 后由 fb_build_auto_targets()
         * 按增量+张数+顺序生成目标；不做归位（归位会破坏"从当前焦点开始"的语义）。 */
        ctx->preset_active = false;
        ctx->homing_pending = false;
        ctx->shots_planned = ctx->cfg.shot_count;
    }
    ctx->homing = false;
    ctx->next_step_after_ms = 0u;
    ctx->last_diag_rc = 0u;
    fb_enter_state(ctx, ZVP_FB_STATE_PRECHECK, now_ms);
    fb_set_status(ctx, "checking lens...");
    fb_log(ctx, "[fb] start requested");
    return 0;
}

bool zvp_fb_poll_lens(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized || !ctx->ops.read_lens_info) {
        return false;
    }
    zvp_fb_lens_info_t info;
    memset(&info, 0, sizeof(info));
    if (ctx->ops.read_lens_info(&info) != 0) {
        return false;
    }
    ctx->lens = info;
    ctx->last_lens_poll_ms = now_ms;
    return true;
}

static void fb_capture_focus_baseline(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    (void)zvp_fb_poll_lens(ctx, now_ms);
    ctx->pre_step_fdist = ctx->lens.focus_dist;
    ctx->pre_step_mfbar = ctx->lens.mf_bar_val;
    ctx->pre_step_fdist_valid = ctx->lens.focus_dist_valid;
    ctx->pre_step_mfbar_valid = ctx->lens.mf_bar_valid;
    ctx->pre_step_valid = ctx->lens.focus_dist_valid || ctx->lens.mf_bar_valid;
}

/* 步进结束后重新读一次对焦量，与步进前基线对比：Δ 为 0 说明马达没推动对焦点。 */
static void fb_log_focus_delta(zvp_fb_ctx_t *ctx, uint64_t now_ms, const char *tag)
{
    if (!ctx || !ctx->pre_step_valid) {
        return;
    }
    (void)zvp_fb_poll_lens(ctx, now_ms);
    int32_t d_fd = ctx->pre_step_fdist_valid && ctx->lens.focus_dist_valid
                       ? (ctx->lens.focus_dist - ctx->pre_step_fdist) : 0;
    int32_t d_mb = ctx->pre_step_mfbar_valid && ctx->lens.mf_bar_valid
                       ? (ctx->lens.mf_bar_val - ctx->pre_step_mfbar) : 0;
    bool moved = (d_fd != 0) || (d_mb != 0);
    char logb[144];
    snprintf(logb, sizeof(logb),
             "[fb] %s focus: fdist=%d(%+d,v=%d) mfbar=%d(%+d,v=%d)%s",
             tag ? tag : "step", (int)ctx->lens.focus_dist, (int)d_fd,
             ctx->lens.focus_dist_valid ? 1 : 0, (int)ctx->lens.mf_bar_val,
             (int)d_mb, ctx->lens.mf_bar_valid ? 1 : 0,
             moved ? "" : " NO_MOVE");
    fb_log(ctx, logb);
    ctx->pre_step_valid = false;
}

static void fb_handle_precheck(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    zvp_fb_lens_info_t info;
    memset(&info, 0, sizeof(info));
    if (ctx->ops.read_lens_info && ctx->ops.read_lens_info(&info) == 0) {
        ctx->lens = info;
    }
    {
        char logb[112];
        snprintf(logb, sizeof(logb),
                 "[fb] precheck: pb=%d elec=%d fx10=%u fmode=%d(v=%d) fdist=%d mfbar=%d",
                 info.in_playback ? 1 : 0, info.has_electronic_lens ? 1 : 0,
                 (unsigned)info.focal_x10, (int)info.focus_mode,
                 info.focus_mode_valid ? 1 : 0, (int)info.focus_dist, (int)info.mf_bar_val);
        fb_log(ctx, logb);
    }
    if (info.in_playback) {
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_IN_PLAYBACK);
        return;
    }
    if (!info.has_electronic_lens) {
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_NO_ELECTRONIC_LENS);
        return;
    }

    if (ctx->cfg.auto_switch_mf && ctx->ops.set_focus_mode &&
        info.focus_mode_valid && info.focus_mode != ZVP_FB_FOCUS_MODE_MF) {
        int rc = ctx->ops.set_focus_mode(ZVP_FB_FOCUS_MODE_MF);
        if (rc == 0) {
            ctx->orig_focus_mode = info.focus_mode;
            ctx->switched_to_mf = true;
            char logb[80];
            snprintf(logb, sizeof(logb), "[fb] switch MF sent (orig=%d)", (int)info.focus_mode);
            fb_log(ctx, logb);
            fb_set_status(ctx, "switching to MF");
            fb_enter_state(ctx, ZVP_FB_STATE_SWITCH_MF_WAIT, now_ms);
            return;
        }
        ctx->last_diag_rc = (uint32_t)rc;
        char logb[80];
        snprintf(logb, sizeof(logb), "[fb] switch MF failed rc=%d", rc);
        fb_log(ctx, logb);
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_FOCUS_CMD_FAILED);
        return;
    }

    fb_begin_shoot_or_home(ctx, now_ms);
}

static void fb_handle_shoot_s1(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    {
        char logb[64];
        snprintf(logb, sizeof(logb), "[fb] shoot_s1 enter mode=%d shot=%u/%u",
                 (int)ctx->cfg.shutter_mode,
                 (unsigned)(ctx->shots_done + 1u),
                 (unsigned)ctx->shots_planned);
        fb_log(ctx, logb);
    }
    ctx->base_write_seq = ctx->ops.get_write_still_seq ? ctx->ops.get_write_still_seq() : 0u;
    ctx->base_exp_seq   = ctx->ops.get_exposure_seq    ? ctx->ops.get_exposure_seq()    : 0u;
    ctx->exp_seen_for_shot = false;
    ctx->exp_seen_ms = 0u;

    if (!ctx->ops.trigger_shutter) {
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_SHUTTER_FAILED);
        return;
    }
    int rc = ctx->ops.trigger_shutter(ctx->cfg.shutter_mode, true, false, false);
    if (rc != 0) {
        ctx->last_diag_rc = (uint32_t)rc;
        char logb[80];
        snprintf(logb, sizeof(logb), "[fb] shoot S1 failed rc=%d", rc);
        fb_log(ctx, logb);
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_SHUTTER_FAILED);
        return;
    }
    ctx->shutter_keys_held = true;
    {
        char logb[80];
        snprintf(logb, sizeof(logb), "[fb] shoot %u/%u S1 ok (w=%u e=%u) -> SHOOT_S2",
                 (unsigned)(ctx->shots_done + 1u), (unsigned)ctx->shots_planned,
                 (unsigned)ctx->base_write_seq, (unsigned)ctx->base_exp_seq);
        fb_log(ctx, logb);
    }
    char msg[96];
    snprintf(msg, sizeof(msg), "shooting %u/%u",
             (unsigned)(ctx->shots_done + 1u), (unsigned)ctx->shots_planned);
    fb_set_status(ctx, msg);
    fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S2, now_ms);
}

static int32_t fb_i32abs(int32_t v) { return v < 0 ? -v : v; }

static void fb_handle_step_start(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    /* 刚写完卡时相机仍在收尾，立刻发 FocusDrive 会被静默丢弃（真机：单步可用、包围不动）。
     * 归位阶段不受此限，因为它发生在第一张之前。 */
    if (!ctx->homing && now_ms < ctx->next_step_after_ms) {
        return;
    }
    if (!ctx->ops.step_focus_start) {
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_FOCUS_CMD_FAILED);
        return;
    }
    bool needs_stop = false;
    bool limit_reached = false;
    uint32_t diag_rc = 0u;
    zvp_fb_dir_t drive_dir = ctx->homing
                                 ? ((ctx->cfg.direction == ZVP_FB_DIR_NEAR_TO_FAR)
                                        ? ZVP_FB_DIR_FAR_TO_NEAR : ZVP_FB_DIR_NEAR_TO_FAR)
                                 : ctx->cfg.direction;
    if (ctx->auto_bracket || ctx->auto_three) {
        /* 自动包围：方向固定，按 (spd, repeat) 查表逐发推进，不在此处按 fdist 闭环。 */
        if (ctx->shots_done == 0u) {
            /* 第 1 张就是用户当前选定的对焦位置，无需驱动 */
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
            return;
        }
        if (ctx->auto_three) {
            /* 第 2 张往近走 K 发，第 3 张从近点往远必须走 2*K 发跨越原位到远侧 */
            drive_dir = (ctx->shots_done == 1u) ? ZVP_FB_DIR_FAR_TO_NEAR
                                                : ZVP_FB_DIR_NEAR_TO_FAR;
        } else {
            drive_dir = ZVP_FB_DIR_NEAR_TO_FAR;   /* 0→+ 一路向远 */
        }
        if (!ctx->auto_step_pending) {
            ctx->auto_step_pending = true;
            if (ctx->auto_retry == 0u) {
                (void)zvp_fb_poll_lens(ctx, now_ms);
                if (ctx->lens.focus_dist_valid) {
                    ctx->auto_last_fd = ctx->lens.focus_dist;
                }
            }
        }
        int spd_log = 0;
        uint8_t rep_log = 1u;
        zvp_fb_step_profile(ctx->cfg.step_size, &spd_log, &rep_log);
        char logb[112];
        snprintf(logb, sizeof(logb), "[fb] auto drive shot=%u dir=%d spd=%d left=%u",
                 (unsigned)(ctx->shots_done + 1u), (int)drive_dir,
                 spd_log, (unsigned)ctx->auto_repeat_left);
        fb_log(ctx, logb);
    } else if (ctx->preset_active) {
        if (ctx->preset_seek_start_ms == 0u) {
            ctx->preset_seek_start_ms = now_ms;
        }
        (void)zvp_fb_poll_lens(ctx, now_ms);
        int32_t cur = ctx->lens.focus_dist_valid ? ctx->lens.focus_dist : ctx->preset_target;
        int32_t tol0 = (int32_t)(ctx->preset_tol ? ctx->preset_tol : ZVP_FB_PRESET_TOL);
        bool seek_timed_out = (now_ms >= ctx->preset_seek_start_ms) &&
                              ((now_ms - ctx->preset_seek_start_ms) >= ZVP_FB_PRESET_SEEK_MAX_MS);
        if (fb_i32abs(ctx->preset_target - cur) <= tol0 || seek_timed_out) {
            char logb[80];
            snprintf(logb, sizeof(logb), "[fb] preset %s %d (cur=%d)",
                     seek_timed_out ? "timeout" : "reached",
                     (int)ctx->preset_target, (int)cur);
            fb_log(ctx, logb);
            ctx->preset_seek_start_ms = 0u;
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
            return;
        }
        /* fdist(mm) 增大 = 往远（NEAR_TO_FAR），减小 = 往近（FAR_TO_NEAR） */
        drive_dir = (ctx->preset_target > cur) ? ZVP_FB_DIR_NEAR_TO_FAR
                                               : ZVP_FB_DIR_FAR_TO_NEAR;
        char logb[96];
        snprintf(logb, sizeof(logb), "[fb] preset seek target=%d cur=%d dir=%d",
                 (int)ctx->preset_target, (int)cur, (int)drive_dir);
        fb_log(ctx, logb);
    }
    fb_capture_focus_baseline(ctx, now_ms);
    {
        int spd_p = 0;
        zvp_fb_step_profile(ctx->cfg.step_size, &spd_p, NULL);
        char pbuf[144];
        snprintf(pbuf, sizeof(pbuf),
                 "[fb] drive pre: shot=%u fmode=%d(v=%d) fdist=%d(v=%d) dir=%d spd=%d gap=%ums",
                 (unsigned)(ctx->shots_done + 1u), (int)ctx->lens.focus_mode,
                 ctx->lens.focus_mode_valid ? 1 : 0, (int)ctx->lens.focus_dist,
                 ctx->lens.focus_dist_valid ? 1 : 0, (int)drive_dir, spd_p,
                 (unsigned)ZVP_FB_STEP_GAP_MS);
        fb_log(ctx, pbuf);
    }
    int rc = ctx->ops.step_focus_start(ctx->cfg.focus_method,
                                       drive_dir,
                                       ctx->cfg.step_size,
                                       &needs_stop,
                                       &limit_reached,
                                       &diag_rc);
    (void)needs_stop;
    ctx->last_diag_rc = diag_rc;

    /* 归位阶段触限位是预期结果，不能当成“拍摄完成” */
    if (limit_reached && !ctx->homing) {
        ctx->hit_limit = true;
        fb_cleanup_hw(ctx);
        fb_enter_state(ctx, ZVP_FB_STATE_DONE, now_ms);
        fb_set_status(ctx, "done (focus limit)");
        fb_log(ctx, "[fb] focus limit reached, finishing cleanly");
        return;
    }
    if (rc != 0) {
        (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_FOCUS_CMD_FAILED);
        return;
    }

    /* 单发自停驱动：一律进入 STEP_STOP_WAIT，固定从实际发送时刻起等满 ZVP_FB_STEP_GAP_MS (280ms) */
    ctx->drive_active = false;
    ctx->active_dir = drive_dir;
    ctx->step_pulse_ms = ZVP_FB_STEP_GAP_MS;
    fb_enter_state(ctx, ZVP_FB_STATE_STEP_STOP_WAIT, now_ms);
    fb_set_status(ctx, ctx->homing ? "homing focus..." : "stepping focus...");
}

static int fb_begin_manual_step(zvp_fb_ctx_t *ctx, zvp_fb_dir_t dir, uint64_t now_ms)
{
    bool needs_stop = false;
    bool limit_reached = false;
    uint32_t diag_rc = 0u;
    int rc = ctx->ops.step_focus_start(ctx->cfg.focus_method, dir, ctx->cfg.step_size,
                                       &needs_stop, &limit_reached, &diag_rc);
    (void)needs_stop;
    ctx->last_diag_rc = diag_rc;
    if (limit_reached) {
        ctx->state = ZVP_FB_STATE_IDLE;
        fb_set_status(ctx, "limit reached");
        return 0;
    }
    if (rc != 0) {
        ctx->state = ZVP_FB_STATE_IDLE;
        fb_set_status(ctx, "step failed");
        return rc;
    }
    ctx->shots_planned = 0u; /* 标记为单步模式 */
    ctx->drive_active = false;
    ctx->active_dir = dir;
    ctx->step_pulse_ms = ZVP_FB_STEP_GAP_MS;
    fb_enter_state(ctx, ZVP_FB_STATE_STEP_STOP_WAIT, now_ms);
    fb_set_status(ctx, "stepping...");
    return 0;
}

void zvp_fb_tick(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    static zvp_fb_state_t s_last_logged_state = ZVP_FB_STATE_IDLE;
    if (!ctx || !ctx->initialized || !zvp_fb_is_running(ctx)) {
        s_last_logged_state = ZVP_FB_STATE_IDLE;
        return;
    }

    uint64_t elapsed = (now_ms >= ctx->state_enter_ms) ? (now_ms - ctx->state_enter_ms) : 0u;
    if (ctx->state != s_last_logged_state) {
        s_last_logged_state = ctx->state;
        char logb[96];
        snprintf(logb, sizeof(logb), "[fb] tick enter st=%s elapsed=%llu shots=%u/%u",
                 zvp_fb_state_name(ctx->state), (unsigned long long)elapsed,
                 (unsigned)ctx->shots_done, (unsigned)ctx->shots_planned);
        fb_log(ctx, logb);
    }

    switch (ctx->state) {
    case ZVP_FB_STATE_PRECHECK:
        fb_handle_precheck(ctx, now_ms);
        break;

    case ZVP_FB_STATE_SWITCH_MF_WAIT:
        if (elapsed >= ZVP_FB_POST_MF_WAIT_MS) {
            zvp_fb_lens_info_t chk;
            memset(&chk, 0, sizeof(chk));
            bool got = (ctx->ops.read_lens_info && ctx->ops.read_lens_info(&chk) == 0);
            if (got) {
                ctx->lens = chk;
            }
            bool is_mf = (got && chk.focus_mode_valid && chk.focus_mode == ZVP_FB_FOCUS_MODE_MF);
            if (is_mf || !got || elapsed >= ZVP_FB_MF_WAIT_MAX_MS) {
                char logb[112];
                snprintf(logb, sizeof(logb),
                         "[fb] after MF wait (%llums): mf=%d fmode=%d(v=%d) fdist=%d mfbar=%d",
                         (unsigned long long)elapsed, is_mf ? 1 : 0,
                         (int)chk.focus_mode, chk.focus_mode_valid ? 1 : 0,
                         (int)chk.focus_dist, (int)chk.mf_bar_val);
                fb_log(ctx, logb);
                if (ctx->manual_step_pending) {
                    zvp_fb_dir_t step_dir = ctx->manual_step_dir;
                    ctx->manual_step_pending = false;
                    (void)fb_begin_manual_step(ctx, step_dir, now_ms);
                } else {
                    fb_begin_shoot_or_home(ctx, now_ms);
                }
            }
        }
        break;

    case ZVP_FB_STATE_SHOOT_S1:
        fb_handle_shoot_s1(ctx, now_ms);
        break;

    case ZVP_FB_STATE_SHOOT_S2:
        if (elapsed >= ZVP_FB_S1_HOLD_MS) {
            int rc = ctx->ops.trigger_shutter(ctx->cfg.shutter_mode, true, true, false);
            if (rc != 0) {
                ctx->last_diag_rc = (uint32_t)rc;
                char logb[80];
                snprintf(logb, sizeof(logb), "[fb] shoot S2 failed rc=%d", rc);
                fb_log(ctx, logb);
                (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_SHUTTER_FAILED);
                break;
            }
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_ARM_WAIT, now_ms);
        }
        break;

    case ZVP_FB_STATE_SHOOT_ARM_WAIT: {
        /* 释放必须晚于相机受理曝光：过早释放会被丢弃，遥控键状态残留"按住"，
         * 下一次 startStillCaptureBT 被静默忽略（实机第 2 张起不出快门）。 */
        uint32_t cur_e = ctx->ops.get_exposure_seq ? ctx->ops.get_exposure_seq() : 0u;
        if (!ctx->exp_seen_for_shot && cur_e != ctx->base_exp_seq) {
            ctx->exp_seen_for_shot = true;
            ctx->exp_seen_ms = now_ms;
            char logb[96];
            snprintf(logb, sizeof(logb), "[fb] arm: exposure accepted +%llums (e=%u->%u)",
                     (unsigned long long)elapsed, (unsigned)ctx->base_exp_seq, (unsigned)cur_e);
            fb_log(ctx, logb);
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_REL, now_ms);
        } else if (elapsed >= ZVP_FB_SHUTTER_ARM_TIMEOUT_MS) {
            char logb[96];
            snprintf(logb, sizeof(logb), "[fb] arm: no exposure in %llums, force release (e=%u)",
                     (unsigned long long)elapsed, (unsigned)cur_e);
            fb_log(ctx, logb);
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_REL, now_ms);
        }
        break;
    }

    case ZVP_FB_STATE_SHOOT_REL:
        if (elapsed >= ZVP_FB_S2_HOLD_MS) {
            (void)ctx->ops.trigger_shutter(ctx->cfg.shutter_mode, false, false, true);
            ctx->shutter_keys_held = false;
            fb_enter_state(ctx, ZVP_FB_STATE_WAIT_CAPTURE, now_ms);
            fb_set_status(ctx, "waiting write...");
        }
        break;

    case ZVP_FB_STATE_WAIT_CAPTURE: {
        uint32_t cur_w = ctx->ops.get_write_still_seq ? ctx->ops.get_write_still_seq() : 0u;
        uint32_t cur_e = ctx->ops.get_exposure_seq    ? ctx->ops.get_exposure_seq()    : 0u;
        if (!ctx->exp_seen_for_shot && cur_e != ctx->base_exp_seq) {
            ctx->exp_seen_for_shot = true;
            ctx->exp_seen_ms = now_ms;
        }
        bool write_done = (cur_w != ctx->base_write_seq);
        bool exp_fallback_done = ctx->exp_seen_for_shot &&
                                 ((now_ms - ctx->exp_seen_ms) >= ZVP_FB_EXP_FALLBACK_WAIT_MS);
        if (write_done || exp_fallback_done) {
            ctx->shots_done++;
            char logb[96];
            snprintf(logb, sizeof(logb), "[fb] shot %u/%u done (%s)",
                     (unsigned)ctx->shots_done, (unsigned)ctx->shots_planned,
                     write_done ? "write" : "exp_fallback");
            fb_log(ctx, logb);

            if (ctx->shots_planned == 0u || ctx->shots_done >= ctx->shots_planned) {
                fb_cleanup_hw(ctx);
                fb_enter_state(ctx, ZVP_FB_STATE_DONE, now_ms);
                snprintf(logb, sizeof(logb), "done %u/%u",
                         (unsigned)ctx->shots_done, (unsigned)ctx->cfg.shot_count);
                fb_set_status(ctx, logb);
            } else {
                /* 写卡完成后留 800ms 给相机收尾，再允许下一次对焦驱动 */
                ctx->next_step_after_ms = now_ms + 800u;
                ctx->auto_retry = 0u;   /* 每张独立计算重发次数 */
                ctx->auto_step_pending = false;
                uint8_t rep = 1u;
                zvp_fb_step_profile(ctx->cfg.step_size, NULL, &rep);
                if (ctx->auto_bracket) {
                    /* 0→+：单张按查表连发 rep 枪（总剩余 rep - 1） */
                    ctx->auto_repeat_left = (rep > 1u) ? (uint8_t)(rep - 1u) : 0u;
                    ctx->preset_target = ctx->auto_last_fd;
                    char pbuf[96];
                    snprintf(pbuf, sizeof(pbuf),
                             "[fb] auto next shot=%u cur=%d rep=%u",
                             (unsigned)(ctx->shots_done + 1u),
                             (int)ctx->auto_last_fd,
                             (unsigned)rep);
                    fb_log(ctx, pbuf);
                } else if (ctx->auto_three) {
                    /* 0→-→+：第 2 张往近走 K 发，第 3 张从近点往远走 2*K 发 */
                    if (ctx->shots_done == 1u) {
                        ctx->auto_repeat_left = (rep > 1u) ? (uint8_t)(rep - 1u) : 0u;
                    } else if (ctx->shots_done == 2u) {
                        ctx->auto_repeat_left = (uint8_t)(2u * rep - 1u);
                    }
                    char pbuf[80];
                    snprintf(pbuf, sizeof(pbuf), "[fb] auto three next shot=%u repeat_left=%u",
                             (unsigned)(ctx->shots_done + 1u),
                             (unsigned)ctx->auto_repeat_left);
                    fb_log(ctx, pbuf);
                } else if (ctx->preset_active && ctx->shots_done < ctx->preset_count) {
                    ctx->preset_target = ctx->preset_fd[ctx->shots_done];
                    ctx->preset_seek_start_ms = 0u;
                    char pbuf[80];
                    snprintf(pbuf, sizeof(pbuf), "[fb] preset next target=%d (shot %u)",
                             (int)ctx->preset_target, (unsigned)(ctx->shots_done + 1u));
                    fb_log(ctx, pbuf);
                }
                fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
            }
        } else if (elapsed >= ZVP_FB_CAPTURE_TIMEOUT_MS) {
            char logb[96];
            snprintf(logb, sizeof(logb), "[fb] wait capture timeout (w=%u->%u e=%u->%u seen=%d)",
                     (unsigned)ctx->base_write_seq, (unsigned)cur_w,
                     (unsigned)ctx->base_exp_seq, (unsigned)cur_e,
                     ctx->exp_seen_for_shot ? 1 : 0);
            fb_log(ctx, logb);
            (void)zvp_fb_stop(ctx, true, ZVP_FB_ERR_CAPTURE_TIMEOUT);
        }
        break;
    }

    case ZVP_FB_STATE_STEP_START:
        fb_handle_step_start(ctx, now_ms);
        break;

    case ZVP_FB_STATE_STEP_STOP_WAIT:
        /* 单发自停等待态：固定从上一次实际发送时刻等待 elapsed >= 280ms，绝不追帧压缩间隔，
         * 也不下发 spd=0 假停止指令。 */
        if (elapsed >= ctx->step_pulse_ms) {
            ctx->drive_active = false;
            zvp_fb_poll_lens(ctx, now_ms);
            {
                char logb[96];
                snprintf(logb, sizeof(logb),
                         "[fb] after step_wait dir=%d planned=%u -> fmode=%d fdist=%d mfbar=%d",
                         (int)ctx->active_dir, (unsigned)ctx->shots_planned,
                         (int)ctx->lens.focus_mode, (int)ctx->lens.focus_dist,
                         (int)ctx->lens.mf_bar_val);
                fb_log(ctx, logb);
            }
            if (ctx->homing) {
                fb_log_focus_delta(ctx, now_ms, "homing");
                ctx->homing = false;
                fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
            } else if (ctx->auto_bracket || ctx->auto_three) {
                fb_log_focus_delta(ctx, now_ms, "step");
                /* 向远连发途中一旦已到无穷远 (65536000)，立刻截断剩余连发进入 SETTLE，
                 * 确保拍下无穷远这一张而非继续硬顶限位。 */
                if (ctx->active_dir == ZVP_FB_DIR_NEAR_TO_FAR &&
                    ctx->lens.focus_dist_valid &&
                    ctx->lens.focus_dist >= ZVP_FB_FD_FAR_END &&
                    ctx->auto_repeat_left > 0u) {
                    ctx->auto_repeat_left = 0u;
                    fb_log(ctx, "[fb] far end reached mid-burst -> truncate to SETTLE");
                }
                if (ctx->auto_repeat_left > 0u) {
                    ctx->auto_repeat_left--;
                    fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
                } else {
                    /* 单张全部子步完成后，必须走 SETTLE 等满 cfg.settle_ms 再读最终 fdist 并判限位 */
                    fb_enter_state(ctx, ZVP_FB_STATE_SETTLE, now_ms);
                    fb_set_status(ctx, "settling...");
                }
            } else if (ctx->preset_active) {
                int32_t cur = ctx->lens.focus_dist_valid ? ctx->lens.focus_dist : ctx->preset_target;
                int32_t tol1 = (int32_t)(ctx->preset_tol ? ctx->preset_tol : ZVP_FB_PRESET_TOL);
                bool reached = fb_i32abs(ctx->preset_target - cur) <= tol1;
                bool seek_timed_out = (ctx->preset_seek_start_ms != 0u) &&
                                      (now_ms >= ctx->preset_seek_start_ms) &&
                                      ((now_ms - ctx->preset_seek_start_ms) >= ZVP_FB_PRESET_SEEK_MAX_MS);
                if (!reached && !seek_timed_out) {
                    /* 离散逼近未到位：回 STEP_START 继续下一拍 280ms 步进 */
                    fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
                    break;
                }
                char logb[80];
                snprintf(logb, sizeof(logb), "[fb] preset seek done target=%d cur=%d (%s)",
                         (int)ctx->preset_target, (int)cur, reached ? "reached" : "timeout");
                fb_log(ctx, logb);
                ctx->preset_seek_start_ms = 0u;
                fb_log_focus_delta(ctx, now_ms, "preset");
                fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
            } else if (ctx->shots_planned == 0u) {
                /* 单步测试模式：等待完成后回 IDLE */
                fb_log_focus_delta(ctx, now_ms, "manual step");
                fb_enter_state(ctx, ZVP_FB_STATE_IDLE, now_ms);
                fb_set_status(ctx, "step ok");
            } else {
                fb_enter_state(ctx, ZVP_FB_STATE_SETTLE, now_ms);
                fb_set_status(ctx, "settling...");
            }
        }
        break;

    case ZVP_FB_STATE_SETTLE:
        if (elapsed >= ctx->cfg.settle_ms) {
            /* 消震结束后再读一次，用真正停稳后的 fdist 判限位 */
            zvp_fb_poll_lens(ctx, now_ms);
            fb_log_focus_delta(ctx, now_ms, "settle");
            if ((ctx->auto_bracket || ctx->auto_three) && ctx->auto_step_pending) {
                ctx->auto_step_pending = false;
                if (ctx->lens.focus_dist_valid) {
                    int32_t pre_fd = ctx->auto_last_fd;
                    int32_t cur_fd = ctx->lens.focus_dist;
                    int32_t delta_fd = cur_fd - pre_fd;
                    int spd = 0;
                    uint8_t rep = 1u;
                    zvp_fb_step_profile(ctx->cfg.step_size, &spd, &rep);
                    char sbuf[160];
                    snprintf(sbuf, sizeof(sbuf),
                             "[fb] drive result: pre=%d post=%d delta=%d fmode=%d spd=%d retry=%u stall=%u",
                             (int)pre_fd, (int)cur_fd, (int)delta_fd,
                             (int)ctx->lens.focus_mode, spd,
                             (unsigned)ctx->auto_retry, (unsigned)ctx->auto_stall);
                    fb_log(ctx, sbuf);

                    /* 1. 已在无穷远且向远无位移：立刻干净收尾 */
                    if (ctx->active_dir == ZVP_FB_DIR_NEAR_TO_FAR &&
                        pre_fd >= ZVP_FB_FD_FAR_END && cur_fd >= ZVP_FB_FD_FAR_END) {
                        fb_cleanup_hw(ctx);
                        ctx->hit_limit = true;
                        fb_enter_state(ctx, ZVP_FB_STATE_DONE, now_ms);
                        fb_set_status(ctx, "done (focus limit)");
                        fb_log(ctx, "[fb] already at infinity limit, finishing cleanly");
                        break;
                    }

                    /* 2. 无位移防误判与重发策略 */
                    if (delta_fd == 0) {
                        if (ctx->auto_stall < 0xFFu) {
                            ctx->auto_stall++;
                        }
                        if (spd >= 2) {
                            if (ctx->auto_stall < 2u && ctx->auto_retry < 1u) {
                                ctx->auto_retry++;
                                ctx->auto_repeat_left = 0u;
                                fb_log(ctx, "[fb] zero movement (spd>=2) -> retry drive once");
                                fb_enter_state(ctx, ZVP_FB_STATE_STEP_START, now_ms);
                                break;
                            }
                            fb_cleanup_hw(ctx);
                            ctx->hit_limit = true;
                            fb_enter_state(ctx, ZVP_FB_STATE_DONE, now_ms);
                            fb_set_status(ctx, "done (focus limit)");
                            fb_log(ctx, "[fb] focus stalled (spd>=2), finishing cleanly");
                            break;
                        } else {
                            /* spd == 0 微步可能小于近端 fdist 量化台阶：禁止重发，按累计微步脉冲数（16 枪）判限位 */
                            uint32_t eff_rep = (rep > 0u) ? (uint32_t)rep : 1u;
                            uint32_t stall_limit = (16u + eff_rep - 1u) / eff_rep;
                            if ((uint32_t)ctx->auto_stall >= stall_limit) {
                                fb_cleanup_hw(ctx);
                                ctx->hit_limit = true;
                                fb_enter_state(ctx, ZVP_FB_STATE_DONE, now_ms);
                                fb_set_status(ctx, "done (focus limit)");
                                char lbuf[96];
                                snprintf(lbuf, sizeof(lbuf),
                                         "[fb] focus stalled (spd=0 x%u, rep=%u), finishing cleanly",
                                         (unsigned)ctx->auto_stall, (unsigned)eff_rep);
                                fb_log(ctx, lbuf);
                                break;
                            }
                            ctx->auto_last_fd = cur_fd;
                        }
                    } else {
                        ctx->auto_stall = 0u;
                        ctx->auto_last_fd = cur_fd;
                    }
                }
            }
            fb_enter_state(ctx, ZVP_FB_STATE_SHOOT_S1, now_ms);
        }
        break;

    default:
        break;
    }
}

/* 追加一个预设点并打日志（不检查上限，调用方已保证） */
static void fb_preset_append(zvp_fb_ctx_t *ctx, int32_t dist)
{
    if (ctx->preset_count >= ZVP_FB_PRESET_MAX) {
        return;
    }
    ctx->preset_fd[ctx->preset_count++] = dist;
    char logb[96];
    snprintf(logb, sizeof(logb), "[fb] preset add #%u dist=%d",
             (unsigned)ctx->preset_count, (int)dist);
    fb_log(ctx, logb);
}

int zvp_fb_preset_request_add(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    if (ctx->preset_count >= ZVP_FB_PRESET_MAX) {
        fb_log(ctx, "[fb] preset add: list full");
        return 0;
    }
    (void)zvp_fb_poll_lens(ctx, now_ms);

    /* MF 模式：fdist 是真实对焦距离(mm，无穷远时为 65536000)，直接记录。
     * 注意 AF 模式下 65536000 是读不到的哨兵，故需下方切 MF 流程。 */
    if (ctx->lens.focus_mode_valid &&
        ctx->lens.focus_mode == ZVP_FB_FOCUS_MODE_MF &&
        ctx->lens.focus_dist_valid) {
        fb_preset_append(ctx, ctx->lens.focus_dist);
        return 1;
    }

    /* AF 模式：fdist 恒为哨兵不可用，临时切 MF，挂起等待读数有效 */
    if (!ctx->preset_add_pending) {
        ctx->preset_add_pending = true;
        ctx->preset_add_deadline_ms = now_ms + ZVP_FB_PRESET_ADD_TIMEOUT_MS;
        ctx->preset_add_switch_ms = now_ms;
        ctx->preset_add_orig_mode = ctx->lens.focus_mode_valid
                                        ? ctx->lens.focus_mode : ZVP_FB_FOCUS_MODE_AF;
        if (ctx->ops.set_focus_mode) {
            int rc = ctx->ops.set_focus_mode(ZVP_FB_FOCUS_MODE_MF);
            char logb[128];
            snprintf(logb, sizeof(logb),
                     "[fb] preset add: AF(fdist=%d) -> switch MF rc=%d, pending",
                     (int)ctx->lens.focus_dist, rc);
            fb_log(ctx, logb);
        } else {
            ctx->preset_add_pending = false;
            fb_log(ctx, "[fb] preset add: no set_focus_mode op");
            return -1;
        }
    }
    return 0;
}

int zvp_fb_preset_poll_pending(zvp_fb_ctx_t *ctx, uint64_t now_ms)
{
    if (!ctx || !ctx->preset_add_pending) {
        return 0;
    }
    /* 实测切 MF 后 +268ms 仍可能拿到旧哨兵 65536000，到 ~450ms 才刷新为真值。 */
    if ((uint32_t)(now_ms - ctx->preset_add_switch_ms) < ZVP_FB_POST_MF_WAIT_MS) {
        return 0;
    }
    (void)zvp_fb_poll_lens(ctx, now_ms);

    bool mf_ready = ctx->lens.focus_mode_valid &&
                    ctx->lens.focus_mode == ZVP_FB_FOCUS_MODE_MF &&
                    ctx->lens.focus_dist_valid;
    if (mf_ready) {
        fb_preset_append(ctx, ctx->lens.focus_dist);
        ctx->preset_add_pending = false;
        if (ctx->preset_add_orig_mode != ZVP_FB_FOCUS_MODE_MF && ctx->ops.set_focus_mode) {
            (void)ctx->ops.set_focus_mode(ctx->preset_add_orig_mode);
        }
        return 1;
    }
    if (now_ms >= ctx->preset_add_deadline_ms) {
        ctx->preset_add_pending = false;
        fb_log(ctx, "[fb] preset add: timeout waiting MF fdist");
        if (ctx->preset_add_orig_mode != ZVP_FB_FOCUS_MODE_MF && ctx->ops.set_focus_mode) {
            (void)ctx->ops.set_focus_mode(ctx->preset_add_orig_mode);
        }
        return -1;
    }
    return 0;
}

uint8_t zvp_fb_preset_undo(zvp_fb_ctx_t *ctx)
{
    if (!ctx) {
        return 0u;
    }
    if (ctx->preset_count > 0u) {
        ctx->preset_count--;
        char logb[64];
        snprintf(logb, sizeof(logb), "[fb] preset del -> %u left",
                 (unsigned)ctx->preset_count);
        fb_log(ctx, logb);
    }
    return ctx->preset_count;
}

void zvp_fb_preset_clear(zvp_fb_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    ctx->preset_count = 0u;
    ctx->preset_add_pending = false;
    fb_log(ctx, "[fb] preset cleared");
}

int zvp_fb_manual_step_once(zvp_fb_ctx_t *ctx, zvp_fb_dir_t dir, uint64_t now_ms)
{
    if (!ctx || !ctx->initialized || !ctx->ops.step_focus_start) {
        return -EINVAL;
    }
    if (zvp_fb_is_running(ctx)) {
        return -EBUSY;
    }
    zvp_fb_lens_info_t info;
    memset(&info, 0, sizeof(info));
    if (ctx->ops.read_lens_info && ctx->ops.read_lens_info(&info) == 0) {
        ctx->lens = info;
    }
    {
        char logb[112];
        snprintf(logb, sizeof(logb),
                 "[fb] manual step dir=%d step=%u method=%d elec=%d fmode=%d fdist=%d mfbar=%d",
                 (int)dir, (unsigned)ctx->cfg.step_size, (int)ctx->cfg.focus_method,
                 info.has_electronic_lens ? 1 : 0, (int)info.focus_mode,
                 (int)info.focus_dist, (int)info.mf_bar_val);
        fb_log(ctx, logb);
    }
    if (!info.has_electronic_lens) {
        fb_set_status(ctx, "no AF lens");
        return -ENODEV;
    }

    if (ctx->cfg.auto_switch_mf && ctx->ops.set_focus_mode &&
        info.focus_mode_valid && info.focus_mode != ZVP_FB_FOCUS_MODE_MF) {
        int rc = ctx->ops.set_focus_mode(ZVP_FB_FOCUS_MODE_MF);
        if (rc != 0) {
            ctx->last_diag_rc = (uint32_t)rc;
            fb_set_status(ctx, "MF switch fail");
            return rc;
        }
        /* 单步微调切入 MF 后停留在 MF，不置位 switched_to_mf 以便用户继续微调与确定起点 */
        ctx->shots_planned = 0u;
        ctx->switched_to_mf = false;
        ctx->manual_step_pending = true;
        ctx->manual_step_dir = dir;
        fb_enter_state(ctx, ZVP_FB_STATE_SWITCH_MF_WAIT, now_ms);
        fb_set_status(ctx, "switching to MF");
        fb_log(ctx, "[fb] manual step: switch MF sent");
        return 0;
    }

    ctx->manual_step_pending = false;
    return fb_begin_manual_step(ctx, dir, now_ms);
}
