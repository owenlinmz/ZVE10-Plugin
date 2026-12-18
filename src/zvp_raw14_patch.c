#include "zvp_raw14_patch.h"
#include "zvp_core.h"
#include "hal/zvp_hal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * RAW 位深运行期补丁
 *
 * 相机侧事实（2.03 固件 / IMX284）：
 *  - img_mode 0x37 (SGC idx1) 原厂 14-bit：机械单拍
 *  - img_mode 0x68 (SGC idx2) 原厂 12-bit：机械连拍/包围
 *  - img_mode 0x44 (SGC idx10)/0x4e (SGC idx3) 原厂 12-bit：静音单拍/连拍
 *  - ARW SubIFD 的 BitsPerSample / WhiteLevel 由 [state+0x9d0] 决定，
 *    该标志在每次拍摄开始由 0x638f6e4e 清 0，随后由状态机各分支置 1。
 *
 * 补丁思路：
 *  1) idx2 源记录 + 运行期 SGC 表项 enob 0x0c->0x0e、u28 0->0x5e8，
 *     让 0x68 真正按 14-bit 读出；
 *  2) 把「置 0x9d0=1」的公共尾改成 0x6390b3a6 助手（末尾 pop 改为 b 0x374），
 *     机械连拍/包围的两条路径改为直接写 img_mode 后跳助手，
 *     **不再依赖机械单拍分支尾部的置位**，从而两者可以独立开关；
 *  3) 机械单拍的 12-bit 选项只需把 0x6390b348 的置位指令换成 NOP；
 *  4) 0x6390b26c 的 36 字节钩子按 0x44/0x4e 分别置位，生成 4 个变体，
 *     静音单拍与静音连拍/包围可以独立开关；
 *  5) 0x6390b3c6/0x3e2 的路径 B 补丁跟随「任一连拍/包围 14-bit」启用。
 * ========================================================================== */

#define RAW14P_AVCAM_PA_BASE    0x035C6000u
#define RAW14P_PA_OFFSET        0x60000000u
#define RAW14P_ORIL_MAGIC_0     0xEA00000Au
#define RAW14P_ORIL_MAGIC_1     0x4C49524Fu /* "ORIL" */
#define RAW14P_ORIL_VERSION     0x00000004u
#define RAW14P_ORIL_DATA_VA     0x64560700u
#define RAW14P_ORIL_DATA_SZ     0x000D7A20u

#define RAW14P_OBJ_VMA          0x6426B384u
#define RAW14P_OBJ_VPTR_EXPECT  0x64588E88u
#define RAW14P_SGC_IDX          2u
#define RAW14P_SGC_ENTRY_STRIDE 0x30u
#define RAW14P_SGC_COUNT_EXPECT 23u

#define RAW14P_SRC_REC_VMA      0x63E779A8u
#define RAW14P_SRC_ENOB_OFF     0x15u
#define RAW14P_SRC_U32_OFF      0x1Cu
#define RAW14P_ENOB_STOCK       0x0Cu
#define RAW14P_ENOB_PATCHED     0x0Eu
#define RAW14P_U32_PATCHED      0x000005E8u

/* 0x6390b26c 起 36 字节静音置位钩子 */
#define RAW14P_SILENT_VMA       0x6390B26Cu
#define RAW14P_SILENT_LEN       36u

#define RAW14P_SITE_BYTES       40u
#define RAW14P_MAX_VARIANTS     3u
#define RAW14P_MAX_SITES        10u

typedef struct raw14p_site {
    uint32_t pa;
    uint8_t  len;
    uint8_t  variant_count;
    uint8_t  choice;                              /* 0 = 原厂字节, n = variants[n-1] */
    uint8_t  stock[RAW14P_SITE_BYTES];
    uint8_t  variants[RAW14P_MAX_VARIANTS][RAW14P_SITE_BYTES];
    const char *name;
} raw14p_site_t;

static bool     s_applied;
static uint32_t s_live_entry_pa;

static uint32_t raw14p_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void raw14p_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static bool raw14p_verify_oril(void)
{
    uint8_t hdr[0xC0];
    if (zvp_hal_phys_read(RAW14P_AVCAM_PA_BASE, hdr, sizeof(hdr)) != 0) {
        return false;
    }
    return raw14p_rd32(hdr + 0x00u) == RAW14P_ORIL_MAGIC_0 &&
           raw14p_rd32(hdr + 0x04u) == RAW14P_ORIL_MAGIC_1 &&
           raw14p_rd32(hdr + 0x08u) == RAW14P_ORIL_VERSION &&
           raw14p_rd32(hdr + 0xB8u) == RAW14P_ORIL_DATA_VA &&
           raw14p_rd32(hdr + 0xBCu) == RAW14P_ORIL_DATA_SZ;
}

