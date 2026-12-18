/*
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
 */

#if defined(__arm__) && !defined(ZVP_HOST_TEST)
#include <dlfcn.h>
__asm__(".symver dlsym, dlsym@GLIBC_2.4");
#endif

#include "zvp_menu_touch.h"
#include "zvp_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int iabs_val(int v)
{
    return (v < 0) ? -v : v;
}

int zvp_menu_touch_fn_tile_index(int16_t x, int16_t y)
{
    /* y < 260 属于上方实时取景区域，点击触发取消退出 Fn 菜单 */
    if (y < 260) {
        return -1;
    }
    int col;
    if (x < 110) {
        col = 0;
    } else if (x < 215) {
        col = 1;
    } else if (x < 320) {
        col = 2;
    } else if (x < 425) {
        col = 3;
    } else if (x < 530) {
        col = 4;
    } else {
        col = 5;
    }
    int row = (y >= 370) ? 1 : 0;
    int idx = row * 6 + col;
    if (idx < 0) idx = 0;
    if (idx > 11) idx = 11;
    return idx;
}

zvp_mtf_gesture_t zvp_menu_touch_classify_main_swipe(int dx, int dy, bool has_press)
{
    if (!has_press) {
        return ZVP_MTF_GESTURE_TAP;
    }
    if (iabs_val(dx) >= 48 && iabs_val(dx) > 2 * iabs_val(dy)) {
        return (dx < 0) ? ZVP_MTF_GESTURE_SWIPE_LEFT : ZVP_MTF_GESTURE_SWIPE_RIGHT;
    }
    return ZVP_MTF_GESTURE_TAP;
}

zvp_mtf_gesture_t zvp_menu_touch_classify_popup_swipe(int dx, int dy, bool has_press)
{
    if (!has_press) {
        return ZVP_MTF_GESTURE_TAP;
    }
    if (iabs_val(dy) >= 36 && iabs_val(dy) > iabs_val(dx)) {
        return (dy < 0) ? ZVP_MTF_GESTURE_SWIPE_UP : ZVP_MTF_GESTURE_SWIPE_DOWN;
    }
    return ZVP_MTF_GESTURE_TAP;
}

int zvp_menu_touch_fn_ring_steps(uint32_t cur_idx, uint32_t target_idx, int *out_dir_action)
{
    uint32_t c = (cur_idx <= 11u) ? cur_idx : 0u;
    uint32_t t = (target_idx <= 11u) ? target_idx : 0u;
    int diff = ((int)t - (int)c + 12) % 12;
    if (diff <= 6) {
        if (out_dir_action) *out_dir_action = 1; /* RIGHT (+1) */
        return diff;
    }
    if (out_dir_action) *out_dir_action = 0;     /* LEFT (-1) */
    return 12 - diff;
}

zvp_mtf_gesture_t zvp_menu_touch_classify_pb_swipe(int dx, int dy, int max_travel, bool has_press)
{
    (void)max_travel;
    return zvp_menu_touch_classify_main_swipe(dx, dy, has_press);
}

bool zvp_menu_touch_is_double_tap(uint32_t dt_ms,
                                  int16_t cur_x, int16_t cur_y,
                                  int16_t prev_x, int16_t prev_y,
                                  bool prev_valid, int max_travel)
{
    if (!prev_valid || max_travel > 20 || dt_ms == 0u || dt_ms > 380u) {
        return false;
    }
    return iabs_val((int)cur_x - (int)prev_x) <= 40 &&
           iabs_val((int)cur_y - (int)prev_y) <= 40;
}

int zvp_menu_touch_zoom_pan_step(int *accum_dx, int *accum_dy, int step_px)
{
    if (!accum_dx || !accum_dy || step_px <= 0) {
        return -1;
    }
    int ax = iabs_val(*accum_dx);
    int ay = iabs_val(*accum_dy);
    if (ax >= ay && ax >= step_px) {
        if (*accum_dx > 0) {
            *accum_dx -= step_px;
            return 2; /* LEFT: 手指右拖，视口左移 */
        }
        *accum_dx += step_px;
        return 3; /* RIGHT: 手指左拖，视口右移 */
    }
    if (ay >= step_px) {
        if (*accum_dy > 0) {
            *accum_dy -= step_px;
            return 0; /* UP: 手指下拖，视口上移 */
        }
        *accum_dy += step_px;
        return 1; /* DOWN: 手指上拖，视口下移 */
    }
    return -1;
}

int zvp_menu_touch_visible_rows(int total_rows)
{
    if (total_rows < 0 || total_rows > 16) {
        return -1;
    }
    return (total_rows > 6) ? 6 : total_rows;
}

int zvp_menu_touch_pb_swipe_action(zvp_mtf_gesture_t swipe)
{
    if (swipe == ZVP_MTF_GESTURE_SWIPE_LEFT) {
        return 14; /* ViewSinglePb::slot73 act 14 -> 0xd04 (+jump_count 下一张) */
    }
    if (swipe == ZVP_MTF_GESTURE_SWIPE_RIGHT) {
        return 12; /* ViewSinglePb::slot73 act 12 -> 0xd05 (-jump_count 上一张) */
    }
    return -1;
}

bool zvp_menu_touch_is_fn_grid_state(uint32_t fn_state)
{
    /* viewUnified4.so @ 0x22c56a / 0x231bf8 及 2.03 实机日志实证：
     * [view_fn+0x398] == 1 表示处于 2x6 快捷瓷砖主菜单；2/3 表示已进入某项二级子选择条或滑块。 */
    return fn_state == 1u;
}

zvp_mtf_layer_role_t zvp_mtf_resolve_top_layer(const uint8_t *roles, int count)
{
    if (!roles || count <= 0) {
        return ZVP_MTF_LAYER_SKIP;
    }
    /* 与 ViewManager 的 layers_arr 同序：索引 0 最底层，count-1 最顶层。
     * 自顶向下跳过「空槽位 / 已关闭的残留图层」，第一个 TARGET 或 ACTIVE
     * 即为结论——ACTIVE 说明有别的活跃视图压在上面（放大 / 九宫格 / 菜单 /
     * 删除确认框），必须隐藏；TARGET 说明目标视图就是最顶层活跃视图。 */
    for (int l = count - 1; l >= 0; --l) {
        uint8_t r = roles[l];
        if (r == (uint8_t)ZVP_MTF_LAYER_TARGET || r == (uint8_t)ZVP_MTF_LAYER_ACTIVE) {
            return (zvp_mtf_layer_role_t)r;
        }
    }
    return ZVP_MTF_LAYER_SKIP;
}

bool zvp_mtf_pb_preview_visible(bool layered, bool topmost_is_pb,
                                zvp_mtf_pb_miss_t miss, int pb_base,
                                bool menu_open, bool caution_open, bool playback_open)
{
    if (layered) {
        /* 视图还在图层栈上：只认「最顶层活跃视图就是它」。 */
        return topmost_is_pb;
    }
    /* 不在栈上但不是「扫完没找到」——说明是被活跃的放大 / 原生菜单挡下，
     * 属于正常的遮挡，直接隐藏。 */
    if (miss != ZVP_MTF_PB_MISS_NOTFOUND) {
        return false;
    }
    /* 删图后相机把 ViewSinglePb 重新挂进容器视图，自己不再单独占层。
     * 这时回退到原厂状态：必须在回放中、菜单与确认框都关闭、
     * 且 getCurrentViewPbBase() 明确报告「单张回放」。 */
    if (!playback_open || menu_open || caution_open) {
        return false;
    }
    return pb_base == ZVP_MTF_PB_BASE_SINGLE;
}

#if defined(__arm__) && !defined(ZVP_HOST_TEST)

#include <stdarg.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define MTF_DIAG_LOG_PATH      "/log/zvp_mtf.log"
/* 正常交互日志本就有 24 条上限，这里留的余量只服务于少量 vm_snap 快照
 * （每份约 50 行，每开机各 1 次）。 */
#define MTF_DIAG_LOG_MAX_LINES 300u

/* ============================================================================
 * Sony ZV-E10 FW 2.02 / 2.03 实证二进制偏移定义
 * 全部通过前导码比对 + 动态库基址解析后使用，失配即 Fail-Closed 拒装
 * ========================================================================== */

/* libObj.so */
#define MTF_OFF_HOOK_REL       0x00618000u
#define MTF_OFF_HOOK_PRS       0x0061810Cu
#define MTF_OFF_HOOK_MOV       0x006181C8u
#define MTF_OFF_SYSTEM_ADDR    0x0145CB1Cu
#define MTF_OFF_GET_POS        0x006172CDu
#define MTF_OFF_LOOKUP         0x005F05AFu
#define MTF_OFF_IS_HIT         0x00613335u
#define MTF_OFF_INHERITED      0x00613BD1u
#define MTF_OFF_CREATE_EVT     0x0012C651u
#define MTF_OFF_PUSH_EVT       0x0012C62Du
#define MTF_OFF_VIEW_MGR_PTR     0x014921D4u /* FW 2.03 pViewManager (.bss) */
#define MTF_OFF_VIEW_MGR_GOT     0x013DC76Cu /* FW 2.03 GOT slot pViewManager */
#define MTF_OFF_VIEW_MGR_PTR_202 0x0149221Cu /* FW 2.02 pViewManager (.bss) */
#define MTF_OFF_VIEW_MGR_GOT_202 0x013DC7B4u /* FW 2.02 GOT slot pViewManager */

/* viewUnified2.so */
#define MTF_OFF_VTV_PAS_TAB    0x00C09E28u
#define MTF_OFF_ENTER          0x0086292Du
#define MTF_OFF_POPUP_PREV     0x00861B4Fu
#define MTF_OFF_POPUP_NEXT     0x00861B79u
#define MTF_OFF_REFRESH        0x008629F9u
#define MTF_OFF_CLOSE_POPUP    0x008620E1u
#define MTF_OFF_VTV_SET_MENU   0x00BAABB0u
#define MTF_OFF_SLOT70_SM      0x002FCCC1u
#define MTF_OFF_ACTION_DISP    0x0030412Bu
#define MTF_OFF_SM_SET_SEL     0x0030002Du
#define MTF_OFF_SM_REFRESH     0x002F5999u
#define MTF_OFF_VIEW_DRAW      0x0018BED5u
#define MTF_OFF_FN_EXISTENCE   0x0059140Du
#define MTF_OFF_VTV_SINGLE_PB  0x00BA68A8u
#define MTF_OFF_PB_ACTION      0x00253F79u
#define MTF_OFF_VTV_ZOOM_PB    0x00C18CF0u
#define MTF_OFF_ZOOM_ACTION    0x008CAB71u

/* viewUnified4.so */
#define MTF_OFF_VTV_VIEW_FN    0x00317BD8u
#define MTF_OFF_VTV_VIEW_FN_S  0x00317D84u
#define MTF_OFF_FN_ACTION      0x0023249Fu /* +1 Thumb */
#define MTF_OFF_FN_SHOW_CURSOR 0x002284B5u /* +1 Thumb */
#define MTF_OFF_FN_UPDATE_TILE 0x0022C439u /* +1 Thumb */

