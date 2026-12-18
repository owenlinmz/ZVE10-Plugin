#ifndef ZVP_MODULE_H
#define ZVP_MODULE_H

#include "zvp_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 插件功能模块统一生命周期描述结构（全部挂载于 .rodata 只读静态注册表，零堆分配）
 */
typedef struct zvp_module {
    const char *name;
    int  (*init)(zvp_runtime_t *rt, uint32_t c1_code);
    int  (*boot_activate)(zvp_runtime_t *rt);
    bool (*tick)(zvp_runtime_t *rt,
                 uint64_t now_ms,
                 bool *out_need_ui_refresh,
                 bool *out_need_overlay_sync);
    bool (*needs_fast_tick)(const zvp_runtime_t *rt, uint64_t now_ms);
    void (*on_power_quiesce)(zvp_runtime_t *rt);
    void (*on_resume)(zvp_runtime_t *rt, const char *reason);
    int  (*reset_factory)(zvp_runtime_t *rt);
    void (*shutdown)(zvp_runtime_t *rt);
} zvp_module_t;

const zvp_module_t *const *zvp_modules_get(size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_MODULE_H */
