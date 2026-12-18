#ifndef ZVP_FILM_BRACKET_H
#define ZVP_FILM_BRACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ZV-E10 富士式胶片模拟包围 (Film Simulation Bracketing)
 *
 * 纯逻辑非阻塞状态机（运行于 UI 主线程 33ms tick）：
 *   IDLE -> ARMED（内存临时切槽 A，等待物理快门首张）
 *        -> [先见 exposure_seq] WAIT_FIRST_WRITE（等 write_still_seq 落盘再切槽）
 *        -> SWITCH_WAIT（apply_temp_slot(B/C)，等待 live_hits 推进 ≥2 帧或 120ms 兜底）
 *        -> SHOOT_PRESS -> SHOOT_WAIT_EXP -> SHOOT_RELEASE -> WAIT_WRITE
 *        -> [有槽位 C 再循环一次] -> REARM_WAIT（切回槽位 A，稳定后刷新基线）
 *        -> ARMED（等待下一次物理快门，可无限循环）
 *
 * 安全退出（菜单/回放/录像/超时/用户退出）：
 *   立即释放 BT 快门（若已按下）、复位 IDLE、恢复进入武装前的 saved_sel。
 * ========================================================================== */

#define ZVP_FBRK_SLOT_NONE            (-1)  /* 仅槽位 C 允许：2 张包围模式 */

#define ZVP_FBRK_SETTLE_FRAMES        2u    /* 滤镜生效所需 live_hits 最少推进帧数 */
#define ZVP_FBRK_SWITCH_TIMEOUT_MS    120u  /* 等待 live_hits 推进的兜底超时 */
#define ZVP_FBRK_EXP_TIMEOUT_MS       1500u /* BT 快门曝光受理超时（复用对焦包围同款时序） */
#define ZVP_FBRK_WRITE_TIMEOUT_MS     8000u /* 单张写卡落盘超时 */
#define ZVP_FBRK_S2_HOLD_MS           80u   /* BT 快门按下到释放最小保持时间 */

typedef enum zvp_fbrk_state {
    ZVP_FBRK_IDLE = 0,
    ZVP_FBRK_ARMED,           /* 等待物理快门触发首张（监测 write_still_seq / exposure_seq） */
    ZVP_FBRK_WAIT_FIRST_WRITE,/* 已捕获 exposure_seq 递增，等待 write_still_seq 落盘后再切槽 */
    ZVP_FBRK_SWITCH_WAIT,     /* 已切槽，等待 live_hits 推进 ≥2 帧或超时兜底 */
    ZVP_FBRK_SHOOT_PRESS,     /* 通过 BT 遥控快门桥接按下 S2 */
    ZVP_FBRK_SHOOT_WAIT_EXP,  /* 等待 exposure_seq 递增确认曝光受理 */
    ZVP_FBRK_SHOOT_RELEASE,   /* 保持期满后释放 BT 快门 */
    ZVP_FBRK_WAIT_WRITE,      /* 等待 write_still_seq 递增确认写卡完成 */
    ZVP_FBRK_REARM_WAIT       /* 全组完成：切回槽位 A，等待帧稳定后刷新基线 */
} zvp_fbrk_state_t;

typedef enum zvp_fbrk_err {
    ZVP_FBRK_ERR_NONE = 0,
    ZVP_FBRK_ERR_IN_PLAYBACK,
    ZVP_FBRK_ERR_RECORDING,
    ZVP_FBRK_ERR_FB_RUNNING,
    ZVP_FBRK_ERR_LUT_FAILED,
    ZVP_FBRK_ERR_SHUTTER_FAILED,
    ZVP_FBRK_ERR_EXP_TIMEOUT,
    ZVP_FBRK_ERR_WRITE_TIMEOUT,
    ZVP_FBRK_ERR_FIRST_WRITE_TIMEOUT,
    ZVP_FBRK_ERR_USER_CANCEL,
    ZVP_FBRK_ERR_MENU_OPEN,
    ZVP_FBRK_ERR_PLAYBACK_ENTER,
    ZVP_FBRK_ERR_RECORDING_START
} zvp_fbrk_err_t;

