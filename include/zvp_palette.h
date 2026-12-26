#ifndef ZVP_PALETTE_H
#define ZVP_PALETTE_H

#include <stdbool.h>
#include <stdint.h>

#include "zvp_lut.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZVP_PALETTE_COORD_MIN (-90)
#define ZVP_PALETTE_COORD_MAX (90)
#define ZVP_PALETTE_LIVE_THROTTLE_MS (100u)

typedef enum zvp_palette_mode {
    ZVP_PALETTE_MODE_STYLE = 0, /* 调色盘：X=Color(冷暖浓郁), Y=Tone(通透深沉) */
    ZVP_PALETTE_MODE_WB    = 1  /* 白平衡：X=B-A(蓝琥珀), Y=M-G(洋红绿) */
} zvp_palette_mode_t;

typedef struct zvp_palette_ctx {
    bool enabled;                /* 设置页总开关：开启后取景左下角常驻悬浮窗 */
    zvp_palette_mode_t mode;     /* 当前悬浮窗激活子模式 */
    int16_t style_x10;           /* 调色盘 Color [-90..90] -> [-9.0..+9.0] */
    int16_t style_y10;           /* 调色盘 Tone  [-90..90] -> [-9.0..+9.0] */
    int16_t wb_x10;              /* 白平衡 B-A   [-90..90] -> [-9.0..+9.0] */
    int16_t wb_y10;              /* 白平衡 M-G   [-90..90] -> [-9.0..+9.0] */

    bool dirty;                  /* 坐标/模式状态与当前硬件生效态尚未同步 */
    bool force_sync;             /* 松手或按钮重置后请求在当前帧立即强制同步 ISP */
    bool dragging;               /* 用户正在触控拖动二维面板 */
    uint64_t last_apply_ms;      /* 上次成功热刷入内核的时间戳（ms） */
} zvp_palette_ctx_t;

void zvp_palette_init(zvp_palette_ctx_t *ctx);
int16_t zvp_palette_clamp_coord(int32_t v);

void zvp_palette_set_enabled(zvp_palette_ctx_t *ctx, bool enabled);
void zvp_palette_set_mode(zvp_palette_ctx_t *ctx, zvp_palette_mode_t mode);
void zvp_palette_toggle_mode(zvp_palette_ctx_t *ctx);

void zvp_palette_set_coords(zvp_palette_ctx_t *ctx,
                            zvp_palette_mode_t mode,
                            int16_t x10,
                            int16_t y10);
void zvp_palette_set_active_coords(zvp_palette_ctx_t *ctx, int16_t x10, int16_t y10);
void zvp_palette_get_active_coords(const zvp_palette_ctx_t *ctx,
                                   int16_t *out_x10,
                                   int16_t *out_y10);

void zvp_palette_reset_active(zvp_palette_ctx_t *ctx);
void zvp_palette_reset_all(zvp_palette_ctx_t *ctx);

bool zvp_palette_is_neutral(const zvp_palette_ctx_t *ctx);
bool zvp_palette_active_is_neutral(const zvp_palette_ctx_t *ctx);

void zvp_palette_mark_dirty(zvp_palette_ctx_t *ctx);
bool zvp_palette_needs_resync(const zvp_palette_ctx_t *ctx,
                              uint32_t active_sel,
                              uint32_t last_base_sel,
                              bool hook_installed,
                              bool pal_override_active,
                              bool force);
bool zvp_palette_should_apply_now(const zvp_palette_ctx_t *ctx,
                                  uint64_t now_ms,
                                  bool force);
void zvp_palette_mark_applied(zvp_palette_ctx_t *ctx, uint64_t now_ms);

/* 填充出厂原厂中性矩阵与 96 点 gamma（slot_idx=0, grid_enabled=0） */
void zvp_palette_fill_stock_packet(zvp_lut_slot_packet_t *out_pkt);

/* 将调色盘与白平衡偏移叠加到 base_pkt（NULL 表示出厂原厂基底），输出合成本地数据包 */
void zvp_palette_compose_packet(const zvp_palette_ctx_t *ctx,
                                const zvp_lut_slot_packet_t *base_pkt,
                                zvp_lut_slot_packet_t *out_pkt);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_PALETTE_H */