/* CautionConfig.so 虚表槽位偏移（兼容全部派生 CmnViewSettingNode 类） */
#define MTF_VT_NODE_GET_CNT    0x10u /* getCountSelectable(int&) */
#define MTF_VT_NODE_GET_SRSUB  0x24u /* getSubItemBySRNum(int, Node**) */
#define MTF_VT_NODE_GET_SRSEL  0x30u /* getSRNumSelectedItem(int&) */
#define MTF_VT_NODE_SET_SRSEL  0xC0u /* setItemSelectedBySRNum(int) */

#define MTF_EVT_KEY_ENTER      0x15010040u
#define MTF_EVT_KEY_RIGHT      0x15010070u
#define MTF_EVT_KEY_LEFT       0x15010080u
#define MTF_EVT_KEY_FN         0x15010100u /* 实机 KEY_TACT_FN (ZVP_KEY_FN) */
#define MTF_MAX_TABS           6u
#define MTF_MAX_PAGES          15u
#define MTF_MAX_ROWS           6u
#define MTF_PB_PAN_STEP_PX     28

struct mtf_point {
    float x;
    float y;
};

static const uint8_t k_orig_rel[12] = {
    0x2Du, 0xE9u, 0xF0u, 0x47u, 0x88u, 0xB0u, 0x4Fu, 0xF0u, 0x14u, 0x08u, 0x01u, 0x22u
};
static const uint8_t k_orig_prs[12] = {
    0x2Du, 0xE9u, 0xF0u, 0x47u, 0x88u, 0xB0u, 0x4Fu, 0xF0u, 0x14u, 0x09u, 0x01u, 0x22u
};
static const uint8_t k_orig_mov[12] = {
    0x2Du, 0xE9u, 0xF0u, 0x47u, 0x8Au, 0xB0u, 0x4Fu, 0xF0u, 0x14u, 0x08u, 0x04u, 0xAFu
};

extern uint32_t zvp_mtf_orig_release(void *system, void *message);
extern uint32_t zvp_mtf_orig_press(void *system, void *message);
extern uint32_t zvp_mtf_orig_move(void *system, void *message);
extern uint32_t zvp_mtf_rel_resume_slot;
extern uint32_t zvp_mtf_prs_resume_slot;
extern uint32_t zvp_mtf_mov_resume_slot;

typedef struct zvp_mtf_ctx {
    bool     initialized;
    bool     hooks_installed;
    volatile bool enabled;
    volatile uint32_t inflight;
    uint32_t last_action;
    uint32_t last_err;
    uint32_t events_handled;
    int16_t  press_x;
    int16_t  press_y;
    bool     press_valid;

    /* 回放触摸拖拽与双击状态 */
    int16_t  pb_move_last_x;
    int16_t  pb_move_last_y;
    int      pb_accum_dx;
    int      pb_accum_dy;
    int      pb_max_travel;
    bool     pb_pan_moved;
    uint64_t pb_last_tap_ms;
    int16_t  pb_last_tap_x;
    int16_t  pb_last_tap_y;
    bool     pb_last_tap_valid;

    uint32_t lib_base;
    uint32_t view2_base;
    uint32_t view4_base;
    uint32_t caution_base;
    uint32_t cached_fn_view;

    zvp_menu_touch_ops_t ops;
} zvp_mtf_ctx_t;

static zvp_mtf_ctx_t s_mtf;

static uint64_t mtf_now_ms(void);

static void mtf_diagf(const char *fmt, ...)
{
    static uint32_t s_diag_lines = 0u;
    char msg[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    bool is_err_or_boot = (strstr(msg, "err=") != NULL ||
                           strstr(msg, "激活成功") != NULL ||
                           strstr(msg, "pViewManager") != NULL ||
                           strstr(msg, "vm_snap") != NULL ||
                           strstr(msg, "slot[") != NULL ||
                           strstr(msg, "layer[") != NULL);
    /* 平时交互日志仅记录错误/初始化及前 24 条常规轨迹（开启 /tmp/ZVP_PROBE 时全量记录），减少频繁写 NAND 闪存 */
    extern bool zvp_capture_probe_is_enabled(void);
    if (!is_err_or_boot && s_diag_lines >= 24u && !zvp_capture_probe_is_enabled()) {
        return;
    }
    zvp_logf("%s", msg);

    const char *mode = ((s_diag_lines % MTF_DIAG_LOG_MAX_LINES) == 0u) ? "w" : "a";
    FILE *fp = fopen(MTF_DIAG_LOG_PATH, mode);
    if (fp) {
        fprintf(fp, "[%llu] %s\n", (unsigned long long)mtf_now_ms(), msg);
        if (is_err_or_boot) {
            fflush(fp);
            fsync(fileno(fp));
        }
        fclose(fp);
    }
    s_diag_lines++;
}

static inline uint32_t rd32(uint32_t addr, uint32_t off)
{
    return *(const volatile uint32_t *)(addr + off);
}

static inline uint8_t rd8(uint32_t addr, uint32_t off)
{
    return *(const volatile uint8_t *)(addr + off);
}

static inline void wr32(uint32_t addr, uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(addr + off) = val;
}

static inline void wr8(uint32_t addr, uint32_t off, uint8_t val)
{
    *(volatile uint8_t *)(addr + off) = val;
}

static inline bool is_valid_ptr(uint32_t p)
{
    return p >= 0x00010000u && p < 0xC0000000u && (p & 3u) == 0u;
}

static bool find_heap_range(uint32_t *out_start, uint32_t *out_end)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) {
        return false;
    }
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "[heap]") != NULL && strstr(line, " rw") != NULL) {
            unsigned long s = 0, e = 0;
            if (sscanf(line, "%lx-%lx", &s, &e) == 2 && s < e) {
                *out_start = (uint32_t)s;
                *out_end = (uint32_t)e;
                found = true;
                break;
            }
        }
    }
    fclose(f);
    return found;
}

static void refresh_dynamic_bases(void)
{
    if (!s_mtf.ops.find_module_base) {
        return;
    }
    if (!s_mtf.lib_base) {
        s_mtf.lib_base = (uint32_t)s_mtf.ops.find_module_base("libObj.so");
    }
    if (!s_mtf.view2_base) {
        s_mtf.view2_base = (uint32_t)s_mtf.ops.find_module_base("viewUnified2.so");
    }
    if (!s_mtf.caution_base) {
        s_mtf.caution_base = (uint32_t)s_mtf.ops.find_module_base("CautionConfig.so");
    }
    if (!s_mtf.view4_base) {
        s_mtf.view4_base = (uint32_t)s_mtf.ops.find_module_base("viewUnified4.so");
    }
}

static void sync_refresh_menu(uint32_t menu)
{
    void (*fn_refresh)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))(uintptr_t)(s_mtf.view2_base + MTF_OFF_REFRESH);
    fn_refresh(menu, 0u);
}

static void push_async_event(uint32_t event_id, uint8_t ev_type)
{
    if (!event_id || !s_mtf.lib_base) {
        return;
    }
    void *(*create_evt)(uint32_t, uint8_t) =
        (void *(*)(uint32_t, uint8_t))(uintptr_t)(s_mtf.lib_base + MTF_OFF_CREATE_EVT);
    void (*push_evt)(void *) =
        (void (*)(void *))(uintptr_t)(s_mtf.lib_base + MTF_OFF_PUSH_EVT);
    void *ev = create_evt(event_id, ev_type);
    if (ev) {
        push_evt(ev);
    }
}

static void push_key_click(uint32_t key)
{
    uint32_t base = key & ~0xFu;
    push_async_event(base | 2u, 4u);
    push_async_event(base | 1u, 4u);
}

static uint32_t get_view_mgr(void)
{
    static uint32_t s_pvm_sym = 0u;
    static bool s_pvm_probed = false;
    static bool s_pvm_logged = false;

    if (!s_pvm_probed) {
        s_pvm_probed = true;
#if defined(__arm__) && !defined(ZVP_HOST_TEST)
        void *sym = dlsym((void *)0, "pViewManager");
#else
        void *sym = NULL;
#endif
        uint32_t addr = (uint32_t)(uintptr_t)sym;
        if (is_valid_ptr(addr)) {
            s_pvm_sym = addr;
        }
    }

    uint32_t vm = s_pvm_sym ? rd32(s_pvm_sym, 0u) : 0u;
    if (!is_valid_ptr(vm)) {
        const uint32_t ptr_offs[2] = { MTF_OFF_VIEW_MGR_PTR, MTF_OFF_VIEW_MGR_PTR_202 };
        const uint32_t got_offs[2] = { MTF_OFF_VIEW_MGR_GOT, MTF_OFF_VIEW_MGR_GOT_202 };
        for (int i = 0; i < 2 && !is_valid_ptr(vm); i++) {
            vm = rd32(s_mtf.lib_base + ptr_offs[i], 0u);
            if (!is_valid_ptr(vm)) {
                uint32_t got_vm = rd32(s_mtf.lib_base + got_offs[i], 0u);
                if (is_valid_ptr(got_vm)) {
                    vm = rd32(got_vm, 0u);
                }
            }
        }
    }

    if (is_valid_ptr(vm)) {
        if (!s_pvm_logged) {
            s_pvm_logged = true;
            mtf_diagf("[mtf] pViewManager resolved: sym=0x%x vm=0x%x cnt=%d",
                      (unsigned)s_pvm_sym, (unsigned)vm, (int)rd32(vm, 0u));
        }
        return vm;
    }
    return 0u;
}

static uint32_t match_view_vtv(uint32_t vwrap, uint32_t target_vtv)
{
    if (!is_valid_ptr(vwrap)) {
        return 0u;
    }
    if (rd32(vwrap, 0u) == target_vtv) {
        return vwrap;
    }
    uint32_t inner = rd32(vwrap, 0x18u);
    if (is_valid_ptr(inner) && rd32(inner, 0u) == target_vtv) {
        return inner;
    }
    return 0u;
}

static uint32_t scan_vm_entry_array(uint32_t arr, int cnt, uint32_t target_vtv, uint32_t opt_vid)
{
    if (!is_valid_ptr(arr) || cnt <= 0 || cnt > 128) {
        return 0u;
    }
    for (int i = cnt - 1; i >= 0; i--) {
        uint32_t ent = arr + (uint32_t)i * 16u;
        uint32_t vwrap = rd32(ent, 4u);
        if (!is_valid_ptr(vwrap)) {
            continue;
        }
        if (opt_vid && rd32(ent, 8u) != opt_vid) {
            continue;
        }
        uint32_t matched = match_view_vtv(vwrap, target_vtv);
        if (matched) {
            return matched;
        }
    }
    return 0u;
}

/* ============================================================================
 * 原厂视图状态查询（诊断用）
 *
 * 全部经 dlsym(RTLD_DEFAULT) 惰性解析并缓存；解析不到就返回 -1 / false，
 * 绝不因为符号缺失影响主流程（这些值只用于日志）。
 * ========================================================================== */

static void *mtf_dlsym_cached(void **slot, volatile int *looked, const char *name)
{
    void *fn = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(looked, __ATOMIC_RELAXED)) {
        fn = dlsym(RTLD_DEFAULT, name);
        if (fn) {
            __atomic_store_n(slot, fn, __ATOMIC_RELEASE);
        }
        __atomic_store_n(looked, 1, __ATOMIC_RELEASE);
    }
    return fn;
}

typedef int (*mtf_fn_int_void_t)(void);

