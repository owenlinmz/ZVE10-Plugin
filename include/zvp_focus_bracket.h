#ifndef ZVP_FOCUS_BRACKET_H
#define ZVP_FOCUS_BRACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ZV-E10 对焦包围 (Focus Bracketing) 控制器与状态机
 *
 * 完整非阻塞工作流（运行于 UI 主线程 tick 节拍）：
 *   IDLE -> PRECHECK (检查电子镜头/回放态, 可选 AF->MF 切换)
 *        -> SHOOT_S1 -> SHOOT_S2 -> SHOOT_ARM_WAIT -> SHOOT_REL -> WAIT_CAPTURE
 *        -> (未拍满且未触限位) STEP_START -> STEP_STOP_WAIT(自然自停280ms, 不发假STOP)
 *        -> [多连发时回到 STEP_START] -> SETTLE(消震并读最终停稳fdist/判限位)
 *        -> 下一轮 SHOOT_S1 ...
 *        -> 结束/中止时自动恢复原对焦模式（不再下发 spd=0 假停止）
 * ========================================================================== */

#define ZVP_FB_SHOTS_MIN        2u
#define ZVP_FB_SHOTS_MAX        299u   /* 对齐 Sony 原厂拍摄张数上限 */
#define ZVP_FB_SHOTS_DEFAULT    10u

#define ZVP_FB_STEP_MIN         1u
#define ZVP_FB_STEP_MAX         10u
#define ZVP_FB_STEP_DEFAULT     5u

#define ZVP_FB_SETTLE_MIN_MS    100u
#define ZVP_FB_SETTLE_MAX_MS    2000u
#define ZVP_FB_SETTLE_DEFAULT   300u

/* 真机实测标定（2026-12-13，ZV-E10 + SELP1650）：
 *   FocusDrive(11, 25)（底层 0x4027）为「单次自停定步长」驱动，发一枪后在 195~238ms
 *   自动完成位移并刷新 fdist，等待 109ms 与等待 4000ms 光学位移完全一致。
 *   且 spd=0 并非停止刹车，而是最小速度微步（平均 Δ(1/d) ≈ 0.025 m^-1），发送所谓
 *   "STOP(spd=0)" 会额外再走一步！因此正常步进/单步/清理一律不再发送 spd=0。
 *   - spd=0 -> ~0.025 m^-1（近端量化微步）
 *   - spd=2 -> ~0.080 m^-1
 *   - spd=3 -> ~0.200 m^-1（SELP1650 全程 250mm→∞ 共 4.00 m^-1，约需 20 发）
 *   单发完成后必须保证至少 ZVP_FB_STEP_GAP_MS (280ms) 再发下一发（绝不追帧压缩），
 *   增量档位 1..10 通过单一真相 zvp_fb_step_profile() 映射为 (speed, repeats)。 */
#define ZVP_FB_STEP_GAP_MS      280u
#define ZVP_FB_DRIVE_PULSE_MIN_MS ZVP_FB_STEP_GAP_MS /* 兼容保留：单发等待基线 */
#define ZVP_FB_DRIVE_PULSE_MAX_MS (ZVP_FB_STEP_GAP_MS * 8u)

#define ZVP_FB_S1_HOLD_MS       80u
#define ZVP_FB_S2_HOLD_MS       80u
/* BT 遥控快门的"释放"必须晚于相机真正受理曝光，否则释放事件被丢弃、ModelStillRec
 * 停留在"遥控键未松开"状态，后续 startStillCaptureBT 会被静默忽略（实机：第 2 张起不出快门）。
 * ARM 等待以曝光序号变化为准，超时后仍强制释放，避免永久锁存。 */
