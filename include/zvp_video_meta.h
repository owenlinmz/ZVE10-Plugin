#ifndef ZVP_VIDEO_META_H
#define ZVP_VIDEO_META_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 录像元数据 sidecar：录像停止时在片段旁写一个 JSON 文件，
 * 记录 WB / PP 子项 / 插件状态等调色辅助字段，供 DaVinci Resolve 批处理读取。
 *
 * 设计约束：
 *  - 所有采集在 UI 主线程（模块 tick）完成，不新开线程、不在 Fsys hook 内做重活。
 *  - 片段名经 Fsys_Open hook 的 seqlock 单槽捕获（CLIP 目录下 MP4 片段）。
 *  - 开关状态存独立小文件，不引入 PREFS 版本链。
 *  - ISO/快门/光圈当前无稳定读取路径，字段保留键名并写 null。 */

#define ZVM_CFG_PATH            "/tmp/zvp_video_meta.cfg"
#define ZVM_DIR_A               "A:/PRIVATE/M4ROOT/CLIP"
#define ZVM_DIR_B               "B:/PRIVATE/M4ROOT/CLIP"
#define ZVM_NOTE_PATH_MAX       256u
#define ZVM_JSON_CAP            1024u

typedef enum zvp_video_meta_state {
    ZVM_IDLE = 0,        /* 未录像 / 等待下降沿 */
    ZVM_RECORDING,       /* 正在录像（上升沿已触发采样准备） */
    ZVM_WAIT_CLIP,       /* 录像已停止，等待 MP4 片段目录项落盘 */
    ZVM_WRITING          /* 已拿到片段名，正在写 sidecar */
} zvp_video_meta_state_t;

typedef struct zvp_clip_baseline {
    bool     initialized;
    uint32_t count;
    uint64_t bloom[64];      /* 4096-bit 双哈希集合，记录已知 .MP4 主干 */
    char     max_stem[64];   /* 已知最大片段主干 */
} zvp_clip_baseline_t;

typedef struct zvp_video_meta_ctx {
    bool    enabled;           /* 功能开关，默认 true，独立文件持久化 */
    bool    cfg_loaded;
    zvp_video_meta_state_t state;
    bool    prev_recording;    /* 上一 tick 的录像态，用于下降沿检测 */

    uint64_t last_poll_ms;     /* 节流：仅每 200ms 检查一次录制态 */
    uint64_t last_write_ms;    /* 上次写盘时间（日志/防抖） */
    uint32_t written_count;
    uint32_t failed_count;
    uint8_t  wait_tries;       /* ZVM_WAIT_CLIP 已重试次数 */

    zvp_clip_baseline_t baseline;

    /* 录像开始/结束瞬间采集的字段快照（停录后写成 JSON） */
    char    clip_stem[64];     /* 片段名主干，如 C0037 或 C9801Z01 */
    char    clip_dir[64];      /* 片段所在目录，如 A:/PRIVATE/M4ROOT/CLIP */
    int     pp_slot;
    bool    pp_valid;
    int     gamma_val;
    bool    gamma_valid;
    int     color_mode_val;
    bool    color_mode_valid;
    int     saturation_val;
    bool    saturation_valid;
    int     color_phase_val;
    bool    color_phase_valid;
    int     depth_vals[6];     /* RGBCMY: fid 367..372 */
    bool    depth_valid[6];
    int     wb_mode;
    int     wb_kelvin;
    int     wb_ab;
    int     wb_gm;
    bool    wb_valid;
    uint8_t hires_mode;        /* 插件采样档位 zvp_hires_mode_t */
    uint8_t active_look;       /* 当前 look 槽位 */
    uint8_t monitor_lut;       /* 监看 LUT 模式 */
} zvp_video_meta_ctx_t;

/* 模块生命周期 */
int  zvp_video_meta_init(zvp_video_meta_ctx_t *ctx);
void zvp_video_meta_shutdown(zvp_video_meta_ctx_t *ctx);

/* UI 开关：返回切换后的 enabled 值 */
bool zvp_video_meta_toggle(zvp_video_meta_ctx_t *ctx);
void zvp_video_meta_set_enabled(zvp_video_meta_ctx_t *ctx, bool enabled);

/* 模块 tick（UI 线程调用）：检测录像下降沿并写 sidecar。
 * out_toast 非空时，成功/失败会写入一条短提示文案。 */
bool zvp_video_meta_tick(zvp_video_meta_ctx_t *ctx, uint64_t now_ms,
                         char *out_toast, size_t toast_cap);

/* Fsys_Open hook 调用：零阻塞记录视频片段写路径（seqlock 单槽）。 */
void zvp_video_meta_note_mp4_write(const char *path, int mode);

/* 取走并记录最近捕获的片段主干；无捕获返回 false。 */
bool zvp_video_meta_take_clip_stem(char *out_stem, size_t cap);

/* 宿主测试辅助：JSON 序列化（纯逻辑，不依赖原厂接口）。 */
size_t zvp_video_meta_build_json(const zvp_video_meta_ctx_t *ctx,
                                 char *out_buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_VIDEO_META_H */