static bool mtf_query_is_playback_open(void)
{
    static void *s_fn = NULL;
    static volatile int s_looked = 0;
    mtf_fn_int_void_t fn = (mtf_fn_int_void_t)mtf_dlsym_cached(
        &s_fn, &s_looked, "_ZN18WrapperSettingUtil14isPlaybackOpenEv");
    return fn ? (fn() != 0) : false;
}

/* 返回 -1 表示符号未解析（日志里就能直接看出是不是名字猜错了） */
static int mtf_query_status_int(const char *sym, void **slot, volatile int *looked)
{
    mtf_fn_int_void_t fn = (mtf_fn_int_void_t)mtf_dlsym_cached(slot, looked, sym);
    return fn ? fn() : -1;
}

static int mtf_query_view_pb_base(void)
{
    static void *s_fn = NULL;
    static volatile int s_looked = 0;
    return mtf_query_status_int("_ZN27CmnForUseMultipleViewStatus20getCurrentViewPbBaseEv",
                                &s_fn, &s_looked);
}

static int mtf_query_menu_existence(void)
{
    static void *s_fn = NULL;
    static volatile int s_looked = 0;
    return mtf_query_status_int("_ZN27CmnForUseMultipleViewStatus22getMenuExistenceStatusEv",
                                &s_fn, &s_looked);
}

static int mtf_query_caution_mode(void)
{
    static void *s_fn = NULL;
    static volatile int s_looked = 0;
    return mtf_query_status_int("_ZN27CmnForUseMultipleViewStatus20getCautionModeStatusEv",
                                &s_fn, &s_looked);
}

static void log_vm_snapshot(const char *tag, uint32_t expected_vtv)
{    uint32_t vm = get_view_mgr();
    int cnt = vm ? (int)rd32(vm, 0u) : -1;
    uint32_t entries = vm ? rd32(vm, 0x20u) : 0u;
    uint32_t stack = vm ? rd32(vm, 0x24u) : 0u;
    mtf_diagf("[mtf] vm_snap[%s] lib=0x%x view2=0x%x vm=0x%x cnt=%d ent=0x%x stk=0x%x exp=0x%x",
              tag, (unsigned)s_mtf.lib_base, (unsigned)s_mtf.view2_base,
              (unsigned)vm, cnt, (unsigned)entries, (unsigned)stack, (unsigned)expected_vtv);
    if (!vm || cnt <= 0 || cnt > 128) {
        return;
    }
    int logged = 0;
    for (int i = cnt - 1; i >= 0 && logged < 6; i--) {
        uint32_t ew = is_valid_ptr(entries) ? rd32(entries + (uint32_t)i * 16u, 4u) : 0u;
        uint32_t evid = is_valid_ptr(entries) ? rd32(entries + (uint32_t)i * 16u, 8u) : 0u;
        uint32_t sw = is_valid_ptr(stack) ? rd32(stack + (uint32_t)i * 16u, 4u) : 0u;
        uint32_t svid = is_valid_ptr(stack) ? rd32(stack + (uint32_t)i * 16u, 8u) : 0u;
        if (!is_valid_ptr(ew) && !is_valid_ptr(sw)) {
            continue;
        }
        uint32_t evtv = is_valid_ptr(ew) ? rd32(ew, 0u) : 0u;
        uint32_t einner = is_valid_ptr(ew) ? rd32(ew, 0x18u) : 0u;
        uint32_t eivtv = is_valid_ptr(einner) ? rd32(einner, 0u) : 0u;
        uint32_t svtv = is_valid_ptr(sw) ? rd32(sw, 0u) : 0u;
        uint32_t sinner = is_valid_ptr(sw) ? rd32(sw, 0x18u) : 0u;
        uint32_t sivtv = is_valid_ptr(sinner) ? rd32(sinner, 0u) : 0u;
        mtf_diagf("[mtf]  slot[%d]: e=(w=0x%x v=0x%x id=0x%x in=0x%x iv=0x%x) s=(w=0x%x v=0x%x id=0x%x in=0x%x iv=0x%x)",
                  i, (unsigned)ew, (unsigned)evtv, (unsigned)evid, (unsigned)einner, (unsigned)eivtv,
                  (unsigned)sw, (unsigned)svtv, (unsigned)svid, (unsigned)sinner, (unsigned)sivtv);
        logged++;
    }
    uint32_t layer_mgr = rd32(vm, 0x14u);
    uint32_t layers_arr = rd32(vm, 0x68u);
    int num_layers = is_valid_ptr(layer_mgr) ? (int)rd32(layer_mgr, 0u) : 0;
    mtf_diagf("[mtf]  layer_mgr=0x%x layers_arr=0x%x num_layers=%d",
              (unsigned)layer_mgr, (unsigned)layers_arr, num_layers);
    if (num_layers > 0 && num_layers <= 64 && is_valid_ptr(layers_arr)) {
        for (int l = num_layers - 1; l >= 0; l--) {
            uint32_t lnode = rd32(layers_arr, (uint32_t)l * 4u);
            if (!is_valid_ptr(lnode)) {
                mtf_diagf("[mtf]  layer[%d]: node=0x%x INVALID", l, (unsigned)lnode);
                continue;
            }
            int cur_idx = (int)rd32(lnode, 0u);
            if (cur_idx < 0 || cur_idx >= cnt) {
                /* 越界也要打出来：删图后 cur_idx 失效正是我们要抓的现场 */
                mtf_diagf("[mtf]  layer[%d]: node=0x%x cur_idx=%d OUT_OF_RANGE cnt=%d",
                          l, (unsigned)lnode, cur_idx, cnt);
                continue;
            }
            uint32_t lw = is_valid_ptr(entries) ? rd32(entries + (uint32_t)cur_idx * 16u, 4u) : 0u;
            uint32_t lv = is_valid_ptr(lw) ? rd32(lw, 0u) : 0u;
            uint32_t lin = is_valid_ptr(lw) ? rd32(lw, 0x18u) : 0u;
            uint32_t liv = is_valid_ptr(lin) ? rd32(lin, 0u) : 0u;
            uint32_t lst = is_valid_ptr(lw) ? rd32(lw, 4u) : 0u;
            uint32_t list_st = is_valid_ptr(lin) ? rd32(lin, 4u) : 0u;
            mtf_diagf("[mtf]  layer[%d]->slot[%d]: w=0x%x v=0x%x st=%u in=0x%x iv=0x%x ist=%u",
                      l, cur_idx, (unsigned)lw, (unsigned)lv, (unsigned)lst,
                      (unsigned)lin, (unsigned)liv, (unsigned)list_st);
        }
    }
}

/* get_topmost_pb_view() 返回 0 的原因码（只用于诊断日志） */
#define MTF_PB_MISS_NONE      0
#define MTF_PB_MISS_BADVM     1  /* ViewManager / entries / layers_arr 结构异常 */
#define MTF_PB_MISS_SETMENU   2  /* 被活跃的 PAS_SetMenu 挡下 */
#define MTF_PB_MISS_ZOOM      3  /* 被活跃的 ViewZoomPb 挡下 */
#define MTF_PB_MISS_NOTFOUND  4  /* 扫完 layers_arr 都没命中 target_vtv */

static uint32_t find_active_view_by_vtv(uint32_t target_vtv, uint32_t opt_vid)
{    uint32_t vm = get_view_mgr();
    if (!vm || !target_vtv) {
        return 0u;
    }
    int cnt = (int)rd32(vm, 0u);
    if (cnt <= 0 || cnt > 128) {
        return 0u;
    }

    uint32_t stack = rd32(vm, 0x24u);
    uint32_t entries = rd32(vm, 0x20u);
    uint32_t hit = scan_vm_entry_array(stack, cnt, target_vtv, opt_vid);
    if (hit) {
        return hit;
    }
    hit = scan_vm_entry_array(entries, cnt, target_vtv, opt_vid);
    if (hit) {
        return hit;
    }
    /* 若 opt_vid 未匹配到（如子界面/多视图 VID 差异），回退到仅按目标虚表精确匹配 */
    if (opt_vid != 0u) {
        hit = scan_vm_entry_array(stack, cnt, target_vtv, 0u);
        if (hit) {
            return hit;
        }
        hit = scan_vm_entry_array(entries, cnt, target_vtv, 0u);
        if (hit) {
            return hit;
        }
    }
    return 0u;
}

static uint32_t find_setting_menu_view(uint32_t menu)
{
    uint32_t vid = rd32(menu, 0x14Cu);
    return find_active_view_by_vtv(s_mtf.view2_base + MTF_OFF_VTV_SET_MENU, vid);
}

static uint32_t get_topmost_pb_view_ex(uint32_t target_vtv, int *out_reason)
{
    if (out_reason) {
        *out_reason = MTF_PB_MISS_NONE;
    }
    uint32_t vm = get_view_mgr();
    if (!vm || !target_vtv) {
        if (out_reason) {
            *out_reason = MTF_PB_MISS_BADVM;
        }
        return 0u;
    }
    int cnt = (int)rd32(vm, 0u);
    uint32_t entries = rd32(vm, 0x20u);
    uint32_t layer_mgr = rd32(vm, 0x14u);
    uint32_t layers_arr = rd32(vm, 0x68u);
    int num_layers = is_valid_ptr(layer_mgr) ? (int)rd32(layer_mgr, 0u) : 0;
    if (cnt <= 0 || cnt > 128 || !is_valid_ptr(entries) ||
        num_layers <= 0 || num_layers > 64 || !is_valid_ptr(layers_arr)) {
        if (out_reason) {
            *out_reason = MTF_PB_MISS_BADVM;
        }
        return 0u;
    }

    uint32_t set_vtv = s_mtf.view2_base + MTF_OFF_VTV_SET_MENU;
    uint32_t zoom_vtv = s_mtf.view2_base + MTF_OFF_VTV_ZOOM_PB;
    /* 从 ViewManager 真实图层数组 [vm+0x68] 由顶层向下扫描 cur_entry_idx，绝不命中后台残留 View */
    for (int l = num_layers - 1; l >= 0; l--) {
        uint32_t lnode = rd32(layers_arr, (uint32_t)l * 4u);
        if (!is_valid_ptr(lnode)) {
            continue;
        }
        int cur_idx = (int)rd32(lnode, 0u);
        if (cur_idx < 0 || cur_idx >= cnt) {
            continue;
        }
        uint32_t vwrap = rd32(entries + (uint32_t)cur_idx * 16u, 4u);
        if (!is_valid_ptr(vwrap)) {
            continue;
        }
        uint32_t sm_hit = match_view_vtv(vwrap, set_vtv);
        if (sm_hit && rd32(sm_hit, 4u) != 0u) {
            if (out_reason) {
                *out_reason = MTF_PB_MISS_SETMENU;
            }
            return 0u;
        }
        if (target_vtv != zoom_vtv) {
            uint32_t zoom_hit = match_view_vtv(vwrap, zoom_vtv);
            /* 同样只看「活跃」的放大视图：退出放大后残留的槽位不得继续遮挡
             * 单图预览（否则退出放大后对焦框回不来）。 */
            if (zoom_hit && (rd32(zoom_hit, 4u) != 0u || rd32(vwrap, 4u) != 0u)) {
                if (out_reason) {
                    *out_reason = MTF_PB_MISS_ZOOM;
                }
                return 0u;
            }
        }
        uint32_t matched = match_view_vtv(vwrap, target_vtv);
        if (matched) {
            return matched;
        }
    }
    if (out_reason) {
        *out_reason = MTF_PB_MISS_NOTFOUND;
    }
    return 0u;
}