#define ZVP_FB_SHUTTER_ARM_TIMEOUT_MS 1500u
#define ZVP_FB_POST_MF_WAIT_MS  450u   /* 实测切 MF 后 +268ms 仍读旧哨兵，+455ms 刷出真值 */
#define ZVP_FB_MF_WAIT_MAX_MS   1000u
#define ZVP_FB_CAPTURE_TIMEOUT_MS 8000u
#define ZVP_FB_PRESET_MAX       16u    /* 手动预设对焦点上限 */
#define ZVP_FB_PRESET_TOL       3u     /* 闭环到位容差（fdist 单位） */
#define ZVP_FB_PRESET_SEEK_MAX_MS 3000u /* 单个目标点的驱动上限 */
#define ZVP_FB_EXP_FALLBACK_WAIT_MS 3000u
#define ZVP_FB_PRESET_ADD_TIMEOUT_MS 1800u /* 记录请求切 MF 后等待读数有效的上限 */
/* fdist 实测物理语义（2026-12-13 真机 + 光学公式双重确认，ZV-E10 + SELP1650）：
 *   fdist 即对焦距离（单位：mm，正比，非反比）：
 *   - 250       = 最近端（SELP1650 官方最近对焦距离 0.25m = 250 mm）；
 *   - 65536000  = 无穷远 ∞（65536 × 1000 mm，且在 AF 模式下兼作读数无效哨兵）。
 *   由薄透镜公式 Δ(1/d) ∝ Δ马达位移，马达等步前进时 Δd ≈ d^2 * Δ(1/d)，故近端变化
 *   仅数 mm（313→320→327），远端剧烈跃变（2000→3550→6441→32000→65536000）。
 *   方向映射：dir_val=1 -> fdist 增大（NEAR_TO_FAR，往远）；
 *             dir_val=0 -> fdist 减小（FAR_TO_NEAR，往近）。 */
#define ZVP_FB_FD_NEAR_END  250        /* fdist 最小值 = 最近对焦距离 (mm) */
#define ZVP_FB_FD_FAR_END   65536000   /* fdist 最大值 = 无穷远 ∞（AF 下兼作无效哨兵） */

/* 对焦移动方向 */
typedef enum zvp_fb_dir {
    ZVP_FB_DIR_NEAR_TO_FAR = 0, /* 由近及远 (远端步进 / Far) */
    ZVP_FB_DIR_FAR_TO_NEAR = 1, /* 由远及近 (近端步进 / Near) */
    ZVP_FB_DIR_COUNT
} zvp_fb_dir_t;

/* Sony ModelCamera focusMode 枚举 (libObj 0x481374 / 0x521178 & 实机探测验证: 1=MF, 2=AF) */
#define ZVP_FB_FOCUS_MODE_MF 1
#define ZVP_FB_FOCUS_MODE_AF 2

/* 对焦包围顺序（对齐 Sony 原厂「对焦包围顺序」） */
typedef enum zvp_fb_order {
    ZVP_FB_ORDER_0_TO_PLUS   = 0, /* 0→+：当前对焦位置向无穷远推进 */
    ZVP_FB_ORDER_0_MINUS_PLUS = 1, /* 0→-→+：当前 / 前 / 后 三张 */
    ZVP_FB_ORDER_COUNT
} zvp_fb_order_t;

/* 底层对焦驱动策略 */
typedef enum zvp_fb_focus_method {
    ZVP_FB_METHOD_AUTO        = 0, /* 优先 FocusDrive 脉冲，或 StepFocus 探测自选 */
    ZVP_FB_METHOD_FOCUS_DRIVE = 1, /* viewManagerIf(11, 25) 速度脉冲驱动 */
    ZVP_FB_METHOD_STEP_FOCUS  = 2, /* viewManagerIf(17, 109) ActionExeStepFocus */
    ZVP_FB_METHOD_COUNT
} zvp_fb_focus_method_t;