static bool raw14p_resolve_live_entry(void)
{
    uint8_t obj[0x440];
    if (zvp_hal_phys_read(RAW14P_OBJ_VMA - RAW14P_PA_OFFSET, obj, sizeof(obj)) != 0) {
        zvp_logf("[raw14patch] obj read failed");
        return false;
    }
    uint32_t vptr = raw14p_rd32(obj + 0x000u);
    uint32_t acc_ptr = raw14p_rd32(obj + 0x284u);
    if (vptr != RAW14P_OBJ_VPTR_EXPECT) {
        zvp_logf("[raw14patch] vptr mismatch 0x%08x != 0x%08x",
                 (unsigned)vptr, (unsigned)RAW14P_OBJ_VPTR_EXPECT);
        return false;
    }
    if (acc_ptr < 0x635C6000u || acc_ptr >= 0x646430ACu) {
        zvp_logf("[raw14patch] bad acc_ptr 0x%08x", (unsigned)acc_ptr);
        return false;
    }
    uint8_t acc[0x18];
    if (zvp_hal_phys_read(acc_ptr - RAW14P_PA_OFFSET, acc, sizeof(acc)) != 0) {
        zvp_logf("[raw14patch] acc read failed 0x%08x", (unsigned)acc_ptr);
        return false;
    }
    uint32_t count = raw14p_rd32(acc + 0x04u);
    uint32_t entries = raw14p_rd32(acc + 0x10u);
    if (count != RAW14P_SGC_COUNT_EXPECT ||
        entries < 0x635C6000u || entries >= 0x646430ACu) {
        zvp_logf("[raw14patch] bad accessor count=%u entries=0x%08x",
                 (unsigned)count, (unsigned)entries);
        return false;
    }
    s_live_entry_pa = (entries - RAW14P_PA_OFFSET) +
                      RAW14P_SGC_IDX * RAW14P_SGC_ENTRY_STRIDE;
    return true;
}

static const uint8_t *raw14p_wanted(const raw14p_site_t *s)
{
    return s->choice == 0u ? s->stock : s->variants[s->choice - 1u];
}

static bool raw14p_known(const raw14p_site_t *s, const uint8_t *buf)
{
    if (memcmp(buf, s->stock, s->len) == 0) {
        return true;
    }
    for (uint32_t i = 0u; i < s->variant_count; ++i) {
        if (memcmp(buf, s->variants[i], s->len) == 0) {
            return true;
        }
    }
    return false;
}

static int raw14p_write_verify(const raw14p_site_t *s, const uint8_t *want)
{
    uint8_t cur[RAW14P_SITE_BYTES];
    if (zvp_hal_phys_read(s->pa, cur, s->len) != 0) {
        return -1;
    }
    if (memcmp(cur, want, s->len) == 0) {
        return 0;
    }
    if (zvp_hal_phys_write(s->pa, want, s->len) != 0) {
        return -2;
    }
    if (zvp_hal_phys_read(s->pa, cur, s->len) != 0 ||
        memcmp(cur, want, s->len) != 0) {
        return -3;
    }
    return 0;
}