static uint32_t get_topmost_pb_view(uint32_t target_vtv)
{
    return get_topmost_pb_view_ex(target_vtv, NULL);
}

static bool is_caution_node(uint32_t node, uint32_t caution_base)
{
    if (!is_valid_ptr(node) || !caution_base) {
        return false;
    }
    uint32_t vptr = rd32(node, 0u);
    if (!is_valid_ptr(vptr)) {
        return false;
    }
    /* 允许 CautionConfig.so 内所有 CmnViewSettingNode 派生类虚表 */
    return vptr >= caution_base && vptr < (caution_base + 0x01800000u);
}

static int node_get_selectable_count(uint32_t node)
{
    uint32_t vptr = rd32(node, 0u);
    uint32_t fn = rd32(vptr, MTF_VT_NODE_GET_CNT);
    if (fn < 0x00010000u) {
        return -1;
    }
    int (*get_cnt)(uint32_t, int *) = (int (*)(uint32_t, int *))(uintptr_t)fn;
    int cnt = 0;
    if (get_cnt(node, &cnt) != 1 || cnt < 0) {
        return -1;
    }
    return cnt;
}

static int node_get_selected_srnum(uint32_t node)
{
    uint32_t vptr = rd32(node, 0u);
    uint32_t fn = rd32(vptr, MTF_VT_NODE_GET_SRSEL);
    if (fn < 0x00010000u) {
        return 0;
    }
    int (*get_sel)(uint32_t, int *) = (int (*)(uint32_t, int *))(uintptr_t)fn;
    int sel = 0;
    if (get_sel(node, &sel) != 1 || sel < 1) {
        return 0;
    }
    return sel;
}

static uint32_t node_get_sub_by_srnum(uint32_t node, int srnum, uint32_t caution_base)
{
    uint32_t vptr = rd32(node, 0u);
    uint32_t fn = rd32(vptr, MTF_VT_NODE_GET_SRSUB);
    if (fn < 0x00010000u) {
        return 0u;
    }
    int (*get_sub)(uint32_t, int, uint32_t *) =
        (int (*)(uint32_t, int, uint32_t *))(uintptr_t)fn;
    uint32_t child = 0u;
    if (get_sub(node, srnum, &child) != 1 || !is_caution_node(child, caution_base)) {
        return 0u;
    }
    return child;
}

static bool node_set_selected_srnum(uint32_t node, int srnum)
{
    uint32_t vptr = rd32(node, 0u);
    uint32_t fn = rd32(vptr, MTF_VT_NODE_SET_SRSEL);
    if (fn < 0x00010000u) {
        return false;
    }
    int (*set_sel)(uint32_t, int) = (int (*)(uint32_t, int))(uintptr_t)fn;
    return set_sel(node, srnum) == 1;
}

static void switch_setting_tab(uint32_t menu, uint32_t sm_view, uint32_t root, int target_tab_1b)
{
    uint32_t view = s_mtf.view2_base;
    if (sm_view) {
        void (*sm_set_sel)(uint32_t, uint32_t, uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)(view + MTF_OFF_SM_SET_SEL);
        void (*sm_refresh)(uint32_t, uint32_t) =
            (void (*)(uint32_t, uint32_t))(uintptr_t)(view + MTF_OFF_SM_REFRESH);
        void (*view_draw)(uint32_t) =
            (void (*)(uint32_t))(uintptr_t)(view + MTF_OFF_VIEW_DRAW);

        mtf_diagf("[mtf] tab_switch sm=0x%x target=%d", (unsigned)sm_view, target_tab_1b);
        /* 触发 ViewSettingMenu 完整切换链，确保播放/网络 Tab 模型(0x22)加载显字 */
        sm_set_sel(sm_view, (uint32_t)target_tab_1b, 1u, 0u);
        wr32(menu, 0x1F8u, 0u);
        wr32(menu, 0x1FCu, 0u);
        sm_refresh(sm_view, 1u);
        view_draw(sm_view);
        return;
    }

    log_vm_snapshot("tab_no_sm", view + MTF_OFF_VTV_SET_MENU);
    if (node_set_selected_srnum(root, target_tab_1b)) {
        wr32(menu, 0x1F8u, 0u);
        wr32(menu, 0x1FCu, 0u);
        sync_refresh_menu(menu);
    }
}

static void handle_popup_touch(uint32_t menu, int16_t x, int16_t y, int dx, int dy, bool has_press)
{
    uint32_t lib = s_mtf.lib_base;
    uint32_t view = s_mtf.view2_base;
    uint32_t caution = s_mtf.caution_base;

    uint32_t popup = menu + 0xFB20u;
    uint32_t pnode = rd32(popup, 0x6490u);
    if (!is_valid_ptr(pnode)) {
        s_mtf.last_err = 201u;
        zvp_logf("[mtf] popup err=201 pnode=0x%x open=%u",
                 (unsigned)pnode, (unsigned)rd8(popup, 0x648Eu));
        return;
    }
    if (!is_caution_node(pnode, caution)) {
        s_mtf.last_err = 202u;
        zvp_logf("[mtf] popup err=202 pnode=0x%x vptr=0x%x caution=0x%x",
                 (unsigned)pnode, (unsigned)rd32(pnode, 0u), (unsigned)caution);
        return;
    }

    int (*is_hit)(uint32_t, const struct mtf_point *) =
        (int (*)(uint32_t, const struct mtf_point *))(uintptr_t)(lib + MTF_OFF_IS_HIT);
    void (*close_popup)(uint32_t) =
        (void (*)(uint32_t))(uintptr_t)(view + MTF_OFF_CLOSE_POPUP);
    void (*popup_up)(uint32_t) =
        (void (*)(uint32_t))(uintptr_t)(view + MTF_OFF_POPUP_PREV);
    void (*popup_down)(uint32_t) =
        (void (*)(uint32_t))(uintptr_t)(view + MTF_OFF_POPUP_NEXT);

    int total = node_get_selectable_count(pnode);
    unsigned vis_cnt = rd8(popup, 0x6480u);
    if (total < 1 || total > 128 || vis_cnt < 1u || vis_cnt > MTF_MAX_ROWS) {
        s_mtf.last_err = 203u;
        return;
    }

    zvp_mtf_gesture_t g = zvp_menu_touch_classify_popup_swipe(dx, dy, has_press);
    if (g == ZVP_MTF_GESTURE_SWIPE_UP || g == ZVP_MTF_GESTURE_SWIPE_DOWN) {
        if (g == ZVP_MTF_GESTURE_SWIPE_UP) {
            popup_down(menu);
        } else {
            popup_up(menu);
        }
        s_mtf.last_action = ZVP_MTF_ACT_POPUP_SCROLL;
        s_mtf.events_handled++;
        return;
    }

    unsigned top = rd8(popup, 0x648Cu);
    struct mtf_point pt = { (float)x, (float)y };
    for (unsigned r = 0u; r < vis_cnt; r++) {
        int opt = (int)(top + r + 1u);
        if (opt > total) {
            break;
        }
        if (is_hit(popup + 0x1070u + r * 0x398u, &pt) ||
            is_hit(popup + 0x36A8u + r * 0x220u, &pt)) {
            wr32(menu, 0x1FCu, top + r);
            (void)node_set_selected_srnum(pnode, opt);
            close_popup(menu);
            s_mtf.last_action = ZVP_MTF_ACT_POPUP_SELECT;
            s_mtf.events_handled++;
            return;
        }
    }

    if ((!is_hit(popup + 0x64Cu, &pt) || x < 80 || x > 560 || y < 32 || y > 456) &&
        !is_hit(popup + 0x60D8u, &pt) && !is_hit(popup + 0x5C04u, &pt) &&
        !is_hit(popup + 0x2780u, &pt)) {
        close_popup(menu);
        s_mtf.last_action = ZVP_MTF_ACT_POPUP_CANCEL;
        s_mtf.events_handled++;
        return;
    }

    s_mtf.last_err = 204u;
}