/* 快门触发路径 */
typedef enum zvp_fb_shutter_mode {
    ZVP_FB_SHUTTER_INPUT_KEY  = 0, /* InputService::callback_convert / createEvent (备选) */
    ZVP_FB_SHUTTER_MODEL_EXEC = 1, /* viewManagerIf(still_rec_mid, 7/8, 0x262=4) BT Remote 遥控快门 (推荐) */
    ZVP_FB_SHUTTER_COUNT
} zvp_fb_shutter_mode_t;

/* 对焦包围运行状态机 */
typedef enum zvp_fb_state {
    ZVP_FB_STATE_IDLE = 0,       /* 待机就绪 */
    ZVP_FB_STATE_PRECHECK,       /* 检查镜头/对焦模式/回放状态 */
    ZVP_FB_STATE_SWITCH_MF_WAIT, /* 切入 MF 后等待稳定 */
    ZVP_FB_STATE_SHOOT_S1,       /* 按下 S1 (MF 下仅短暂预热) */
    ZVP_FB_STATE_SHOOT_S2,       /* 按下 S2 快门释放 */
    ZVP_FB_STATE_SHOOT_ARM_WAIT, /* 等待相机受理曝光（曝光序号变化）后再释放遥控快门 */
    ZVP_FB_STATE_SHOOT_REL,      /* 释放 S2/S1 */
    ZVP_FB_STATE_WAIT_CAPTURE,   /* 等待 WriteStill / 曝光完成 */
    ZVP_FB_STATE_STEP_START,     /* 发送对焦步进/启动驱动 */
    ZVP_FB_STATE_STEP_STOP_WAIT, /* FocusDrive 脉冲到期后停止马达 */
    ZVP_FB_STATE_SETTLE,         /* 马达消震延时，准备下一张 */
    ZVP_FB_STATE_DONE,           /* 本轮对焦包围正常完成 */
    ZVP_FB_STATE_ABORTED,        /* 用户手动取消中止 */
    ZVP_FB_STATE_ERROR           /* 硬件条件不足或执行失败 */
} zvp_fb_state_t;

/* 对焦包围错误原因 */
typedef enum zvp_fb_err {
    ZVP_FB_ERR_NONE = 0,
    ZVP_FB_ERR_NO_ELECTRONIC_LENS, /* 未检测到电子触点 AF 镜头 */
    ZVP_FB_ERR_IN_PLAYBACK,        /* 当前处于回放浏览界面 */
    ZVP_FB_ERR_FOCUS_CMD_FAILED,   /* 对焦驱动接口调用失败 */
    ZVP_FB_ERR_SHUTTER_FAILED,     /* 快门释放接口调用失败 */
    ZVP_FB_ERR_CAPTURE_TIMEOUT     /* 等待成片写卡完成超时 */
} zvp_fb_err_t;

/* 相机焦点与镜头实时探测状态 */
typedef struct zvp_fb_lens_info {
    bool     has_electronic_lens;
    bool     in_playback;
    uint32_t focal_x10;     /* 物理焦距 (0.1mm) */
    int32_t  focus_mode;    /* 原生 ModelCamera focusMode (1=MF, 2=AF) */
    int32_t  focus_dist;    /* getModelInfo(11, 4, key 266) 对焦距离原值 */
    int32_t  mf_bar_val;    /* getModelInfo(11, 172, key 895) MF 条刻度 (1..10) */
    bool     focus_mode_valid;
    bool     focus_dist_valid;
    bool     mf_bar_valid;
} zvp_fb_lens_info_t;

/* 持久配置参数 */
typedef struct zvp_fb_config {
    uint16_t              shot_count;     /* 计划拍摄张数 (2..299) */
    uint8_t               step_size;      /* 增量档位 (1..10)，越大对焦偏移越多 */
    zvp_fb_dir_t          direction;      /* 近->远 / 远->近 */
    zvp_fb_order_t        order;          /* 对焦包围顺序：0→+ / 0→-→+ */
    uint16_t              settle_ms;      /* 每步稳定延时 (ms) */
    zvp_fb_focus_method_t focus_method;   /* 驱动方法 */
    zvp_fb_shutter_mode_t shutter_mode;   /* 快门方式 */
    bool                  auto_switch_mf; /* 开始前自动切 MF 结束恢复 */
} zvp_fb_config_t;

