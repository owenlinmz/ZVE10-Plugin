#ifndef ZVP_OPENGATE_H
#define ZVP_OPENGATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ZV-E10 2.03 RAM-only Mode 10 3:2 OpenGate (全幅片门全开) 控制器。
 *
 * Portions derived from mods/open_gate/open_gate.c in https://github.com/ivica00/bionz-x-research:
 *
 * MIT License
 *
 * Copyright (c) 2026 ivica00
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * 经过 ZV-E10 2.03 实机硬件寄存器 + RTMD 元数据验证的 Mode 10 真 3:2 OpenGate 路线（路线 A）：
 *   - OpenGate 3:2 24p / 25·30p (ZVP_OPENGATE_MODE_OG32_24P / 30P)：
 *     1) SEL24/25/30 -> Mode 10 (0x44, 1996×1332 12-bit 3×3 硬件合并，果冻 11.45ms)；
 *     2) SyncRCCalc tbb[0] (0x0394DE4E: 0x130A -> 0x1304)：解除 16:9 纵向裁切 (y=309 -> y=0)，
 *        实测 RTMD 有效采集区 5983×3989 (精确 3:2)，不触碰 CamCore 0x44 Group D 彻底根除 #47 硬复位；
 *     3) VphCalcPanelAutoAspectBars (0x03DC9D64 / 0x03DC9D7E)：机背 LCD 取景自动 3:2 反挤压显示；
 *     4) config_start_param_avc HD rows 12/13/14 (+0x56..+0x58: 01 04 03 -> FF 1B 20)：
 *        H.264 SPS VUI 写入 Extended_SAR 27:32，搭配 libmpr.so +0x0085D39C (tkhd 1920×1280)
 *        实现码流层与容器层双一致 3:2 DAR，播放器与剪辑软件无需手动拉伸；
 *     5) 24p 模式额外调 Mode 10 V=2425 (~23.98p)。
 *
 * 安全策略：
 *   - 每次写入前强校验 av-cam.bin ORIL v4 头与 .data VA/Size 指纹；
 *   - 写入前只读 preflight 全量核对，任何位点不符合 stock/patched 即 abort；
 *   - 写后立即回读校验；若中途出错自动回滚已写位点；
 *   - libmpr.so tkhd 钩子严格校验 8 字节原厂序言，不匹配即跳过；
 *   - 关机/OFF/恢复出厂时全部 26 个位点与 libmpr.so 钩子完整恢复原厂字节。
 */

#define ZVP_OPENGATE_AVCAM_PA_BASE      0x035C6000u
#define ZVP_OPENGATE_ORIL_MAGIC_0       0xEA00000Au
#define ZVP_OPENGATE_ORIL_MAGIC_1       0x4C49524Fu /* "ORIL" */
#define ZVP_OPENGATE_ORIL_VERSION       0x00000004u
#define ZVP_OPENGATE_ORIL_DATA_VA       0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ZVP_OPENGATE_ORIL_DATA_SZ       0x000D7A20u

#define ZVP_OPENGATE_SITE_COUNT         26u
#define ZVP_OPENGATE_MAX_SITE_BYTES     4u

/* ZV-E10 2.03 libmpr.so :: mp4_tkhd_payload_serializer 偏移与 16.16 定点宽高常量 */
#define ZVP_OPENGATE_LIBMPR_TKHD_OFF    0x0085D39Cu
#define ZVP_OPENGATE_TKHD_DESC_W_OFF    0x5Cu
#define ZVP_OPENGATE_TKHD_DESC_H_OFF    0x60u
#define ZVP_OPENGATE_FP16_1920          0x07800000u
#define ZVP_OPENGATE_FP16_1080          0x04380000u
#define ZVP_OPENGATE_FP16_1280          0x05000000u

typedef enum zvp_opengate_mode {
    ZVP_OPENGATE_MODE_OFF = 0,          /* 关闭 (原厂 16:9) */
    /* 保留 1..3 空槽以保持 zvp_prefs.bin 历史枚举值 0 / 4 / 5 布局兼容 */
    ZVP_OPENGATE_MODE_OG32_24P = 4,     /* 3:2 OpenGate 24p (Mode 10 + SyncRCCalc 3:2 + LCD 反挤压 + V=2425) */
    ZVP_OPENGATE_MODE_OG32_30P = 5,     /* 3:2 OpenGate 25/30p (Mode 10 + SyncRCCalc 3:2 + LCD 反挤压) */
    ZVP_OPENGATE_MODE_COUNT = 6,
    /* 兼容旧符号别名 */
    ZVP_OPENGATE_MODE_BINNING_24P = ZVP_OPENGATE_MODE_OG32_24P,
    ZVP_OPENGATE_MODE_BINNING_30P = ZVP_OPENGATE_MODE_OG32_30P
} zvp_opengate_mode_t;

typedef enum zvp_opengate_group {
    ZVP_OPENGATE_GRP_MODE10    = 1, /* Group B: SEL24/25/30 -> 0x44 (13 位点) */
    ZVP_OPENGATE_GRP_TIMING24P = 2, /* Group C: Mode 10 V=2425 (4 位点，仅 24p 启用) */
    ZVP_OPENGATE_GRP_SYNCRC32  = 3, /* Group S: SyncRCCalc tbb[0] 16:9 -> 3:2 (1 位点，0x0394DE4E) */
    ZVP_OPENGATE_GRP_LCD_DESQ  = 4, /* Group L: VphCalcPanelAutoAspectBars LCD 3:2 反挤压 (2 位点) */
    ZVP_OPENGATE_GRP_SPS_SAR32 = 5  /* Group V: config_start_param_avc HD rows 12/13/14 SPS VUI SAR 27:32 (6 位点) */
} zvp_opengate_group_t;