static bool handle_menu_touch(void *system_ptr, uint32_t mouse)
{
    refresh_dynamic_bases();
    uint32_t lib = s_mtf.lib_base;
    uint32_t view = s_mtf.view2_base;
    uint32_t caution = s_mtf.caution_base;
    if (!lib || !view || !caution) {
        s_mtf.last_err = 90u;
        return false;
    }

    int16_t x = 0, y = 0;
    uint32_t sys_addr = system_ptr ? (uint32_t)(uintptr_t)system_ptr : (lib + MTF_OFF_SYSTEM_ADDR);
    void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) =
        (void (*)(uint32_t, unsigned, int16_t *, int16_t *))(uintptr_t)(lib + MTF_OFF_GET_POS);
    get_pos(sys_addr, mouse, &x, &y);

    bool has_press = s_mtf.press_valid;
    int dx = (int)x - (int)s_mtf.press_x;
    int dy = (int)y - (int)s_mtf.press_y;

    if (x == 32767 || y == 32767) {
        s_mtf.last_err = 99u;
        return false;
    }

    uint32_t expected_vtv = view + MTF_OFF_VTV_PAS_TAB;
    uint32_t err = ~0u;
    uint32_t (*lookup)(uint32_t, uint32_t, uint32_t, uint32_t *) =
        (uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t *))(uintptr_t)(lib + MTF_OFF_LOOKUP);
    uint32_t menu = lookup(0xAADCA2C7u, 0xDFDC8DDDu, 0xA056F604u, &err);
    if (err || !is_valid_ptr(menu)) {
        s_mtf.last_err = 101u;
        return false;
    }

    if (rd32(menu, 0u) != expected_vtv || rd32(menu, 0x1Cu) != menu) {
        s_mtf.last_err = 103u;
        return false;
    }

    int (*inherited_mode)(uint32_t) =
        (int (*)(uint32_t))(uintptr_t)(lib + MTF_OFF_INHERITED);
    if (rd8(menu, 0x21u) != 2u || inherited_mode(menu) > 2) {
        s_mtf.last_err = 105u;
        return false;
    }

    uint32_t m_state = rd32(menu, 0x1E0u);
    uint8_t popup_open_byte = rd8(menu + 0xFB20u, 0x648Eu);
    if (m_state == 3u || popup_open_byte != 0u) {
        handle_popup_touch(menu, x, y, dx, dy, has_press);
        return true;
    }
    if (m_state != 2u) {
        s_mtf.last_err = 107u;
        zvp_logf("[mtf] menu err=107 m_state=%u pop=%u pt=(%d,%d)",
                 (unsigned)m_state, (unsigned)popup_open_byte, (int)x, (int)y);
        return false;
    }

    uint32_t sm_view = find_setting_menu_view(menu);
    if (sm_view && rd32(sm_view, 4u) != 1u) {
        /* 处于三级新页面等非主菜单列表状态时放行，避免误拦截隐藏的 PAS_MenuListTab */
        return false;
    }

    uint32_t root = rd32(menu, 0x186ACu);
    if (!is_caution_node(root, caution)) {
        s_mtf.last_err = 108u;
        zvp_logf("[mtf] menu err=108 root=0x%x vptr=0x%x caution=0x%x",
                 (unsigned)root, is_valid_ptr(root) ? (unsigned)rd32(root, 0u) : 0u, (unsigned)caution);
        return true;
    }

    int (*is_hit)(uint32_t, const struct mtf_point *) =
        (int (*)(uint32_t, const struct mtf_point *))(uintptr_t)(lib + MTF_OFF_IS_HIT);

    int tabs = node_get_selectable_count(root);
    int tab_sel = node_get_selected_srnum(root);
    if (tabs < 1 || tabs > (int)MTF_MAX_TABS || tab_sel < 1 || tab_sel > tabs) {
        s_mtf.last_err = 112u;
        zvp_logf("[mtf] menu err=112 tabs=%d tab_sel=%d", tabs, tab_sel);
        return true;
    }

    struct mtf_point pt = { (float)x, (float)y };
    zvp_mtf_gesture_t swipe = zvp_menu_touch_classify_main_swipe(dx, dy, has_press);

    /* 1. 顶部标签切换（非滑动时） */
    if (swipe == ZVP_MTF_GESTURE_TAP) {
        for (int i = 0; i < tabs; i++) {
            if (is_hit(menu + 0x0B9Cu + (uint32_t)i * 0x220u, &pt)) {
                if (i + 1 != tab_sel) {
                    switch_setting_tab(menu, sm_view, root, i + 1);
                }
                s_mtf.last_action = ZVP_MTF_ACT_TAB;
                s_mtf.events_handled++;
                return true;
            }
        }
    }

    uint32_t tab_node = node_get_sub_by_srnum(root, tab_sel, caution);
    if (!tab_node) {
        s_mtf.last_err = 115u;
        zvp_logf("[mtf] menu err=115 tab_sel=%d", tab_sel);
        return true;
    }

    int pages = node_get_selectable_count(tab_node);
    int page_sel = node_get_selected_srnum(tab_node);
    uint32_t page_node = node_get_sub_by_srnum(tab_node, page_sel, caution);
    if (pages < 1 || pages > (int)MTF_MAX_PAGES || page_sel < 1 || page_sel > pages || !page_node) {
        s_mtf.last_err = 116u;
        zvp_logf("[mtf] menu err=116 tab=%d pages=%d page_sel=%d page_node=0x%x",
                 tab_sel, pages, page_sel, (unsigned)page_node);
        return true;
    }

    /* 以原厂 getCountSelectable 读取可选项数并钳制到屏幕最多 6 个可见行槽位（兼容第4页 rows=7） */
    int rows = node_get_selectable_count(page_node);
    int vis_rows = zvp_menu_touch_visible_rows(rows);
    if (vis_rows < 0) {
        s_mtf.last_err = 117u;
        zvp_logf("[mtf] menu err=117 tab=%d page=%d rows=%d", tab_sel, page_sel, rows);
        return true;
    }
    int row_sel = node_get_selected_srnum(page_node);
    if (row_sel > rows) {
        row_sel = 0;
    }
    if (row_sel > 0 && row_sel <= vis_rows && rd32(menu, 0x1F8u) != (uint32_t)(row_sel - 1)) {
        wr32(menu, 0x1F8u, (uint32_t)(row_sel - 1));
    }
    if (tab_sel == 1 && page_sel == 4) {
        mtf_diagf("[mtf] p4 dbg: pt=(%d,%d) swipe=%d pages=%d rows=%d vis=%d rsel=%d sm=0x%x",
                  (int)x, (int)y, (int)swipe, pages, rows, vis_rows, row_sel, (unsigned)sm_view);
    }

    /* 2. 左右滑动翻页（跨 Tab 时同步激活目标 Tab 模型与文本） */
    if (swipe == ZVP_MTF_GESTURE_SWIPE_LEFT || swipe == ZVP_MTF_GESTURE_SWIPE_RIGHT) {
        if (swipe == ZVP_MTF_GESTURE_SWIPE_LEFT) {
            if (page_sel < pages) {
                (void)node_set_selected_srnum(tab_node, page_sel + 1);
                sync_refresh_menu(menu);
            } else {
                int next_tab = (tab_sel < tabs) ? (tab_sel + 1) : 1;
                switch_setting_tab(menu, sm_view, root, next_tab);
            }
        } else {
            if (page_sel > 1) {
                (void)node_set_selected_srnum(tab_node, page_sel - 1);
                sync_refresh_menu(menu);
            } else {
                int prev_tab = (tab_sel > 1) ? (tab_sel - 1) : tabs;
                switch_setting_tab(menu, sm_view, root, prev_tab);
            }
        }
        s_mtf.last_action = ZVP_MTF_ACT_SWIPE_PAGE;
        s_mtf.events_handled++;
        return true;
    }

    /* 3. 页码点点击跳转 */
    for (int p = 0; p < pages; p++) {
        if (is_hit(menu + 0x166B4u + (uint32_t)p * 0x220u, &pt)) {
            if (p + 1 != page_sel && node_set_selected_srnum(tab_node, p + 1)) {
                sync_refresh_menu(menu);
            }
            s_mtf.last_action = ZVP_MTF_ACT_PAGE;
            s_mtf.events_handled++;
            return true;
        }
    }

    /* 4. 菜单行点选（未选行=高亮，已高亮行=通过 ViewSettingMenu 完整进入二级/三级或触发设置） */
    for (int r = 0; r < vis_rows; r++) {
        if (is_hit(menu + 0x9350u + (uint32_t)r * 0x1118u, &pt)) {
            if (r + 1 != row_sel) {
                if (node_set_selected_srnum(page_node, r + 1)) {
                    wr32(menu, 0x1F8u, (uint32_t)r);
                    wr32(menu, 0x1FCu, (uint32_t)r);
                    wr8(menu, 0x1D8u, 0u);
                    sync_refresh_menu(menu);
                }
                s_mtf.last_action = ZVP_MTF_ACT_ROW_SELECT;
                s_mtf.events_handled++;
            } else {
                uint32_t leaf = node_get_sub_by_srnum(page_node, r + 1, caution);
                int is_popup = (leaf && node_get_selectable_count(leaf) > 0) ? 1 : 0;
                uint32_t prev_sm_st = sm_view ? rd32(sm_view, 4u) : 0u;
                uint32_t prev_sm_mode = sm_view ? rd32(sm_view, 0x164u) : 0u;
                (void)node_set_selected_srnum(page_node, r + 1);
                wr32(menu, 0x1F8u, (uint32_t)r);
                wr32(menu, 0x1FCu, (uint32_t)r);
                wr8(menu, 0x1D8u, 0u);
                sync_refresh_menu(menu);
                if (sm_view && prev_sm_mode == 2u) {
                    /* 已处于二级弹框模式时按原厂确认并关闭弹框 */
                    void (*sm_action)(uint32_t, int) =
                        (void (*)(uint32_t, int))(uintptr_t)(view + MTF_OFF_ACTION_DISP);
                    sm_action(sm_view, 131);
                } else {
                    /* 保持 sm+0x164=1，投递原厂确认键事件由状态机自动分流 Level2Popup(act=1) 与三级新页(act=130->st=5->act=97) */
                    push_key_click(MTF_EVT_KEY_ENTER);
                }
                mtf_diagf("[mtf] row_enter tab=%d page=%d r=%d leaf=0x%x pop=%d sm=0x%x st=%u m164=%u->%u",
                          tab_sel, page_sel, r, (unsigned)leaf, is_popup, (unsigned)sm_view,
                          (unsigned)prev_sm_st, (unsigned)prev_sm_mode,
                          sm_view ? (unsigned)rd32(sm_view, 0x164u) : 0u);
                s_mtf.last_action = ZVP_MTF_ACT_ROW_ENTER;
                s_mtf.events_handled++;
            }
            return true;
        }
    }

    int hit_any = -1;
    for (int w = 0; w < (int)MTF_MAX_ROWS; w++) {
        if (is_hit(menu + 0x9350u + (uint32_t)w * 0x1118u, &pt)) {
            hit_any = w;
            break;
        }
    }
    s_mtf.last_err = 199u;
    zvp_logf("[mtf] menu err=199 tab=%d page=%d rows=%d rsel=%d pt=(%d,%d) hit_w=%d",
             tab_sel, page_sel, rows, row_sel, (int)x, (int)y, hit_any);
    return true;
}

static uint32_t find_fn_menu_view(void)
{
    if (!s_mtf.view4_base && s_mtf.ops.find_module_base) {
        s_mtf.view4_base = (uint32_t)s_mtf.ops.find_module_base("viewUnified4.so");
    }
    uint32_t v4_base = s_mtf.view4_base;
    if (!v4_base) {
        return 0u;
    }
    uint32_t vtv = v4_base + MTF_OFF_VTV_VIEW_FN;
    uint32_t sec_vtv = v4_base + MTF_OFF_VTV_VIEW_FN_S;

    uint32_t cached = s_mtf.cached_fn_view;
    if (is_valid_ptr(cached) && rd32(cached, 0u) == vtv && rd32(cached, 0x28u) == sec_vtv) {
        return cached;
    }
    s_mtf.cached_fn_view = 0u;

    /* 1. 优先从 ViewManager 真实栈/注册表 (stack +0x24 / entries +0x20) 检索 */
    uint32_t vm_hit = find_active_view_by_vtv(vtv, 0u);
    if (is_valid_ptr(vm_hit) && rd32(vm_hit, 0x28u) == sec_vtv) {
        s_mtf.cached_fn_view = vm_hit;
        return vm_hit;
    }

    /* 2. 兜底仅在 /proc/self/maps 确认的已映射 [heap] 范围内降序扫描，绝不碰空洞页 */
    uint32_t h_start = 0u, h_end = 0u;
    if (find_heap_range(&h_start, &h_end) && h_end > h_start + 0x200u) {
        uint32_t top = (h_end - 0x400u) & ~3u;
        for (uint32_t p = top; p >= h_start + 4u; p -= 4u) {
            if (rd32(p, 0u) == vtv && rd32(p, 0x28u) == sec_vtv) {
                uint32_t idx = rd32(p, 0x17Cu);
                if (idx <= 11u) {
                    s_mtf.cached_fn_view = p;
                    return p;
                }
            }
        }
    }
    return 0u;
}

static void step_fn_action(uint32_t view_fn, int action, void (*fn_action)(uint32_t, int))
{
    wr8(view_fn, 0x221u, 1u);
    wr8(view_fn, 0x3B4u, 0u);
    wr8(view_fn, 0x230u, 0u);
    wr8(view_fn, 0x231u, 0u);
    fn_action(view_fn, action);
}