/* 平台桥接操作接口 */
typedef struct zvp_fb_platform_ops {
    int  (*read_lens_info)(zvp_fb_lens_info_t *out_info);
    int  (*set_focus_mode)(int32_t mode);
    int  (*step_focus_start)(zvp_fb_focus_method_t method,
                             zvp_fb_dir_t dir,
                             uint8_t step_size,
                             bool *out_needs_stop_pulse,
                             bool *out_limit_reached,
                             uint32_t *out_diag_rc);
    int  (*step_focus_stop)(zvp_fb_dir_t dir);
    int  (*trigger_shutter)(zvp_fb_shutter_mode_t mode,
                            bool s1_down,
                            bool s2_down,
                            bool is_release_edge);
    uint32_t (*get_write_still_seq)(void);
    uint32_t (*get_exposure_seq)(void);
    void (*log_msg)(const char *msg);
} zvp_fb_platform_ops_t;

/* 运行时上下文 */
typedef struct zvp_fb_ctx {
    bool                 initialized;
    zvp_fb_platform_ops_t ops;
    zvp_fb_config_t      cfg;

    zvp_fb_state_t       state;
    zvp_fb_err_t         last_err;
    uint16_t             shots_done;
    uint16_t             shots_planned;
    bool                 hit_limit;
    bool                 switched_to_mf;
    int32_t              orig_focus_mode;
    bool                 manual_step_pending;
    zvp_fb_dir_t         manual_step_dir;
    bool                 drive_active;
    zvp_fb_dir_t         active_dir;
    bool                 shutter_keys_held;

    uint64_t             state_enter_ms;
    uint64_t             next_step_after_ms;  /* 写卡完成后允许下一次对焦驱动的时刻 */
    uint64_t             step_pulse_ms;
    uint32_t             base_write_seq;
    uint32_t             base_exp_seq;
    uint64_t             exp_seen_ms;
    bool                 exp_seen_for_shot;
    uint32_t             last_diag_rc;

    /* 步进前后对焦观测（fdist / MF 条），用于判定马达是否真的推动了对焦点 */
    int32_t              pre_step_fdist;
    int32_t              pre_step_mfbar;
    bool                 homing_pending;
    bool                 homing;
    /* 手动预设对焦点：非空时优先使用，按目标 fdist 闭环驱动，不做盲步进 */
    int32_t              preset_fd[ZVP_FB_PRESET_MAX];
    uint8_t              preset_count;
    bool                 preset_active;
    int32_t              preset_target;
    /* 原厂式自动包围：不预存全部目标（张数可达 299），按增量档位查表映射 (spd, repeat)
     * 逐张驱动：每步固定等满 ZVP_FB_STEP_GAP_MS (280ms) 自然自停，全部连发后再走
     * SETTLE 等满 cfg.settle_ms，取停稳后 fdist 判限位。 */
    bool                 auto_bracket;    /* 0→+ ：从当前焦点逐张向远推进 */
    bool                 auto_three;      /* 0→-→+ ：当前 / 近 / 远 三张 */
    uint32_t             auto_step_pulse_ms; /* 本档单张预计总驱动时长 (repeats * 280ms, 仅日志/显示) */
    uint8_t              auto_repeat_left;   /* 本张剩余待连发子步次数 */
    bool                 auto_step_pending;  /* 本张已下发驱动，待 SETTLE 结束后读最终 fdist 判限位 */
    int32_t              auto_last_fd;       /* 上一次停稳（整组连发前）的 fdist，用于停滞/限位检测 */
    uint8_t              auto_stall;         /* 连续几次整组步进后 fdist 不变 */
    uint8_t              auto_retry;         /* 本张已原地重发驱动的次数（仅 spd>=2 使用） */
    int32_t              auto_base_fd;       /* 起点 fdist（仅日志/显示） */
    int32_t              auto_step_fd;       /* 估算的 fdist 步长（仅日志/显示） */
    uint8_t              preset_tol;         /* 手动预设点模式的闭环容差 */
    uint64_t             preset_seek_start_ms; /* 手动预设点单次寻的起点时间（防无限离散步进） */
    bool                 pre_step_valid;
    bool                 pre_step_fdist_valid;
    bool                 pre_step_mfbar_valid;

    /* 记录对焦点请求挂起：AF 模式下 fdist 恒为哨兵不可用，需临时切 MF 读到
     * 真实镜片位置后再记录，记录完成切回原对焦模式，避免打断触屏对焦。 */
    bool                 preset_add_pending;
    uint64_t             preset_add_deadline_ms;
    uint64_t             preset_add_switch_ms;  /* 切 MF 的时刻，读数需等 ~300ms 才更新 */
    int32_t              preset_add_orig_mode;

    zvp_fb_lens_info_t   lens;
    uint64_t             last_lens_poll_ms;
    char                 status_msg[96];
} zvp_fb_ctx_t;

