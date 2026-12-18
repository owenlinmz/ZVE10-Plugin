#ifndef ZVP_RAW14_PATCH_H
#define ZVP_RAW14_PATCH_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * RAW 位深运行期补丁（仅改 av-cam RAM，重启/关机即恢复原厂）
 *
 * 6 个用户开关：机械/静音快门 × 单拍/连拍/曝光包围，各自 12-bit 或 14-bit。
 * 仅当 ZVP_ENABLE_RAW14_PATCH 编译启用时生效；所有写操作都经过
 * ORIL v4 头指纹校验、原厂/已知补丁字节预检、写后回读与失败回滚。
 * ========================================================================== */

typedef struct zvp_raw14_config {
    uint8_t enabled;        /* 1 = 启用补丁, 0 = 关闭并恢复原厂 */
    uint8_t mech_single;    /* 1 = 14-bit, 0 = 12-bit */
    uint8_t mech_burst;
    uint8_t mech_bracket;
    uint8_t silent_single;
    uint8_t silent_burst;
    uint8_t silent_bracket;
} zvp_raw14_config_t;

/* 默认全 14-bit：延续 Issue #113 发布版行为，用户可在影像页逐项降回 12-bit */
void    zvp_raw14_patch_defaults(zvp_raw14_config_t *cfg);
/* 归一化非法值（非 0/1 一律视为 14-bit，避免旧配置把功能全部关掉） */
void    zvp_raw14_patch_sanitize(zvp_raw14_config_t *cfg);
/* 按当前配置重算并写入所有位点；返回是否全部成功 */
bool    zvp_raw14_patch_apply(const zvp_raw14_config_t *cfg);
/* 恢复全部原厂字节 */
bool    zvp_raw14_patch_restore(void);
bool    zvp_raw14_patch_is_applied(void);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_RAW14_PATCH_H */