static void handle_fn_touch(void *system_ptr, uint32_t mouse)
{
    refresh_dynamic_bases();
    uint32_t lib = s_mtf.lib_base;
    if (!lib) {
        return;
    }

    int16_t x = 0, y = 0;
    uint32_t sys_addr = system_ptr ? (uint32_t)(uintptr_t)system_ptr : (lib + MTF_OFF_SYSTEM_ADDR);
    void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) =
        (void (*)(uint32_t, unsigned, int16_t *, int16_t *))(uintptr_t)(lib + MTF_OFF_GET_POS);
    get_pos(sys_addr, mouse, &x, &y);

    if (x == 32767 || y == 32767) {
        s_mtf.last_err = 99u;
        s_mtf.press_valid = false;
        return;
    }

    if (s_mtf.press_valid) {
        int dx = (int)x - (int)s_mtf.press_x;
        int dy = (int)y - (int)s_mtf.press_y;
        if (dx >= -25 && dx <= 25 && dy >= -25 && dy <= 25) {
            x = s_mtf.press_x;
            y = s_mtf.press_y;
        }
    }
    s_mtf.press_valid = false;

    int tile = zvp_menu_touch_fn_tile_index(x, y);
    if (tile < 0) {
        mtf_diagf("[mtf] fn_cancel pt=(%d,%d) key=0x%x", (int)x, (int)y, (unsigned)MTF_EVT_KEY_FN);
        push_key_click(MTF_EVT_KEY_FN);
        s_mtf.last_action = ZVP_MTF_ACT_FN_CANCEL;
        s_mtf.events_handled++;
        return;
    }

    uint32_t view_fn = find_fn_menu_view();
    if (!view_fn || !s_mtf.view4_base) {
        s_mtf.last_err = 301u;
        mtf_diagf("[mtf] fn err=301 pt=(%d,%d) tile=%d v4=0x%x fn=0x%x",
                  (int)x, (int)y, tile, (unsigned)s_mtf.view4_base, (unsigned)view_fn);
        log_vm_snapshot("fn_301", s_mtf.view4_base ? (s_mtf.view4_base + MTF_OFF_VTV_VIEW_FN) : 0u);
        return;
    }

    /* 仅当处于 2x6 瓷砖主菜单态 ([view_fn+0x398] == 1) 时执行格间移动/Decide；
     * 若处于二级选项条/连续滑块子界面 (state 2/3)，避免向后台网格强发切格或 Decide。 */
    uint32_t fn_state = rd32(view_fn, 0x398u);
    if (!zvp_menu_touch_is_fn_grid_state(fn_state)) {
        s_mtf.last_err = 302u;
        mtf_diagf("[mtf] fn err=302 pt=(%d,%d) tile=%d fn=0x%x st=%u",
                  (int)x, (int)y, tile, (unsigned)view_fn, (unsigned)fn_state);
        return;
    }

    uint32_t target_idx = (uint32_t)tile;
    uint32_t cur_idx = rd32(view_fn, 0x17Cu);
    if (cur_idx > 11u) {
        cur_idx = 0u;
    }

    uint32_t v4 = s_mtf.view4_base;
    void (*fn_action)(uint32_t, int) =
        (void (*)(uint32_t, int))(uintptr_t)(v4 + MTF_OFF_FN_ACTION);

    uint8_t focus_active = rd8(view_fn, 0x221u);
    if (focus_active && cur_idx == target_idx) {
        mtf_diagf("[mtf] fn_enter pt=(%d,%d) tile=%u fn=0x%x st=%u",
                  (int)x, (int)y, (unsigned)target_idx, (unsigned)view_fn, (unsigned)fn_state);
        step_fn_action(view_fn, 4, fn_action); /* DECIDE */
        s_mtf.last_action = ZVP_MTF_ACT_FN_ENTER;
        s_mtf.events_handled++;
        return;
    }

    if (!focus_active) {
        wr8(view_fn, 0x221u, 1u);
        wr8(view_fn, 0x3B4u, 0u);
        void (*show_cursor)(uint32_t) =
            (void (*)(uint32_t))(uintptr_t)(v4 + MTF_OFF_FN_SHOW_CURSOR);
        void (*update_visual)(uint32_t) =
            (void (*)(uint32_t))(uintptr_t)(v4 + MTF_OFF_FN_UPDATE_TILE);
        show_cursor(view_fn);
        update_visual(view_fn);
    }

    int dir_act = 1;
    int steps = zvp_menu_touch_fn_ring_steps(cur_idx, target_idx, &dir_act);
    mtf_diagf("[mtf] fn_sel pt=(%d,%d) tile=%u cur=%u foc=%u steps=%d dir=%d fn=0x%x",
              (int)x, (int)y, (unsigned)target_idx, (unsigned)cur_idx,
              (unsigned)focus_active, steps, dir_act, (unsigned)view_fn);
    for (int k = 0; k < steps; k++) {
        if (rd32(view_fn, 0x17Cu) == target_idx) {
            break;
        }
        step_fn_action(view_fn, dir_act, fn_action);
    }
    s_mtf.last_action = ZVP_MTF_ACT_FN_SELECT;
    s_mtf.events_handled++;
}

static uint64_t mtf_now_ms(void)
{
#ifdef SYS_clock_gettime
    uint32_t ts[2] = { 0u, 0u }; /* 32-bit ARM EABI struct timespec，规避 __clock_gettime64 对齐偏移 */
    if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts) == 0) {
        return (uint64_t)ts[0] * 1000u + (uint64_t)(ts[1] / 1000000u);
    }
#endif
    return 0u;
}

static bool read_msg_xy(const void *message, int16_t *out_x, int16_t *out_y)
{
    if (!message || !out_x || !out_y) {
        return false;
    }
    const uint8_t *m = (const uint8_t *)message;
    int16_t x = 0, y = 0;
    memcpy(&x, m + 22u, sizeof(x));
    memcpy(&y, m + 24u, sizeof(y));
    if (x == 32767 || y == 32767) {
        return false;
    }
    *out_x = x;
    *out_y = y;
    return true;
}

static void handle_playback_move(const void *message)
{
    refresh_dynamic_bases();
    uint32_t view2 = s_mtf.view2_base;
    if (!s_mtf.lib_base || !view2) {
        return;
    }
    int16_t x = 0, y = 0;
    if (!read_msg_xy(message, &x, &y)) {
        return;
    }
    if (s_mtf.press_valid) {
        int tr_x = iabs_val((int)x - (int)s_mtf.press_x);
        int tr_y = iabs_val((int)y - (int)s_mtf.press_y);
        int tr = (tr_x > tr_y) ? tr_x : tr_y;
        if (tr > s_mtf.pb_max_travel) {
            s_mtf.pb_max_travel = tr;
        }
    }

    int (*get_fn_active)(void) =
        (int (*)(void))(uintptr_t)(view2 + MTF_OFF_FN_EXISTENCE);
    if (get_fn_active && get_fn_active()) {
        return;
    }

    uint32_t zoom_view = get_topmost_pb_view(view2 + MTF_OFF_VTV_ZOOM_PB);
    uint32_t zoom_st = zoom_view ? rd32(zoom_view, 4u) : 0u;
    if (!zoom_view || (zoom_st != 3u && zoom_st != 4u) || !s_mtf.press_valid) {
        return;
    }

    s_mtf.pb_accum_dx += (int)x - (int)s_mtf.pb_move_last_x;
    s_mtf.pb_accum_dy += (int)y - (int)s_mtf.pb_move_last_y;
    s_mtf.pb_move_last_x = x;
    s_mtf.pb_move_last_y = y;

    int pan_dir = zvp_menu_touch_zoom_pan_step(&s_mtf.pb_accum_dx,
                                               &s_mtf.pb_accum_dy,
                                               MTF_PB_PAN_STEP_PX);
    if (pan_dir >= 0 && pan_dir <= 3) {
        void (*zoom_action)(uint32_t, int) =
            (void (*)(uint32_t, int))(uintptr_t)(view2 + MTF_OFF_ZOOM_ACTION);
        /* ViewZoomPb::slot73 act 6=UP(0), 7=DOWN(1), 8=LEFT(2), 9=RIGHT(3) */
        zoom_action(zoom_view, 6 + pan_dir);
        s_mtf.pb_pan_moved = true;
        s_mtf.last_action = ZVP_MTF_ACT_PB_PAN;
        s_mtf.events_handled++;
    }
}

static void handle_playback_release(void *system_ptr, uint32_t mouse, const void *message)
{
    uint32_t lib = s_mtf.lib_base;
    uint32_t view2 = s_mtf.view2_base;
    if (!lib || !view2) {
        return;
    }

    int16_t x = 0, y = 0;
    if (!read_msg_xy(message, &x, &y)) {
        uint32_t sys_addr = system_ptr ? (uint32_t)(uintptr_t)system_ptr : (lib + MTF_OFF_SYSTEM_ADDR);
        void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) =
            (void (*)(uint32_t, unsigned, int16_t *, int16_t *))(uintptr_t)(lib + MTF_OFF_GET_POS);
        get_pos(sys_addr, mouse, &x, &y);
    }

    bool has_press = s_mtf.press_valid;
    int dx = has_press ? ((int)x - (int)s_mtf.press_x) : 0;
    int dy = has_press ? ((int)y - (int)s_mtf.press_y) : 0;
    int max_travel = s_mtf.pb_max_travel;
    if (has_press) {
        int rel_tr = (iabs_val(dx) > iabs_val(dy)) ? iabs_val(dx) : iabs_val(dy);
        if (rel_tr > max_travel) {
            max_travel = rel_tr;
        }
    }
    bool pan_moved = s_mtf.pb_pan_moved;
    s_mtf.press_valid = false;
    s_mtf.pb_pan_moved = false;

    if (x == 32767 || y == 32767) {
        return;
    }

    uint32_t zoom_view = get_topmost_pb_view(view2 + MTF_OFF_VTV_ZOOM_PB);
    uint64_t now_ms = mtf_now_ms();
    uint32_t dt_ms = (now_ms >= s_mtf.pb_last_tap_ms) ? (uint32_t)(now_ms - s_mtf.pb_last_tap_ms) : 0u;
    bool is_dtap = !pan_moved && zvp_menu_touch_is_double_tap(
        dt_ms, x, y, s_mtf.pb_last_tap_x, s_mtf.pb_last_tap_y,
        s_mtf.pb_last_tap_valid, max_travel);

    if (zoom_view) {
        uint32_t zoom_st = rd32(zoom_view, 4u);
        if (pan_moved) {
            s_mtf.pb_last_tap_valid = false;
            return;
        }
        if (is_dtap) {
            mtf_diagf("[mtf] zoom_rel: zoom=0x%x st=%u dt=1", (unsigned)zoom_view, (unsigned)zoom_st);
            if (zoom_st == 3u || zoom_st == 4u) {
                void (*zoom_action)(uint32_t, int) =
                    (void (*)(uint32_t, int))(uintptr_t)(view2 + MTF_OFF_ZOOM_ACTION);
                mtf_diagf("[mtf] pre_zoom12 zoom=0x%x st=%u", (unsigned)zoom_view, (unsigned)zoom_st);
                zoom_action(zoom_view, 12); /* ViewZoomPb::slot73 act 12 (closeView) 安全退出放大回单图 */
                mtf_diagf("[mtf] post_zoom12");
                s_mtf.last_action = ZVP_MTF_ACT_PB_ZOOM_OUT;
                s_mtf.events_handled++;
            }
            s_mtf.pb_last_tap_valid = false;
            return;
        }
        if (max_travel <= 20) {
            s_mtf.pb_last_tap_ms = now_ms;
            s_mtf.pb_last_tap_x = x;
            s_mtf.pb_last_tap_y = y;
            s_mtf.pb_last_tap_valid = true;
        } else {
            s_mtf.pb_last_tap_valid = false;
        }
        return;
    }

    uint32_t pb_view = get_topmost_pb_view(view2 + MTF_OFF_VTV_SINGLE_PB);
    if (!pb_view) {
        if (has_press && (iabs_val(dx) >= 48 || is_dtap)) {
            log_vm_snapshot("pb_miss", view2 + MTF_OFF_VTV_SINGLE_PB);
        }
        s_mtf.pb_last_tap_valid = false;
        return;
    }

    uint32_t pb_st = rd32(pb_view, 4u);
    zvp_mtf_gesture_t swipe = zvp_menu_touch_classify_pb_swipe(dx, dy, max_travel, has_press);
    int pb_swipe_act = zvp_menu_touch_pb_swipe_action(swipe);
    mtf_diagf("[mtf] pb_rel: p=(%d,%d) r=(%d,%d) dx=%d dy=%d tr=%d hp=%d pb=0x%x st=%u sw=%d act=%d dt=%d",
              (int)s_mtf.press_x, (int)s_mtf.press_y, (int)x, (int)y,
              dx, dy, max_travel, has_press ? 1 : 0, (unsigned)pb_view, (unsigned)pb_st,
              (int)swipe, pb_swipe_act, is_dtap ? 1 : 0);
    void (*pb_action)(uint32_t, int) =
        (void (*)(uint32_t, int))(uintptr_t)(view2 + MTF_OFF_PB_ACTION);
    if (pb_swipe_act > 0) {
        if (pb_st == 3u || pb_st == 5u) {
            pb_action(pb_view, pb_swipe_act); /* 同步执行 ViewSinglePb::slot73 act 14(下一张)/12(上一张) */
            s_mtf.last_action = (swipe == ZVP_MTF_GESTURE_SWIPE_LEFT) ? ZVP_MTF_ACT_PB_NEXT : ZVP_MTF_ACT_PB_PREV;
            s_mtf.events_handled++;
        }
        s_mtf.pb_last_tap_valid = false;
        return;
    }

    if (is_dtap) {
        /* 仅在 ViewSinglePb::slot70 实证支持放大与切图的主播放态 (state 3/5/8) 调用 act 23 */
        log_vm_snapshot("pb_dtap", view2 + MTF_OFF_VTV_SINGLE_PB);
        if (pb_st == 3u || pb_st == 5u || pb_st == 8u) {
            mtf_diagf("[mtf] pre_act23 pb=0x%x st=%u", (unsigned)pb_view, (unsigned)pb_st);
            pb_action(pb_view, 23);
            mtf_diagf("[mtf] post_act23");
            s_mtf.last_action = ZVP_MTF_ACT_PB_ZOOM_IN;
            s_mtf.events_handled++;
        }
        s_mtf.pb_last_tap_valid = false;
        return;
    }

    if (max_travel <= 20) {
        s_mtf.pb_last_tap_ms = now_ms;
        s_mtf.pb_last_tap_x = x;
        s_mtf.pb_last_tap_y = y;
        s_mtf.pb_last_tap_valid = true;
    } else {
        s_mtf.pb_last_tap_valid = false;
    }
}

