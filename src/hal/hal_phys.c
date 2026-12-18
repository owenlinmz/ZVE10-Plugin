#define _GNU_SOURCE
#include "zvp_hal.h"

#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ============================================================================
 * 模块定位与页对齐内存热补丁（基于 mprotect + __builtin___clear_cache）
 * ========================================================================== */

struct dl_find_ctx {
    const char *target_name;
    uintptr_t   found_base;
};

static int dl_find_cb(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size;
    struct dl_find_ctx *ctx = (struct dl_find_ctx *)data;
    if (!info || !info->dlpi_name || !ctx || !ctx->target_name) {
        return 0;
    }
    if (strstr(info->dlpi_name, ctx->target_name) != NULL) {
        ctx->found_base = (uintptr_t)info->dlpi_addr;
        return 1;
    }
    return 0;
}

uintptr_t zvp_hal_find_module_base(const char *soname)
{
    if (!soname) {
        return 0;
    }
    struct dl_find_ctx ctx;
    ctx.target_name = soname;
    ctx.found_base = 0;
    dl_iterate_phdr(dl_find_cb, &ctx);
    return ctx.found_base;
}

int zvp_hal_read_mem(uintptr_t addr, void *out_buf, size_t len)
{
    if (!addr || !out_buf || len == 0) {
        return -1;
    }
    memcpy(out_buf, (const void *)addr, len);
    return 0;
}

int zvp_hal_write_mem(uintptr_t addr, const void *buf, size_t len)
{
    if (!addr || !buf || len == 0) {
        return -1;
    }
    const size_t page_sz = 4096u;
    uintptr_t start = addr & ~(page_sz - 1u);
    uintptr_t end = (addr + len + page_sz - 1u) & ~(page_sz - 1u);
    size_t span = (size_t)(end - start);

    if (mprotect((void *)start, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        if (mprotect((void *)start, span, PROT_READ | PROT_WRITE) != 0) {
            return -1;
        }
    }
    memcpy((void *)addr, buf, len);
    __builtin___clear_cache((char *)addr, (char *)(addr + len));
    /* 恢复 RX */
    (void)mprotect((void *)start, span, PROT_READ | PROT_EXEC);
    return 0;
}

/* ============================================================================
 * /dev/mem 物理内存读写与 OSAL/DMM 异步单元池分配
 * ========================================================================== */

#define ZVP_PHYS_CACHE_SLOTS 16u

typedef struct zvp_phys_page_slot {
    uint32_t page_pa;
    void    *va;
    bool     used;
} zvp_phys_page_slot_t;

static pthread_mutex_t s_phys_mu = PTHREAD_MUTEX_INITIALIZER;
static int s_phys_fd = -1;
static zvp_phys_page_slot_t s_phys_cache[ZVP_PHYS_CACHE_SLOTS];
static uint32_t s_phys_fifo = 0u;

static void *phys_map_page_locked(uint32_t page_pa)
{
    for (uint32_t i = 0u; i < ZVP_PHYS_CACHE_SLOTS; ++i) {
        if (s_phys_cache[i].used && s_phys_cache[i].page_pa == page_pa) {
            return s_phys_cache[i].va;
        }
    }
    if (s_phys_fd < 0) {
        s_phys_fd = open("/dev/mem", O_RDWR | O_SYNC);
        if (s_phys_fd < 0) {
            return NULL;
        }
    }
    void *va = mmap(NULL, 4096u, PROT_READ | PROT_WRITE, MAP_SHARED, s_phys_fd, (off_t)page_pa);
    if (va == MAP_FAILED) {
        return NULL;
    }
    uint32_t slot = s_phys_fifo % ZVP_PHYS_CACHE_SLOTS;
    s_phys_fifo++;
    if (s_phys_cache[slot].used && s_phys_cache[slot].va) {
        munmap(s_phys_cache[slot].va, 4096u);
    }
    s_phys_cache[slot].page_pa = page_pa;
    s_phys_cache[slot].va = va;
    s_phys_cache[slot].used = true;
    return va;
}

static int phys_rw(uint32_t pa, void *rw_buf, size_t len, bool is_write)
{
    if (len == 0u) {
        return 0;
    }
    if (!rw_buf) {
        return -1;
    }

    pthread_mutex_lock(&s_phys_mu);
    size_t done = 0u;
    uint8_t *p = (uint8_t *)rw_buf;
    int rc = 0;
    while (done < len) {
        uint32_t cur_pa = pa + (uint32_t)done;
        uint32_t page_pa = cur_pa & ~0xFFFu;
        uint32_t page_off = cur_pa & 0xFFFu;
        size_t chunk = 4096u - page_off;
        if (chunk > (len - done)) {
            chunk = len - done;
        }
        void *va = phys_map_page_locked(page_pa);
        if (!va) {
            rc = (s_phys_fd < 0) ? -2 : -3;
            break;
        }
        volatile uint8_t *vptr = (volatile uint8_t *)va + page_off;
        if (is_write) {
            __sync_synchronize();
            if (chunk == 4u && (cur_pa & 3u) == 0u) {
                uint32_t v32 = 0u;
                memcpy(&v32, p + done, 4u);
                *(volatile uint32_t *)(uintptr_t)vptr = v32;
            } else {
                memcpy((void *)(uintptr_t)vptr, p + done, chunk);
            }
            __sync_synchronize();
        } else {
            if (chunk == 4u && (cur_pa & 3u) == 0u) {
                uint32_t v32 = *(volatile uint32_t *)(uintptr_t)vptr;
                memcpy(p + done, &v32, 4u);
            } else {
                memcpy(p + done, (const void *)(uintptr_t)vptr, chunk);
            }
        }
        done += chunk;
    }
    pthread_mutex_unlock(&s_phys_mu);
    return rc;
}

int zvp_hal_phys_read(uint32_t pa, void *out_buf, size_t len)
{
    return phys_rw(pa, out_buf, len, false);
}

int zvp_hal_phys_write(uint32_t pa, const void *buf, size_t len)
{
    return phys_rw(pa, (void *)(uintptr_t)buf, len, true);
}

void zvp_hal_sleep_ms(uint32_t ms)
{
    usleep((useconds_t)ms * 1000u);
}