typedef enum zvp_opengate_err {
    ZVP_OPENGATE_ERR_NONE = 0,
    ZVP_OPENGATE_ERR_NO_OPS = 1,
    ZVP_OPENGATE_ERR_ORIL_HDR = 2,
    ZVP_OPENGATE_ERR_PREFLIGHT = 3,
    ZVP_OPENGATE_ERR_WRITE_ROLLED = 4,
    ZVP_OPENGATE_ERR_ROLLBACK_FAIL = 5
} zvp_opengate_err_t;

typedef struct zvp_opengate_site {
    uint32_t pa;
    uint8_t  len;
    uint8_t  group; /* zvp_opengate_group_t */
    uint8_t  stock[ZVP_OPENGATE_MAX_SITE_BYTES];
    uint8_t  patched[ZVP_OPENGATE_MAX_SITE_BYTES];
} zvp_opengate_site_t;

typedef struct zvp_opengate_platform_ops {
    int (*phys_read)(uint32_t pa, void *out_buf, size_t len);
    int (*phys_write)(uint32_t pa, const void *in_buf, size_t len);
    /* 可选：用于 libmpr.so tkhd 3:2 DAR 钩子（为 NULL 时仅操作 av-cam.bin RAM 位点） */
    uintptr_t (*find_module_base)(const char *substr);
    int (*read_mem)(uintptr_t addr, void *out_buf, size_t len);
    int (*write_mem)(uintptr_t addr, const void *in_buf, size_t len);
    bool (*is_bypassed)(void);
    void (*log_msg)(const char *msg);
} zvp_opengate_platform_ops_t;

typedef struct zvp_opengate_ctx {
    bool initialized;
    zvp_opengate_mode_t mode;
    zvp_opengate_err_t  last_err;
    int32_t  last_err_site; /* 出错位点索引 (0..19), 无错为 -1 */
    uint32_t last_written;  /* 最近一次实际发生字节改写的位点数 */
    uint32_t apply_count;
    char     status_msg[96];
    uintptr_t libmpr_base;
    volatile bool     tkhd_hook_installed;
    volatile uint32_t tkhd_hook_hits;
    volatile uint32_t tkhd_hook_rewrites;
    volatile uint32_t tkhd_inflight;
    zvp_opengate_platform_ops_t ops;
} zvp_opengate_ctx_t;

/**
 * @brief 获取 Mode 10 3:2 OpenGate 补丁位点只读表（供校验与宿主单元测试使用）。
 */
const zvp_opengate_site_t *zvp_opengate_get_sites(uint32_t *out_count);

/**
 * @brief 初始化 Mode 10 3:2 OpenGate 控制器上下文（默认 OFF，不改写 av-cam RAM）。
 */
void zvp_opengate_init(zvp_opengate_ctx_t *ctx, const zvp_opengate_platform_ops_t *ops);

/**
 * @brief 切换 OpenGate 模式，执行 ORIL 指纹 + 全位点 preflight + 写回校验，并挂载 tkhd 3:2 DAR 钩子。
 * @return 0 成功；负值失败（此时 ctx->last_err / status_msg 含明确诊断信息）。
 */
int zvp_opengate_set_mode(zvp_opengate_ctx_t *ctx, zvp_opengate_mode_t mode);

/**
 * @brief 安装 / 卸载 libmpr.so mp4_tkhd_payload_serializer 3:2 DAR (1920×1280) 钩子。
 */
int zvp_opengate_ensure_tkhd_hook(zvp_opengate_ctx_t *ctx);
void zvp_opengate_uninstall_tkhd_hook(zvp_opengate_ctx_t *ctx);

/**
 * @brief 纯逻辑判定：当前 tkhd 描述符是否应由 1920×1080 改写为 1920×1280 (DAR 3:2)。
 */
bool zvp_opengate_should_rewrite_tkhd_dar(zvp_opengate_mode_t mode,
                                          uint8_t ver,
                                          uint32_t w_fp16,
                                          uint32_t h_fp16,
                                          bool bypassed);

#if defined(ZVP_HOST_TEST)
uint32_t zvp_opengate_hook_tkhd_ser(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                    uint8_t *desc, uint32_t a5, uint32_t a6);
void zvp_opengate_host_set_tkhd_cb(uint32_t (*cb)(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                                  uint8_t *desc, uint32_t a5, uint32_t a6),
                                   uint32_t **out_resume_slot);
#endif

/**
 * @brief 卸载/退出前还原为原厂位点字节。
 * @return 0 成功；负值表示写入恢复失败。
 */
int zvp_opengate_shutdown(zvp_opengate_ctx_t *ctx);

/**
 * @brief 清洗从 zvp_prefs.bin 读取的 opengate_mode，已废弃的 1/2/3 及越界值统一归零为 OFF。
 */
static inline zvp_opengate_mode_t zvp_opengate_sanitize_mode(uint8_t raw_mode)
{
    if (raw_mode == (uint8_t)ZVP_OPENGATE_MODE_OG32_24P ||
        raw_mode == (uint8_t)ZVP_OPENGATE_MODE_OG32_30P) {
        return (zvp_opengate_mode_t)raw_mode;
    }
    return ZVP_OPENGATE_MODE_OFF;
}

static inline bool zvp_opengate_is_enabled(const zvp_opengate_ctx_t *ctx)
{
    return ctx && ctx->mode != ZVP_OPENGATE_MODE_OFF;
}

#ifdef __cplusplus
}
#endif

#endif /* ZVP_OPENGATE_H */