__attribute__((visibility("hidden")))
uint32_t zvp_mtf_hook_press(void *system, void *message)
{
    if (!s_mtf.hooks_installed) {
        return zvp_mtf_orig_press(system, message);
    }
    __sync_fetch_and_add(&s_mtf.inflight, 1u);
    uint32_t result = zvp_mtf_orig_press(system, message);
    bool active = s_mtf.enabled &&
                  (!s_mtf.ops.should_handle_fn || s_mtf.ops.should_handle_fn());
    if (active && message && s_mtf.lib_base) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u) {
            int16_t px = 0, py = 0;
            uint32_t sys_addr = system ? (uint32_t)(uintptr_t)system : (s_mtf.lib_base + MTF_OFF_SYSTEM_ADDR);
            void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) =
                (void (*)(uint32_t, unsigned, int16_t *, int16_t *))(uintptr_t)(s_mtf.lib_base + MTF_OFF_GET_POS);
            get_pos(sys_addr, mouse, &px, &py);
            if (px != 32767 && py != 32767) {
                s_mtf.press_x = px;
                s_mtf.press_y = py;
                s_mtf.press_valid = true;
                s_mtf.pb_move_last_x = px;
                s_mtf.pb_move_last_y = py;
                s_mtf.pb_accum_dx = 0;
                s_mtf.pb_accum_dy = 0;
                s_mtf.pb_max_travel = 0;
                s_mtf.pb_pan_moved = false;
            }
        }
    }
    __sync_fetch_and_sub(&s_mtf.inflight, 1u);
    return result;
}

__attribute__((visibility("hidden")))
uint32_t zvp_mtf_hook_move(void *system, void *message)
{
    if (!s_mtf.hooks_installed) {
        return zvp_mtf_orig_move(system, message);
    }
    __sync_fetch_and_add(&s_mtf.inflight, 1u);
    uint32_t result = zvp_mtf_orig_move(system, message);
    bool active = s_mtf.enabled &&
                  (!s_mtf.ops.should_handle_fn || s_mtf.ops.should_handle_fn());
    if (active && message && s_mtf.lib_base && s_mtf.view2_base) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u) {
            handle_playback_move(message);
        }
    }
    __sync_fetch_and_sub(&s_mtf.inflight, 1u);
    return result;
}

__attribute__((visibility("hidden")))
uint32_t zvp_mtf_hook_release(void *system, void *message)
{
    if (!s_mtf.hooks_installed) {
        return zvp_mtf_orig_release(system, message);
    }
    __sync_fetch_and_add(&s_mtf.inflight, 1u);
    uint32_t result = zvp_mtf_orig_release(system, message);
    bool active = s_mtf.enabled &&
                  (!s_mtf.ops.should_handle_fn || s_mtf.ops.should_handle_fn());
    if (active && message && s_mtf.lib_base && s_mtf.view2_base) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u) {
            int (*get_fn_active)(void) =
                (int (*)(void))(uintptr_t)(s_mtf.view2_base + MTF_OFF_FN_EXISTENCE);
            if (get_fn_active && get_fn_active()) {
                handle_fn_touch(system, mouse);
            } else {
                s_mtf.cached_fn_view = 0u;
                if (!handle_menu_touch(system, mouse)) {
                    handle_playback_release(system, mouse, message);
                }
            }
            s_mtf.press_valid = false;
            s_mtf.pb_pan_moved = false;
        }
    }
    __sync_fetch_and_sub(&s_mtf.inflight, 1u);
    return result;
}

static void encode_thumb_abs_branch(uint8_t out[12], uintptr_t target)
{
    /* ldr.w pc, [pc, #0]; .word target; nop; nop */
    uint32_t tgt = (uint32_t)target | 1u;
    out[0] = 0xDFu; out[1] = 0xF8u; out[2] = 0x00u; out[3] = 0xF0u;
    memcpy(out + 4, &tgt, 4u);
    out[8] = 0x00u; out[9] = 0xBFu; out[10] = 0x00u; out[11] = 0xBFu;
}

static int install_mtf_inline_hooks(void)
{
    if (!s_mtf.initialized || !s_mtf.ops.find_module_base ||
        !s_mtf.ops.read_mem || !s_mtf.ops.write_mem) {
        return -1;
    }
    if (s_mtf.hooks_installed) {
        return 0;
    }

    refresh_dynamic_bases();
    if (!s_mtf.lib_base || !s_mtf.view2_base || !s_mtf.caution_base) {
        zvp_logf("[mtf] 跳过安装: 关键库基址缺失 (libObj=0x%x view2=0x%x caution=0x%x)",
                 (unsigned)s_mtf.lib_base, (unsigned)s_mtf.view2_base, (unsigned)s_mtf.caution_base);
        return -1;
    }

    uintptr_t rel_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_REL);
    uintptr_t prs_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_PRS);
    uintptr_t mov_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_MOV);

    uint8_t probe_rel[12], probe_prs[12], probe_mov[12];
    if (s_mtf.ops.read_mem(rel_addr, probe_rel, sizeof(probe_rel)) != 0 ||
        s_mtf.ops.read_mem(prs_addr, probe_prs, sizeof(probe_prs)) != 0 ||
        s_mtf.ops.read_mem(mov_addr, probe_mov, sizeof(probe_mov)) != 0) {
        zvp_logf("[mtf] 跳过安装: 读取 libObj 序言失败");
        return -1;
    }

    /* Fail-Closed 校验：12 字节序言不匹配绝对拒绝写入 */
    if (memcmp(probe_rel, k_orig_rel, sizeof(k_orig_rel)) != 0 ||
        memcmp(probe_prs, k_orig_prs, sizeof(k_orig_prs)) != 0 ||
        memcmp(probe_mov, k_orig_mov, sizeof(k_orig_mov)) != 0) {
        zvp_logf("[mtf] 序言校验失配，安全跳过安装 (rel=%02x%02x prs=%02x%02x mov=%02x%02x)",
                 probe_rel[0], probe_rel[1], probe_prs[0], probe_prs[1],
                 probe_mov[0], probe_mov[1]);
        return -1;
    }

    uint32_t rel_resume = (uint32_t)(rel_addr + 12u) | 1u;
    uint32_t prs_resume = (uint32_t)(prs_addr + 12u) | 1u;
    uint32_t mov_resume = (uint32_t)(mov_addr + 12u) | 1u;
    if (s_mtf.ops.write_mem((uintptr_t)&zvp_mtf_rel_resume_slot, &rel_resume, sizeof(rel_resume)) != 0 ||
        s_mtf.ops.write_mem((uintptr_t)&zvp_mtf_prs_resume_slot, &prs_resume, sizeof(prs_resume)) != 0 ||
        s_mtf.ops.write_mem((uintptr_t)&zvp_mtf_mov_resume_slot, &mov_resume, sizeof(mov_resume)) != 0) {
        zvp_logf("[mtf] 跳板复原槽写入失败");
        return -1;
    }

    uint8_t br_rel[12], br_prs[12], br_mov[12];
    encode_thumb_abs_branch(br_rel, (uintptr_t)&zvp_mtf_hook_release);
    encode_thumb_abs_branch(br_prs, (uintptr_t)&zvp_mtf_hook_press);
    encode_thumb_abs_branch(br_mov, (uintptr_t)&zvp_mtf_hook_move);

    if (s_mtf.ops.write_mem(rel_addr, br_rel, sizeof(br_rel)) != 0 ||
        s_mtf.ops.write_mem(prs_addr, br_prs, sizeof(br_prs)) != 0 ||
        s_mtf.ops.write_mem(mov_addr, br_mov, sizeof(br_mov)) != 0) {
        /* 如仅写了一部分则立刻全量回滚 */
        (void)s_mtf.ops.write_mem(rel_addr, k_orig_rel, sizeof(k_orig_rel));
        (void)s_mtf.ops.write_mem(prs_addr, k_orig_prs, sizeof(k_orig_prs));
        (void)s_mtf.ops.write_mem(mov_addr, k_orig_mov, sizeof(k_orig_mov));
        zvp_logf("[mtf] 内联分支补丁写入失败，已回滚");
        return -1;
    }

    __sync_synchronize();
    s_mtf.hooks_installed = true;

    mtf_diagf("[mtf] 原厂菜单/Fn/回放触控激活成功: libObj=0x%x view2=0x%x caution=0x%x view4=0x%x",
              (unsigned)s_mtf.lib_base, (unsigned)s_mtf.view2_base,
              (unsigned)s_mtf.caution_base, (unsigned)s_mtf.view4_base);
    return 0;
}

