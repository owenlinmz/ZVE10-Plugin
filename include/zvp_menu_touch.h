#ifndef ZVP_MENU_TOUCH_H
#define ZVP_MENU_TOUCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Sony ZV-E10 原厂菜单 (PAS_MenuListTab / PAS_MenuListPopup) & Fn 菜单全界面触控
 * 基于 bionz-x-research ZV-E10 (FW 2.02/2.03) 实证偏移 + LD_PRELOAD 动态基址集成
 *
 * MTF2-derived portions (from https://github.com/ivica00/bionz-x-research):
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
 * ========================================================================== */

#define ZVP_MTF_ACT_NONE         0u
#define ZVP_MTF_ACT_TAB          1u
#define ZVP_MTF_ACT_PAGE         2u
#define ZVP_MTF_ACT_ROW_SELECT   3u
#define ZVP_MTF_ACT_ROW_ENTER    4u
#define ZVP_MTF_ACT_SWIPE_PAGE   5u
#define ZVP_MTF_ACT_POPUP_SELECT 6u
#define ZVP_MTF_ACT_POPUP_SCROLL 7u
#define ZVP_MTF_ACT_POPUP_CANCEL 8u
#define ZVP_MTF_ACT_FN_SELECT    10u
#define ZVP_MTF_ACT_FN_ENTER     11u
#define ZVP_MTF_ACT_FN_CANCEL    12u
#define ZVP_MTF_ACT_PB_NEXT      20u
#define ZVP_MTF_ACT_PB_PREV      21u
#define ZVP_MTF_ACT_PB_ZOOM_IN   22u
#define ZVP_MTF_ACT_PB_ZOOM_OUT  23u
#define ZVP_MTF_ACT_PB_PAN       24u

typedef enum {
    ZVP_MTF_GESTURE_TAP = 0,
    ZVP_MTF_GESTURE_SWIPE_LEFT = 1,
    ZVP_MTF_GESTURE_SWIPE_RIGHT = 2,
    ZVP_MTF_GESTURE_SWIPE_UP = 3,
    ZVP_MTF_GESTURE_SWIPE_DOWN = 4
} zvp_mtf_gesture_t;

typedef struct zvp_menu_touch_ops {
    uintptr_t (*find_module_base)(const char *soname);
    int       (*read_mem)(uintptr_t addr, void *out_buf, size_t len);
    int       (*write_mem)(uintptr_t addr, const void *buf, size_t len);
    bool      (*should_handle_fn)(void);
} zvp_menu_touch_ops_t;

typedef struct zvp_menu_touch_stats {
    bool     hooks_installed;
    bool     enabled;
    uint32_t last_action;
    uint32_t last_err;
    uint32_t events_handled;
    uintptr_t libobj_base;
    uintptr_t view2_base;
    uintptr_t view4_base;
    uintptr_t caution_base;
} zvp_menu_touch_stats_t;

/* 纯逻辑辅助接口（宿主+真机通用，供单元测试直接覆盖） */
int zvp_menu_touch_fn_tile_index(int16_t x, int16_t y);
zvp_mtf_gesture_t zvp_menu_touch_classify_main_swipe(int dx, int dy, bool has_press);
zvp_mtf_gesture_t zvp_menu_touch_classify_popup_swipe(int dx, int dy, bool has_press);
int zvp_menu_touch_fn_ring_steps(uint32_t cur_idx, uint32_t target_idx, int *out_dir_action);
zvp_mtf_gesture_t zvp_menu_touch_classify_pb_swipe(int dx, int dy, int max_travel, bool has_press);
bool zvp_menu_touch_is_double_tap(uint32_t dt_ms,
                                  int16_t cur_x, int16_t cur_y,
                                  int16_t prev_x, int16_t prev_y,
                                  bool prev_valid, int max_travel);
int zvp_menu_touch_zoom_pan_step(int *accum_dx, int *accum_dy, int step_px);
int zvp_menu_touch_visible_rows(int total_rows);
int zvp_menu_touch_pb_swipe_action(zvp_mtf_gesture_t swipe);
bool zvp_menu_touch_is_fn_grid_state(uint32_t fn_state);

/* 图层栈角色（纯逻辑，供 is_single_pb_preview 与单元测试共用） */
typedef enum {
    ZVP_MTF_LAYER_SKIP   = 0,  /* 空槽位，或视图已关闭但槽位仍残留：不构成遮挡 */
    ZVP_MTF_LAYER_TARGET = 1,  /* 目标视图本身（单张回放预览） */
    ZVP_MTF_LAYER_ACTIVE = 2   /* 其它活跃视图：构成遮挡，必须隐藏对焦框 */
} zvp_mtf_layer_role_t;

/* 纯逻辑：判定图层栈的「最顶层活跃视图」是不是目标视图。
 *
 * roles 与 ViewManager 的 layers_arr 同序（索引 0 = 最底层，count-1 = 最顶层）。
 * 自顶向下扫描，跳过 SKIP（空槽位 / 已关闭的残留层），返回第一个
 * TARGET 或 ACTIVE；整栈没有活跃层时返回 SKIP。
 *
 * 这条规则解决的是：ViewDeleteThis4Single / ViewCaution / SetMenu 关闭后，
 * 其图层槽位仍留在 layers_arr 高层但 `[view+4] == 0`（非激活），旧实现遇到
 * 第一个非空 wrap 就直接判否，导致删图后对焦框永久消失、必须退出重进回放。 */
zvp_mtf_layer_role_t zvp_mtf_resolve_top_layer(const uint8_t *roles, int count);

/* get_topmost_pb_view() 找不到 ViewSinglePb 的原因 */
typedef enum {
    ZVP_MTF_PB_MISS_NONE     = 0,
    ZVP_MTF_PB_MISS_BADVM    = 1,  /* ViewManager / entries / layers_arr 结构异常 */
    ZVP_MTF_PB_MISS_SETMENU  = 2,  /* 被活跃的 PAS_SetMenu 挡下 */
    ZVP_MTF_PB_MISS_ZOOM     = 3,  /* 被活跃的 ViewZoomPb 挡下 */
    ZVP_MTF_PB_MISS_NOTFOUND = 4   /* 扫完 layers_arr 都没命中 ViewSinglePb */
} zvp_mtf_pb_miss_t;

/* 原厂 CmnForUseMultipleViewStatus::getCurrentViewPbBase() 的单张回放取值 */
#define ZVP_MTF_PB_BASE_SINGLE 16

/* 纯逻辑：回放单图预览是否可见（= 是否允许画对焦框）。
 *
 * layered         : ViewSinglePb 出现在 layers_arr 的某一层上
 * topmost_is_pb   : 若在栈上，它是否就是最顶层活跃视图
 * miss            : 不在栈上时的原因码
 * pb_base         : 原厂 getCurrentViewPbBase()，-1 表示符号未解析
 * menu_open       : 原厂 getMenuExistenceStatus()
 * caution_open    : 原厂 getCautionModeStatus()（删除确认框等）
 * playback_open   : 原厂 WrapperSettingUtil::isPlaybackOpen()
 *
 * 两条分支：
 *   A. 视图在栈上 → 只认「最顶层活跃视图就是它」（放大/九宫格/菜单/确认框压
 *      在上面时自然为假）；
 *   B. 视图不在栈上 → 删图后相机会把 ViewSinglePb 重新挂进容器视图
 *      （实测 layer cur_idx 变 -1、上层指向容器），此时它仍可见，
 *      必须回退到原厂状态判据，否则就是「删完图必须退出重进回放」。
 *      回退要求：原因就是 NOTFOUND、正在回放、菜单与确认框都关、pb_base==0x10。
 *      符号未解析（-1）或取值不符一律 Fail-Closed 隐藏。 */
bool zvp_mtf_pb_preview_visible(bool layered, bool topmost_is_pb,
                                zvp_mtf_pb_miss_t miss, int pb_base,
                                bool menu_open, bool caution_open, bool playback_open);

/* 真机运行期管理接口（在宿主测试中为空桩） */
int  zvp_menu_touch_init(const zvp_menu_touch_ops_t *ops);
void zvp_menu_touch_set_enabled(bool enabled);
bool zvp_menu_touch_is_enabled(void);
void zvp_menu_touch_uninstall(void);
void zvp_menu_touch_get_stats(zvp_menu_touch_stats_t *out_stats);
void zvp_menu_touch_cache_bases(uintptr_t (*find_module_base)(const char *soname));
bool zvp_menu_touch_is_fn_open_fast(void);

/* 真机运行期只读查询：当前是否处于「单张照片回放预览」。
 *
 * 判据 A（视图还在图层栈上，正常态）：
 *   1. ViewSinglePb 必须命中，且命中位置就是最顶层「活跃」图层；
 *   2. 其上方不得有活跃的 ViewZoomPb（放大）、PAS_SetMenu（原生菜单）
 *      或任何其它活跃视图（九宫格索引、删除确认框等）；
 *   3. 其上方允许存在已关闭但槽位残留的图层（`[view+4] == 0` 且内层同样
 *      非激活）——删图确认框关闭后正是这种残留，必须跳过而不是判否。
 *
 * 判据 B（视图被重新挂载，删图后的真实态）：
 *   删除一张照片后相机把 ViewSinglePb 塞进上层容器视图，自己不再独占图层
 *   （实测 layer cur_idx 变 -1，视图虚表不变、`[view+4]` 由 1 变 5），
 *   此时判据 A 永远不成立。回退到原厂状态判据，四者同时满足才算可见：
 *     · miss == NOTFOUND（不是被放大/原生菜单明确挡下）
 *     · isPlaybackOpen() 为真
 *     · getMenuExistenceStatus() == 0 且 getCautionModeStatus() == 0
 *     · getCurrentViewPbBase() == 0x10（单张回放）
 *   并且要求视图对象仍然存活（entries/stack 里能按虚表找到它）。
 *
 * 满足任一判据返回 true；网格/索引视图、放大、菜单、以及 ViewManager
 * 结构异常时一律返回 false（Fail-Closed，宁可不画框也不画错位置）。
 * 原厂符号解析不到（返回 -1）时判据 B 同样为假。
 *
 * 该函数不依赖原厂菜单触控是否启用——只要 zvp_menu_touch_cache_bases()
 * 缓存过 viewUnified2.so 与 libObj.so 基址即可调用。
 * 宿主测试构建下恒为 false。 */
bool zvp_menu_touch_is_single_pb_preview(void);

#ifdef __cplusplus
}
#endif

#endif /* ZVP_MENU_TOUCH_H */