static void raw14p_fill_sites(raw14p_site_t sites[RAW14P_MAX_SITES],
                              const zvp_raw14_config_t *cfg,
                              bool burst14, bool any_burst14)
{
    memset(sites, 0, sizeof(raw14p_site_t) * RAW14P_MAX_SITES);
    uint32_t n = 0u;

    /* #0/#1: av-cam rodata 源记录 idx2 */
    sites[n].pa = RAW14P_SRC_REC_VMA + RAW14P_SRC_ENOB_OFF - RAW14P_PA_OFFSET;
    sites[n].len = 1u;
    sites[n].stock[0] = RAW14P_ENOB_STOCK;
    sites[n].variants[0][0] = RAW14P_ENOB_PATCHED;
    sites[n].variant_count = 1u;
    sites[n].choice = burst14 ? 1u : 0u;
    sites[n].name = "src_idx2_enob";
    n++;

    sites[n].pa = RAW14P_SRC_REC_VMA + RAW14P_SRC_U32_OFF - RAW14P_PA_OFFSET;
    sites[n].len = 4u;
    raw14p_le32(sites[n].variants[0], RAW14P_U32_PATCHED);
    sites[n].variant_count = 1u;
    sites[n].choice = burst14 ? 1u : 0u;
    sites[n].name = "src_idx2_u32";
    n++;

    /* #2/#3: 运行期 SGC 表项 idx2 */
    if (s_live_entry_pa != 0u) {
        sites[n].pa = s_live_entry_pa + 0x1Bu;
        sites[n].len = 1u;
        sites[n].stock[0] = RAW14P_ENOB_STOCK;
        sites[n].variants[0][0] = RAW14P_ENOB_PATCHED;
        sites[n].variant_count = 1u;
        sites[n].choice = burst14 ? 1u : 0u;
        sites[n].name = "live_idx2_enob";
        n++;

        sites[n].pa = s_live_entry_pa + 0x28u;
        sites[n].len = 4u;
        raw14p_le32(sites[n].variants[0], RAW14P_U32_PATCHED);
        sites[n].variant_count = 1u;
        sites[n].choice = burst14 ? 1u : 0u;
        sites[n].name = "live_idx2_u32";
        n++;
    }

    /* #4: 公共置位助手 0x6390b3a6，末尾 pop -> b 0x6390b374 */
    {
        static const uint8_t stock[8] = {
            0x01, 0x23,             /* movs r3,#1 */
            0xC4, 0xF8, 0xD0, 0x39, /* str.w r3,[r4,#0x9d0] */
            0x70, 0xBD              /* pop {r4,r5,r6,pc} */
        };
        static const uint8_t patched[8] = {
            0x01, 0x23,
            0xC4, 0xF8, 0xD0, 0x39,
            0xE2, 0xE7              /* b 0x6390b374 */
        };
        raw14p_site_t *s = &sites[n++];
        s->pa = 0x6390B3A6u - RAW14P_PA_OFFSET;
        s->len = 8u;
        memcpy(s->stock, stock, 8u);
        memcpy(s->variants[0], patched, 8u);
        s->variant_count = 1u;
        s->choice = any_burst14 ? 1u : 0u;
        s->name = "flag_helper_3a6";
    }

    /* #5: 机械单拍置位 0x6390b348 -> NOP（12-bit 选项） */
    {
        static const uint8_t stock[4] = { 0xC4, 0xF8, 0xD0, 0x39 };
        static const uint8_t patched[4] = { 0x00, 0xBF, 0x00, 0xBF };
        raw14p_site_t *s = &sites[n++];
        s->pa = 0x6390B348u - RAW14P_PA_OFFSET;
        s->len = 4u;
        memcpy(s->stock, stock, 4u);
        memcpy(s->variants[0], patched, 4u);
        s->variant_count = 1u;
        s->choice = cfg->mech_single ? 0u : 1u;
        s->name = "mech_single_flag_348";
    }

    /* #6: 机械连拍/包围路径 A：直接写 0x68 后置位（不再复用单拍尾部） */
    {
        static const uint8_t stock[8] = {
            0x68, 0x23,             /* movs r3,#0x68 */
            0x02, 0xE0,             /* b 0x6390b370 */
            0x01, 0x23,             /* movs r3,#1 */
            0x00, 0xE0              /* b 0x6390b370 */
        };
        static const uint8_t patched[8] = {
            0x68, 0x23,             /* movs r3,#0x68 */
            0xC4, 0xF8, 0x04, 0x35, /* str.w r3,[r4,#0x504] */
            0x1B, 0xE0              /* b 0x6390b3a6 */
        };
        raw14p_site_t *s = &sites[n++];
        s->pa = 0x6390B366u - RAW14P_PA_OFFSET;
        s->len = 8u;
        memcpy(s->stock, stock, 8u);
        memcpy(s->variants[0], patched, 8u);
        s->variant_count = 1u;
        s->choice = burst14 ? 1u : 0u;
        s->name = "burst_pathA_366";
    }

    /* #7: 路径 B 主分支：写 img_mode 后跳助手置位 */
    {
        static const uint8_t stock[6] = {
            0x28, 0x46,             /* mov r0,r5 */
            0xC4, 0xF8, 0x04, 0x55  /* str.w r5,[r4,#0x504] */
        };
        static const uint8_t patched[6] = {
            0xC4, 0xF8, 0x04, 0x55, /* str.w r5,[r4,#0x504] */
            0xDE, 0xE7              /* b 0x6390b3a6 */
        };
        raw14p_site_t *s = &sites[n++];
        s->pa = 0x6390B3E2u - RAW14P_PA_OFFSET;
        s->len = 6u;
        memcpy(s->stock, stock, 6u);
        memcpy(s->variants[0], patched, 6u);
        s->variant_count = 1u;
        s->choice = any_burst14 ? 1u : 0u;
        s->name = "burst_pathB_3e2";
    }

    /* #8: 路径 B 前置分支：bne -> b 助手 */
    {
        static const uint8_t stock[2] = { 0x36, 0xD1 };
        static const uint8_t patched[2] = { 0xEE, 0xE7 }; /* b 0x6390b3a6 */
        raw14p_site_t *s = &sites[n++];
        s->pa = 0x6390B3C6u - RAW14P_PA_OFFSET;
        s->len = 2u;
        memcpy(s->stock, stock, 2u);
        memcpy(s->variants[0], patched, 2u);
        s->variant_count = 1u;
        s->choice = any_burst14 ? 1u : 0u;
        s->name = "burst_pathB_pre_3c6";
    }

    /* #9: 静音 0x44/0x4e 钩子（4 种状态：都不置 / 都置 / 仅 0x44 / 仅 0x4e） */
    {
        static const uint8_t stock[RAW14P_SILENT_LEN] = {
            0x01, 0x9B,
            0xC4, 0xF8, 0x04, 0x35,
            0x09, 0x4B,
            0xEB, 0x58,
            0x93, 0xF8, 0x86, 0x30,
            0x0B, 0xB1,
            0xC4, 0xF8, 0x04, 0x35,
            0xD4, 0xF8, 0x04, 0x05,
            0xC4, 0xF7, 0x14, 0xFB,
            0xC4, 0xF8, 0x88, 0x07,
            0x3E, 0xBD,
            0x00, 0xBF
        };
        static const uint8_t both[RAW14P_SILENT_LEN] = {
            0x01, 0x9B,
            0xC4, 0xF8, 0x04, 0x35,
            0x44, 0x2B,             /* cmp r3,#0x44 */
            0x01, 0xD0,             /* beq set */
            0x4E, 0x2B,             /* cmp r3,#0x4e */
            0x02, 0xD1,             /* bne skip */
            0x01, 0x23,             /* set: movs r3,#1 */
            0xC4, 0xF8, 0xD0, 0x39, /* str.w r3,[r4,#0x9d0] */
            0xD4, 0xF8, 0x04, 0x05,
            0xC4, 0xF7, 0x14, 0xFB,
            0xC4, 0xF8, 0x88, 0x07,
            0x3E, 0xBD,
            0x00, 0xBF
        };
        raw14p_site_t *s = &sites[n++];
        s->pa = RAW14P_SILENT_VMA - RAW14P_PA_OFFSET;
        s->len = RAW14P_SILENT_LEN;
        memcpy(s->stock, stock, RAW14P_SILENT_LEN);
        memcpy(s->variants[0], both, RAW14P_SILENT_LEN);

        /* 仅静音单拍：0x4e 比较后无条件跳过置位 */
        memcpy(s->variants[1], both, RAW14P_SILENT_LEN);
        s->variants[1][12] = 0x02u;
        s->variants[1][13] = 0xE0u; /* b skip */

        /* 仅静音连拍/包围：0x44 比较后无条件跳到 0x4e 比较 */
        memcpy(s->variants[2], both, RAW14P_SILENT_LEN);
        s->variants[2][8] = 0x00u;
        s->variants[2][9] = 0xE0u;  /* b 0x6390b278 */

        s->variant_count = 3u;
        if (cfg->silent_single && cfg->silent_burst && cfg->silent_bracket) {
            s->choice = 1u;
        } else if (cfg->silent_single) {
            s->choice = 2u;
        } else if (cfg->silent_burst || cfg->silent_bracket) {
            s->choice = 3u;
        } else {
            s->choice = 0u;
        }
        s->name = "silent_hook_26c";
    }

    (void)burst14;
}

