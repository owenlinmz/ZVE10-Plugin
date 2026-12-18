#ifndef ZVP_OPENGATE_H
#define ZVP_OPENGATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ZV-E10 2.03 RAM-only Mode 10 全幅合并采样 (3×3 Binning) 控制器。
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
 * 保留经过真机与 Unicorn 仿真验证的 Mode 10 全幅 16:9 硬件合并采样管线：
 *   - 合并采样 16:9 低果冻 24p / 25p30p (ZVP_OPENGATE_MODE_BINNING_24P / 30P)：
 *     保持 ExlHelper 与 CamCore +0x2F0 为原厂 16:9，启用 SEL24/25/30 -> Mode 10 (1996×1332
 *     12-bit 3×3 真硬件合并) + CamCore 0x44 前段水平解裁切 (1600 -> 1996)，由前端居中裁出
 *     1996×1122 1.00x 全幅视角，显著减轻 4.9K/6K 超采果冻效应并保留完整 16:9 封装；
 *     24p 模式额外调 Mode 10 V=2425 (~23.98p)。
 *
 * 安全策略：
 *   - 每次写入前强校验 av-cam.bin ORIL v4 头与 .data VA/Size 指纹；
 *   - 写入前只读 preflight 全量核对，任何位点不符合 stock/patched 即 abort；
 *   - 写后立即回读校验；若中途出错自动回滚已写位点；
 *   - 关机/OFF/恢复出厂时全部 37 个位点恢复原厂指令、描述符与时序。
 */

#define ZVP_OPENGATE_AVCAM_PA_BASE   0x035C6000u
#define ZVP_OPENGATE_ORIL_MAGIC_0    0xEA00000Au
#define ZVP_OPENGATE_ORIL_MAGIC_1    0x4C49524Fu /* "ORIL" */
#define ZVP_OPENGATE_ORIL_VERSION    0x00000004u
#define ZVP_OPENGATE_ORIL_DATA_VA    0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ZVP_OPENGATE_ORIL_DATA_SZ    0x000D7A20u

#define ZVP_OPENGATE_SITE_COUNT      37u
#define ZVP_OPENGATE_MAX_SITE_BYTES  4u

typedef enum zvp_opengate_mode {
    ZVP_OPENGATE_MODE_OFF = 0,          /* 关闭 (原厂 16:9) */
    /* 保留 1..3 空槽以保持 zvp_prefs.bin 历史枚举值 0 / 4 / 5 布局兼容 */
    ZVP_OPENGATE_MODE_BINNING_24P = 4,  /* 16:9 合并采样 24p (Mode 10 + Uncrop + 16:9 + V=2425) */
    ZVP_OPENGATE_MODE_BINNING_30P = 5,  /* 16:9 合并采样 25/30p (Mode 10 + Uncrop + 16:9) */
    ZVP_OPENGATE_MODE_COUNT
} zvp_opengate_mode_t;

typedef enum zvp_opengate_group {
    ZVP_OPENGATE_GRP_MODE10 = 1,     /* Group B: SEL24/25/30 -> 0x44 (合并采样启用) */
    ZVP_OPENGATE_GRP_TIMING24P = 2,  /* Group C: Mode 10 V=2425 (合并采样 24p 启用) */
    ZVP_OPENGATE_GRP_UNCROP = 3      /* Group D: CamCore 0x44 前段水平解裁切 1600->1996 (保持高度<=1192避免S1/防抖重启) */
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
} zvp_opengate_platform_ops_t;

typedef struct zvp_opengate_ctx {
    bool initialized;
    zvp_opengate_mode_t mode;
    zvp_opengate_err_t  last_err;
    int32_t  last_err_site; /* 出错位点索引 (0..36), 无错为 -1 */
    uint32_t last_written;  /* 最近一次实际发生字节改写的位点数 */
    uint32_t apply_count;
    char     status_msg[96];
    zvp_opengate_platform_ops_t ops;
} zvp_opengate_ctx_t;

/**
 * @brief 获取 Mode 10 合并采样补丁位点只读表（供校验与宿主单元测试使用）。
 */
const zvp_opengate_site_t *zvp_opengate_get_sites(uint32_t *out_count);

/**
 * @brief 初始化 Mode 10 控制器上下文（默认 ZVP_OPENGATE_MODE_OFF，初始化阶段不改写 RAM）。
 */
void zvp_opengate_init(zvp_opengate_ctx_t *ctx, const zvp_opengate_platform_ops_t *ops);

/**
 * @brief 切换合并采样模式，执行 ORIL 指纹 + 全位点 preflight + 写回校验。
 * @return 0 成功；负值失败（此时 ctx->last_err / status_msg 含明确诊断信息）。
 */
int zvp_opengate_set_mode(zvp_opengate_ctx_t *ctx, zvp_opengate_mode_t mode);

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
    if (raw_mode == (uint8_t)ZVP_OPENGATE_MODE_BINNING_24P ||
        raw_mode == (uint8_t)ZVP_OPENGATE_MODE_BINNING_30P) {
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
