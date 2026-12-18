#ifndef ZVP_SAFETY_SHUTTER_H
#define ZVP_SAFETY_SHUTTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ZV-E10 自定义安全快门 (Custom Safety Shutter) RAM-Only 控制器
 *
 * 覆盖两大场景：
 *   1. 拍照 A/P/Auto 档 - 智能焦距联动：
 *      - 有电子触点镜头：实时读取 ModelCamera 物理焦距 (0.1mm 精度)
 *      - 无电子触点手动镜头：自动回退用户设定的手动镜头焦距
 *      - 结合 APS-C 1.5x 等效开关与倍率系数 (0.25x..4.0x) 动态计算最低快门
 *   2. 拍照 A/P/Auto 档 - 精细自定义与多档快捷切换：
 *      - 绕过原厂菜单仅整档限制与 1/500s 上限，支持精细速度至 1/4000s
 *      - 4 档 preset 循环一键切换 (关闭 / 焦距联动 / 稳拍档 / 抓拍档)
 *      - Still Stub (0x6472B000) 依据固件 0x63e18dfc 逻辑判别拍摄/视频：仅在非视频路径
 *        (([EC_ctx,#0x2e0]-1) > 2u，即 mode==0 拍照或 mode==4 放行；1..3 为视频/S&Q 直接透传) 且 STILL_ACT 置位时生效
 * ========================================================================== */

#define ZVP_SAFETY_AVCAM_PA_BASE      0x035C6000u
#define ZVP_SAFETY_ORIL_MAGIC_0       0xEA00000Au
#define ZVP_SAFETY_ORIL_MAGIC_1       0x4C49524Fu /* "ORIL" */
#define ZVP_SAFETY_ORIL_VERSION       0x00000004u
#define ZVP_SAFETY_ORIL_DATA_VA       0x64560700u /* ZV-E10 2.02/2.03 av-cam.bin */
#define ZVP_SAFETY_ORIL_DATA_SZ       0x000D7A20u

/* 位于 av-cam.bin 尾部 1.67MiB 空闲区，避开 CRAW (0x6471AC00..0x6471FFFF) 与 Color LUT (0x64720000..0x64727FFF) */
#define ZVP_SAFETY_SHM_VMA            0x6472A000u /* Linux 只写 / CPU1 只读 */
#define ZVP_SAFETY_SHM_PA             0x0472A000u
#define ZVP_SAFETY_STILL_STAT_VMA     0x6472A020u /* CPU1 读改写(DCCMVAC) / Linux 只读 */
#define ZVP_SAFETY_STILL_STAT_PA      0x0472A020u
#define ZVP_SAFETY_CODE_VMA           0x6472B000u
#define ZVP_SAFETY_CODE_PA            0x0472B000u
#define ZVP_SAFETY_STILL_STUB_VMA     0x6472B000u

#define ZVP_SAFETY_SITE_STILL_BL_PA   0x03BC9572u /* bl #0x63bd3fdc -> bl #0x6472b000 */

/* 0x63BD3FDC 原生 DRAM 调试覆盖变量（纯数据 LDR 读取，彻底免疫 CPU1 I-Cache） */
#define ZVP_SAFETY_AE_OVR_MODE_EN_PA  0x04528D06u /* u8:  1=强制覆盖 AE_ctx+0x500 */
#define ZVP_SAFETY_AE_OVR_MODE_VAL_PA 0x04528D17u /* u8:  0=启用自定义/自动最低快门 */
#define ZVP_SAFETY_AE_OVR_DENOM_PA    0x04469B30u /* u32: 分母 (如 125 / 500 / 4000) */
#define ZVP_SAFETY_AE_OVR_NUMER_PA    0x044C6CCAu /* u16: 分子 (如 1) */
#define ZVP_SAFETY_AE_OUT_STAT_PA     0x041ED1ACu /* 0x63BD40CA 回读: +0=t_us(u32), +4=raw_tv(u16) */

#define ZVP_SAFETY_SHM_MAGIC          0x5A565353u /* "ZVSS" */
#define ZVP_SAFETY_FLAG_STILL_ACT     (1u << 1)

/* 严格 32 字节（单条 Cortex-A5 32B L1 D-Cache 缓存行，保证 RTOS DCIMVAC 原子可见） */
typedef struct zvp_safety_shm {
    uint32_t magic;       /* +0x00 */
    uint32_t flags;       /* +0x04: bit1=still_active */
    uint32_t reserved0;   /* +0x08: 保留对齐占位 */
    uint32_t still_tv;    /* +0x0C: Still Q8.8 APEX min Tv */
    uint32_t still_denom; /* +0x10: Still fraction denominator */
    uint32_t still_numer; /* +0x14: Still fraction numerator */
    uint32_t seq;         /* +0x18: monotonically incremented by Linux side */
    uint32_t reserved1;   /* +0x1C */
} zvp_safety_shm_t;

/* 独立 32B 只读遥测行：Still Stub (0x6472A020) */
typedef struct zvp_safety_still_stat {
    uint32_t still_hits;   /* +0x00: Still Stub 执行计数 */
    uint16_t last_orig_tv; /* +0x04: 原厂 0x63BD3FDD 写入的 EC_ctx+0x50a */
    uint16_t last_out_tv;  /* +0x06: Stub 最终保留的 EC_ctx+0x50a */
    uint8_t  last_r0;      /* +0x08: (uint8)[EC_ctx+0x37c] (FW SET_STROBE_MODE，非 P/A/S/M) */
    uint8_t  last_r1;      /* +0x09: (uint8)[EC_ctx+0x744] (FW SET_SHUT_DRIVE_MODE，ZV-E10 P/A 常为 2) */
    uint8_t  last_mode;    /* +0x0A: (uint8)[EC_ctx+0x2e0] (Still=0/4, Movie/S&Q=1..3, 0x63e18dfc) */
    uint8_t  pad;          /* +0x0B */
    uint32_t reserved[5];  /* +0x0C..0x1F */
} zvp_safety_still_stat_t;

typedef enum zvp_safety_preset {
    ZVP_SAFETY_PRESET_OFF       = 0, /* 关闭（原厂安全快门） */
    ZVP_SAFETY_PRESET_AUTO_LENS = 1, /* 焦距联动（实时电子焦距 / 手动焦距 × 倍率） */
    ZVP_SAFETY_PRESET_STEADY    = 2, /* 静态防抖固定档（默认 1/125s，可精细微调） */
    ZVP_SAFETY_PRESET_ACTION    = 3, /* 高速抓拍固定档（默认 1/500s，可精细微调） */
    ZVP_SAFETY_PRESET_COUNT
} zvp_safety_preset_t;

typedef enum zvp_safety_hotkey {
    ZVP_SAFETY_HK_OFF       = 0, /* 仅菜单 / 变焦拨杆触发 */
    ZVP_SAFETY_HK_DEL_SHORT = 1, /* 拍摄态短按 DEL(垃圾桶) 键切换 */
    ZVP_SAFETY_HK_DEL_LONG  = 2, /* 拍摄态长按 DEL 键 (>=500ms) 切换 */
    ZVP_SAFETY_HK_FN_DBL    = 3, /* 拍摄态快速双击 FN 键切换 */
    ZVP_SAFETY_HK_COUNT
} zvp_safety_hotkey_t;

typedef struct zvp_safety_speed_item {
    uint16_t numer;
    uint32_t denom;
    const char *label;
} zvp_safety_speed_item_t;

typedef struct zvp_safety_platform_ops {
    int      (*phys_read)(uint32_t pa, void *out_buf, size_t len);
    int      (*phys_write)(uint32_t pa, const void *buf, size_t len);
    int      (*read_lens_focal)(uint32_t *out_focal_x10, bool *out_has_electronic);
    void     (*log_msg)(const char *msg);
} zvp_safety_platform_ops_t;

typedef struct zvp_safety_shutter_ctx {
    bool                       initialized;
    zvp_safety_platform_ops_t  ops;

    /* 用户持久化配置项 */
    zvp_safety_preset_t preset;          /* 0=关, 1=焦距联动, 2=防抖档, 3=抓拍档 */
    uint8_t             steady_speed_idx;/* 稳拍档快门索引 (默认 1/125s) */
    uint8_t             action_speed_idx;/* 抓拍档快门索引 (默认 1/500s) */
    uint8_t             manual_focal_idx;/* 手动镜头焦距表索引 (默认 50mm) */
    uint8_t             mult_idx;        /* 焦距倍率索引 (默认 1.0x) */
    bool                crop_15x;        /* APS-C 1.5x 等效焦距开关 (默认 true) */
    zvp_safety_hotkey_t hotkey;          /* 物理快捷按键绑定 */

    /* 运行时状态与计算结果 */
    bool     has_electronic_lens;
    uint32_t live_focal_x10;             /* 实时物理焦距 * 10 (例如 160 = 16.0mm, 0 = 无触点) */
    uint32_t eff_still_numer;
    uint32_t eff_still_denom;
    uint32_t eff_still_tv;

    /* 物理补丁状态 */
    bool     hooks_installed;
    uint32_t active_flags;
    uint32_t shm_seq;
    int      last_rc;
    char     status_msg[96];

    /* Stub 命中遥测缓存（仅首次非零或字段/flags 变化时打印日志） */
    bool     still_stat_seen;
    uint32_t last_still_hits;
    uint8_t  last_still_r0;
    uint8_t  last_still_r1;
    uint8_t  last_still_mode;
    uint16_t last_still_orig_tv;
    uint16_t last_still_out_tv;
    uint32_t last_still_log_flags;
} zvp_safety_shutter_ctx_t;

void zvp_safety_init(zvp_safety_shutter_ctx_t *ctx,
                     const zvp_safety_platform_ops_t *ops);

size_t zvp_safety_speed_count(void);
const zvp_safety_speed_item_t *zvp_safety_speed_at(size_t idx);
size_t zvp_safety_focal_count(void);
uint16_t zvp_safety_focal_at(size_t idx);
size_t zvp_safety_mult_count(void);
uint8_t zvp_safety_mult_x10_at(size_t idx);
uint16_t zvp_safety_mult_x100_at(size_t idx);
const char *zvp_safety_mult_label(size_t idx, int lang);

/* Q8.8 APEX Tv 计算与 av-cam 0x63B94564/0x63B9492C 对齐: 1s = 0x1000, [0x0B00, 0x2100] */
uint32_t zvp_safety_frac_to_tv(uint32_t numer, uint32_t denom);

/* 采样一次镜头焦距并重算目标 Tv */
void zvp_safety_recompute(zvp_safety_shutter_ctx_t *ctx);

/* 校验 ORIL v4 并下发 Stub / Hook / SHM 状态 */
int  zvp_safety_apply(zvp_safety_shutter_ctx_t *ctx);

/* 定时轮询：当电子镜头焦距变化时自动重算并更新 SHM（内部零开销，仅变化时写 SHM） */
bool zvp_safety_poll_lens(zvp_safety_shutter_ctx_t *ctx);

/* 一键循环切换拍照 preset（支持快捷键/拨杆/UI 调用） */
int  zvp_safety_cycle_preset(zvp_safety_shutter_ctx_t *ctx);

/* 关机或安全复位时完全卸载 BL 补丁与清空 SHM */
int  zvp_safety_shutdown(zvp_safety_shutter_ctx_t *ctx);

const char *zvp_safety_preset_label(zvp_safety_preset_t p, int lang);
const char *zvp_safety_hotkey_label(zvp_safety_hotkey_t hk, int lang);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_SAFETY_SHUTTER_H */