void zvp_raw14_patch_defaults(zvp_raw14_config_t *cfg)
{
    if (!cfg) return;
    cfg->enabled = 1u;
    cfg->mech_single = 1u;
    cfg->mech_burst = 1u;
    cfg->mech_bracket = 1u;
    cfg->silent_single = 1u;
    cfg->silent_burst = 1u;
    cfg->silent_bracket = 1u;
}

void zvp_raw14_patch_sanitize(zvp_raw14_config_t *cfg)
{
    if (!cfg) return;
    uint8_t *p = (uint8_t *)cfg;
    for (uint32_t i = 0u; i < sizeof(*cfg); ++i) {
        p[i] = p[i] ? 1u : 0u;
    }
}

bool zvp_raw14_patch_apply(const zvp_raw14_config_t *cfg)
{
    zvp_raw14_config_t use;
    if (cfg) {
        use = *cfg;
    } else {
        zvp_raw14_patch_defaults(&use);
    }
    zvp_raw14_patch_sanitize(&use);

    if (!use.enabled) {
        return zvp_raw14_patch_restore();
    }

    s_applied = false;
    s_live_entry_pa = 0u;

    if (!raw14p_verify_oril()) {
        zvp_logf("[raw14patch] ORIL v4 header mismatch, aborted");
        return false;
    }
    if (!raw14p_resolve_live_entry()) {
        zvp_logf("[raw14patch] resolve live SGC entry failed, aborted");
        return false;
    }

    bool mech_burst = (use.mech_burst != 0u) || (use.mech_bracket != 0u);
    bool any_burst = mech_burst || (use.silent_burst != 0u) ||
                     (use.silent_bracket != 0u);

    raw14p_site_t sites[RAW14P_MAX_SITES];
    raw14p_fill_sites(sites, &use, mech_burst, any_burst);

    uint8_t prior[RAW14P_MAX_SITES][RAW14P_SITE_BYTES];
    memset(prior, 0, sizeof(prior));
    for (uint32_t i = 0u; i < RAW14P_MAX_SITES; ++i) {
        if (sites[i].pa == 0u || sites[i].len == 0u) {
            zvp_logf("[raw14patch] site #%u empty, aborted", (unsigned)i);
            return false;
        }
        if (zvp_hal_phys_read(sites[i].pa, prior[i], sites[i].len) != 0) {
            zvp_logf("[raw14patch] preflight read failed #%u %s", (unsigned)i, sites[i].name);
            return false;
        }
        if (!raw14p_known(&sites[i], prior[i])) {
            zvp_logf("[raw14patch] preflight mismatch #%u %s pa=0x%08x cur=%02x%02x%02x%02x",
                     (unsigned)i, sites[i].name, (unsigned)sites[i].pa,
                     (unsigned)prior[i][0], (unsigned)prior[i][1],
                     (unsigned)prior[i][2], (unsigned)prior[i][3]);
            return false;
        }
    }

    for (uint32_t i = 0u; i < RAW14P_MAX_SITES; ++i) {
        const uint8_t *want = raw14p_wanted(&sites[i]);
        int rc = raw14p_write_verify(&sites[i], want);
        if (rc != 0) {
            zvp_logf("[raw14patch] write failed #%u %s pa=0x%08x rc=%d, rolling back",
                     (unsigned)i, sites[i].name, (unsigned)sites[i].pa, rc);
            for (uint32_t k = 0u; k < i; ++k) {
                (void)zvp_hal_phys_write(sites[k].pa, prior[k], sites[k].len);
            }
            return false;
        }
    }

    s_applied = true;
    zvp_logf("[raw14patch] applied mech S/B/F=%u/%u/%u silent S/B/F=%u/%u/%u "
             "(idx2=%d burstpath=%d helper=%d silent=%u)",
             (unsigned)use.mech_single, (unsigned)use.mech_burst, (unsigned)use.mech_bracket,
             (unsigned)use.silent_single, (unsigned)use.silent_burst, (unsigned)use.silent_bracket,
             mech_burst ? 1 : 0, any_burst ? 1 : 0, any_burst ? 1 : 0,
             (unsigned)sites[RAW14P_MAX_SITES - 1u].choice);
    return true;
}

bool zvp_raw14_patch_restore(void)
{
    zvp_raw14_config_t all12;
    memset(&all12, 0, sizeof(all12));
    all12.mech_single = 1u; /* 保持机械单拍原厂 14-bit，避免restore误写 12-bit */
    s_applied = false;
    if (!raw14p_verify_oril() || !raw14p_resolve_live_entry()) {
        return false;
    }
    raw14p_site_t sites[RAW14P_MAX_SITES];
    raw14p_fill_sites(sites, &all12, false, false);
    bool ok = true;
    for (uint32_t i = 0u; i < RAW14P_MAX_SITES; ++i) {
        if (raw14p_write_verify(&sites[i], sites[i].stock) != 0) {
            zvp_logf("[raw14patch] restore failed #%u %s", (unsigned)i, sites[i].name);
            ok = false;
        }
    }
    zvp_logf("[raw14patch] restore %s", ok ? "ok" : "partial");
    return ok;
}

bool zvp_raw14_patch_is_applied(void)
{
    return s_applied;
}