int zvp_menu_touch_init(const zvp_menu_touch_ops_t *ops)
{
    if (s_mtf.initialized) {
        return s_mtf.hooks_installed ? 0 : -1;
    }
    if (!ops || !ops->find_module_base || !ops->read_mem || !ops->write_mem) {
        return -1;
    }

    memset(&s_mtf, 0, sizeof(s_mtf));
    s_mtf.ops = *ops;
    s_mtf.enabled = true;
    s_mtf.initialized = true;
    return install_mtf_inline_hooks();
}

void zvp_menu_touch_set_enabled(bool enabled)
{
    if (enabled && s_mtf.initialized && !s_mtf.hooks_installed) {
        if (install_mtf_inline_hooks() != 0) {
            s_mtf.enabled = false;
            return;
        }
    }
    s_mtf.enabled = enabled;
}

bool zvp_menu_touch_is_enabled(void)
{
    return s_mtf.enabled;
}

void zvp_menu_touch_uninstall(void)
{
    s_mtf.enabled = false;
    if (!s_mtf.hooks_installed || !s_mtf.lib_base || !s_mtf.ops.write_mem) {
        return;
    }
    uintptr_t rel_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_REL);
    uintptr_t prs_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_PRS);
    uintptr_t mov_addr = (uintptr_t)(s_mtf.lib_base + MTF_OFF_HOOK_MOV);
    s_mtf.hooks_installed = false;
    __sync_synchronize();
    (void)s_mtf.ops.write_mem(rel_addr, k_orig_rel, sizeof(k_orig_rel));
    (void)s_mtf.ops.write_mem(prs_addr, k_orig_prs, sizeof(k_orig_prs));
    (void)s_mtf.ops.write_mem(mov_addr, k_orig_mov, sizeof(k_orig_mov));
    zvp_logf("[mtf] 已安全卸载原厂菜单/Fn/回放触控内联钩子");
}

void zvp_menu_touch_get_stats(zvp_menu_touch_stats_t *out_stats)
{
    if (!out_stats) {
        return;
    }
    out_stats->hooks_installed = s_mtf.hooks_installed;
    out_stats->enabled = s_mtf.enabled;
    out_stats->last_action = s_mtf.last_action;
    out_stats->last_err = s_mtf.last_err;
    out_stats->events_handled = s_mtf.events_handled;
    out_stats->libobj_base = (uintptr_t)s_mtf.lib_base;
    out_stats->view2_base = (uintptr_t)s_mtf.view2_base;
    out_stats->view4_base = (uintptr_t)s_mtf.view4_base;
    out_stats->caution_base = (uintptr_t)s_mtf.caution_base;
}

void zvp_menu_touch_cache_bases(uintptr_t (*find_module_base)(const char *soname))
{
    if (!find_module_base) {
        return;
    }
    /* libObj.so 必须一并缓存：get_view_mgr() 解析 pViewManager 时以它为兜底基准，
     * 而回放对焦框的单图预览判定需要在原厂菜单触控关闭时也能工作。 */
    if (!s_mtf.lib_base) {
        s_mtf.lib_base = (uint32_t)find_module_base("libObj.so");
    }
    if (!s_mtf.view2_base) {
        s_mtf.view2_base = (uint32_t)find_module_base("viewUnified2.so");
    }
}

/* 判断某个视图对象是否正是 ViewManager 图层栈最顶层「活跃」图层上的视图。
 * target 既可能是 layer 条目里的 wrap，也可能是 wrap 内层对象（见 match_view_vtv）。
 *
 * 关键点：删图确认框（ViewDeleteThis4Single / ViewCaution）关闭后，它的图层槽位
 * 往往仍留在 layers_arr 高层，但视图已处于非激活态（`[view+4] == 0`）。
 * 旧实现「遇到第一个非空 wrap 就直接判否」会被这种残留槽位永久挡住，
 * 表现为删掉一张图后对焦框再也不出现，必须退出重进回放。
 * 现在改为逐层归类后交给纯逻辑判定：残留层跳过，只认第一个真正活跃的图层。 */
static bool is_topmost_layer_view(uint32_t target)
{
    uint32_t vm = get_view_mgr();
    if (!vm || !is_valid_ptr(target)) {
        return false;
    }
    int cnt = (int)rd32(vm, 0u);
    uint32_t entries = rd32(vm, 0x20u);
    uint32_t layer_mgr = rd32(vm, 0x14u);
    uint32_t layers_arr = rd32(vm, 0x68u);
    int num_layers = is_valid_ptr(layer_mgr) ? (int)rd32(layer_mgr, 0u) : 0;
    if (cnt <= 0 || cnt > 128 || !is_valid_ptr(entries) ||
        num_layers <= 0 || num_layers > 64 || !is_valid_ptr(layers_arr)) {
        return false;
    }

    uint8_t roles[64];
    for (int l = 0; l < num_layers; ++l) {
        roles[l] = (uint8_t)ZVP_MTF_LAYER_SKIP;
        uint32_t lnode = rd32(layers_arr, (uint32_t)l * 4u);
        if (!is_valid_ptr(lnode)) {
            continue;
        }
        int cur_idx = (int)rd32(lnode, 0u);
        if (cur_idx < 0 || cur_idx >= cnt) {
            continue;
        }
        uint32_t vwrap = rd32(entries + (uint32_t)cur_idx * 16u, 4u);
        if (!is_valid_ptr(vwrap)) {
            continue;
        }
        uint32_t inner = rd32(vwrap, 0x18u);
        /* 目标视图本身：不做激活判定，避免把「正在显示但 [view+4] 语义不同」
         * 的预览视图误杀；它是否被遮挡只看上面还有没有活跃层。 */
        if (vwrap == target || (is_valid_ptr(inner) && inner == target)) {
            roles[l] = (uint8_t)ZVP_MTF_LAYER_TARGET;
            continue;
        }
        /* wrap 与内层都报非激活才认定是残留层（保守：任一报活跃就当遮挡，
         * 宁可少画框也不把框画到菜单/网格上面）。 */
        uint32_t st = rd32(vwrap, 4u);
        uint32_t ist = is_valid_ptr(inner) ? rd32(inner, 4u) : 0u;
        if (st == 0u && ist == 0u) {
            continue;   /* 保持 SKIP */
        }
        roles[l] = (uint8_t)ZVP_MTF_LAYER_ACTIVE;
    }
    return zvp_mtf_resolve_top_layer(roles, num_layers) == ZVP_MTF_LAYER_TARGET;
}

bool zvp_menu_touch_is_single_pb_preview(void)
{
    uint32_t v2 = s_mtf.view2_base;
    if (!v2) {
        return false;
    }
    uint32_t single_vtv = v2 + MTF_OFF_VTV_SINGLE_PB;
    /* get_topmost_pb_view() 已经处理了「放大 / 原生菜单在上方 → 返回 0」，
     * 这里再补一道最顶层校验，把网格与索引视图也排除掉。 */
    int miss = MTF_PB_MISS_NONE;
    uint32_t hit = get_topmost_pb_view_ex(single_vtv, &miss);
    bool layered = (hit != 0u);
    bool topmost_is_pb = false;
    bool view_alive = false;

    if (layered) {
        topmost_is_pb = is_topmost_layer_view(hit);
        view_alive = true;
        /* 健康基线：正常进入单图预览时打一份整栈快照，便于日后回归时对比。 */
        static uint32_t s_ok_logs = 0u;
        if (topmost_is_pb && s_ok_logs < 1u) {
            s_ok_logs++;
            log_vm_snapshot("pb_ok", single_vtv);
        }
    } else {
        /* 只有「扫完图层没命中」才值得走回退分支：此时 ViewSinglePb 多半是被
         * 容器视图重新挂载（删图后实测：layer cur_idx 变 -1、pb 槽位仍在
         * entries[14] 且虚表不变）。先确认视图还活着，再让纯逻辑去比对原厂状态。 */
        if (miss == MTF_PB_MISS_NOTFOUND) {
            view_alive = (find_active_view_by_vtv(single_vtv, 0u) != 0u);
        }
    }

    int pb_base = -1;
    int menu_st = -1;
    int caution_st = -1;
    bool pb_open = false;
    if (!layered && miss == MTF_PB_MISS_NOTFOUND) {
        /* 只在回退分支查原厂状态：其余原因（结构异常/菜单/放大）已有明确结论，
         * 不必为每帧多付三次 dlsym 调用。 */
        pb_base = mtf_query_view_pb_base();
        menu_st = mtf_query_menu_existence();
        caution_st = mtf_query_caution_mode();
        pb_open = mtf_query_is_playback_open();
    }

    bool visible = zvp_mtf_pb_preview_visible(layered, topmost_is_pb,
                                              (zvp_mtf_pb_miss_t)miss, pb_base,
                                              menu_st > 0, caution_st > 0, pb_open);
    if (visible && !layered && !view_alive) {
        /* 回退分支的额外硬门：视图对象已销毁（典型是退出回放/删最后一张）
         * 时原厂 pbBase 会滞后一帧，不能凭它画框。 */
        visible = false;
    }

    /* 路径跳变日志：删图后到底靠哪条判据恢复，日志里一行可判。 */
    {
        int path = !visible ? 0 : (layered ? 1 : 2);
        static int s_last_path = -1;
        if (__atomic_exchange_n(&s_last_path, path, __ATOMIC_ACQ_REL) != path) {
            if (path == 2) {
                mtf_diagf("[mtf] pb_recover by=pbBase pbBase=%d menu=%d caution=%d "
                          "pbopen=%d alive=%d", pb_base, menu_st, caution_st,
                          pb_open ? 1 : 0, view_alive ? 1 : 0);
            } else {
                mtf_diagf("[mtf] pb_vis path=%s miss=%d top=%d",
                          path ? "layer" : "hidden", miss, topmost_is_pb ? 1 : 0);
            }
        }
    }
    return visible;
}

bool zvp_menu_touch_is_fn_open_fast(void)
{
    uint32_t v2 = s_mtf.view2_base;
    if (!v2) {
        return false;
    }
    int (*get_fn_active)(void) = (int (*)(void))(uintptr_t)(v2 + MTF_OFF_FN_EXISTENCE);
    return get_fn_active ? (get_fn_active() != 0) : false;
}

#else

static bool s_host_mtf_enabled = true;

int zvp_menu_touch_init(const zvp_menu_touch_ops_t *ops)
{
    (void)ops;
    return 0;
}

void zvp_menu_touch_set_enabled(bool enabled)
{
    s_host_mtf_enabled = enabled;
}

bool zvp_menu_touch_is_enabled(void)
{
    return s_host_mtf_enabled;
}

void zvp_menu_touch_uninstall(void)
{
    s_host_mtf_enabled = false;
}

void zvp_menu_touch_get_stats(zvp_menu_touch_stats_t *out_stats)
{
    if (!out_stats) return;
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->enabled = s_host_mtf_enabled;
}

void zvp_menu_touch_cache_bases(uintptr_t (*find_module_base)(const char *soname))
{
    (void)find_module_base;
}

bool zvp_menu_touch_is_fn_open_fast(void)
{
    return false;
}

bool zvp_menu_touch_is_single_pb_preview(void)
{
    return false;
}

#endif