/* 轻量持久化配置（仅槽位选择，武装开关绝不跨开机持久化） */
typedef struct zvp_fbrk_config {
    int16_t slot_a; /* LUT 槽位：0 = 原厂 ST，1..num_slots-1 = 滤镜 */
    int16_t slot_b;
    int16_t slot_c; /* >=0 为第 3 张；ZVP_FBRK_SLOT_NONE(-1) 表示 2 张模式 */
} zvp_fbrk_config_t;

/* 平台回调（宿主单测使用 mock，ARM 端由 zvp_native_bridge.c 注入） */
typedef struct zvp_fbrk_platform_ops {
    int  (*apply_temp_slot)(int sel);
    int  (*restore_active_slot)(void);
    int  (*get_active_sel)(void);
    int  (*trigger_shutter)(bool s1_down, bool s2_down, bool is_release_edge);
    uint32_t (*get_write_still_seq)(void);
    uint32_t (*get_exposure_seq)(void);
    uint32_t (*get_live_hits)(void);
    bool (*is_playback_open)(void);
    bool (*is_movie_recording)(void);
    bool (*is_focus_bracket_running)(void);
    void (*log_msg)(const char *msg);
} zvp_fbrk_platform_ops_t;

typedef struct zvp_fbrk_ctx {
    bool initialized;
    zvp_fbrk_platform_ops_t ops;
    zvp_fbrk_config_t cfg;

    zvp_fbrk_state_t state;
    zvp_fbrk_err_t   last_err;

    int      saved_sel;          /* 进入武装前的原始 active_sel */
    bool     temp_slot_active;   /* 当前是否处于临时切槽态 */
    uint8_t  cur_slot_idx;       /* 0=A, 1=B, 2=C */
    uint8_t  shots_total;        /* 2 或 3 */
    uint8_t  progress;           /* 0..shots_total：本组已完成张数 */
    bool     shutter_pressed;    /* BT 遥控快门是否仍处于按下态 */

    uint64_t state_enter_ms;
    uint32_t base_write_seq;
    uint32_t base_exp_seq;
    uint32_t live_hits_base;
    uint32_t last_live_hits;

    char     status_msg[96];
} zvp_fbrk_ctx_t;

/* 初始化 / 配置 */
void zvp_fbrk_default_config(zvp_fbrk_config_t *cfg);
void zvp_fbrk_init(zvp_fbrk_ctx_t *ctx, const zvp_fbrk_platform_ops_t *ops);
void zvp_fbrk_set_config(zvp_fbrk_ctx_t *ctx, const zvp_fbrk_config_t *cfg);
/* 按当前滤镜包槽位总数归一化（A/B 钳位到 [0,num_slots)，C 越界则视为无） */
void zvp_fbrk_sanitize_config(zvp_fbrk_config_t *cfg, uint32_t num_slots);
/* 查询第 stage 段（0=A,1=B,2=C）对应的 LUT 槽位；无则返回 ZVP_FBRK_SLOT_NONE */
int  zvp_fbrk_slot_for_stage(const zvp_fbrk_ctx_t *ctx, uint8_t stage);

/* 控制 */
int  zvp_fbrk_arm(zvp_fbrk_ctx_t *ctx, uint64_t now_ms);
int  zvp_fbrk_cancel(zvp_fbrk_ctx_t *ctx, zvp_fbrk_err_t err);
bool zvp_fbrk_is_active(const zvp_fbrk_ctx_t *ctx);
/* 主循环推进：返回 true 表示状态或进度发生变化（供 UI 刷新/浮窗同步） */
bool zvp_fbrk_tick(zvp_fbrk_ctx_t *ctx, uint64_t now_ms, bool menu_open);

const char *zvp_fbrk_state_name(zvp_fbrk_state_t st);
const char *zvp_fbrk_err_name(zvp_fbrk_err_t err);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_FILM_BRACKET_H */