/* 初始化/重置/配置调节 */
void zvp_fb_default_config(zvp_fb_config_t *cfg);
void zvp_fb_init(zvp_fb_ctx_t *ctx, const zvp_fb_platform_ops_t *ops);
void zvp_fb_set_config(zvp_fb_ctx_t *ctx, const zvp_fb_config_t *cfg);

/* 控制指令 */
int  zvp_fb_start(zvp_fb_ctx_t *ctx, uint64_t now_ms);
int  zvp_fb_stop(zvp_fb_ctx_t *ctx, bool is_error, zvp_fb_err_t err_code);
void zvp_fb_ack_finished(zvp_fb_ctx_t *ctx);

/* 主循环定时推进（无阻塞）与镜头信息只读刷新 */
bool zvp_fb_is_running(const zvp_fb_ctx_t *ctx);
void zvp_fb_tick(zvp_fb_ctx_t *ctx, uint64_t now_ms);
bool zvp_fb_poll_lens(zvp_fb_ctx_t *ctx, uint64_t now_ms);

/* 纯单步测试辅助（供 UI“微调测试”/实机标定用） */
int  zvp_fb_manual_step_once(zvp_fb_ctx_t *ctx, zvp_fb_dir_t dir, uint64_t now_ms);

/* 手动预设对焦点：请求记录当前对焦位置。
 *   - 已处于 MF：直接记录，返回 1。
 *   - 处于 AF：fdist 不可用，临时切 MF 并挂起，返回 0；主循环调
 *     zvp_fb_preset_poll_pending() 在读数有效后完成记录并切回原模式。
 *   - 参数错误返回负 errno。 */
int  zvp_fb_preset_request_add(zvp_fb_ctx_t *ctx, uint64_t now_ms);
/* 主循环推进挂起的记录请求：完成返回 1，超时/失败返回 -1，仍在等待返回 0。 */
int  zvp_fb_preset_poll_pending(zvp_fb_ctx_t *ctx, uint64_t now_ms);
/* 撤销最后一个预设点，返回撤销后的点数。 */
uint8_t zvp_fb_preset_undo(zvp_fb_ctx_t *ctx);
/* 清空全部预设点。 */
void zvp_fb_preset_clear(zvp_fb_ctx_t *ctx);

/* 辅助格式化与单一真相查表 */
void     zvp_fb_step_profile(uint8_t step_size, int *out_speed, uint8_t *out_repeats);
uint32_t zvp_fb_calc_pulse_ms(uint8_t step_size);
const char *zvp_fb_state_name(zvp_fb_state_t st);
const char *zvp_fb_err_name(zvp_fb_err_t err);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_FOCUS_BRACKET_H */
