#ifndef ZVP_SHARE_RA_H
#define ZVP_SHARE_RA_H

/*
 * 无线共享 Ping-Pong 双缓冲异步预读器（Issue #170）
 *
 * 将 SD 卡同步 read_ro() 与 Socket / libcurl 网络发送流水线并行化：
 * 消费端发送槽位 A 的同时，后台预读线程并行填充槽位 B，
 * 把总耗时从 read + send 压降至接近 max(read, send)。
 *
 * 线程安全与生命周期约束：
 * - buf[0] / buf[1] 由调用方提供并负责释放，zvp_share_ra_close() 不释放缓冲；
 * - zvp_share_ra_close() 会先置 stop、唤醒并 join 预读线程，调用方必须在其
 *   返回后再 close_ro(fh) 与 free(buf)，杜绝 use-after-free 与 fd 竞态；
 * - 若 pthread_create 失败或 buf[1] 为空，zvp_share_ra_start() 返回 -1，
 *   调用方平滑回退到单缓冲同步路径。
 */

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZVP_SHARE_RA_STACK_SZ (128u * 1024u)

typedef int (*zvp_ra_read_fn_t)(int fh, void *buf, uint32_t size);
typedef uint64_t (*zvp_ra_now_ms_fn_t)(void);

typedef int (*zvp_ra_pt_create_t)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
typedef int (*zvp_ra_pt_join_t)(pthread_t, void **);
typedef int (*zvp_ra_pt_attr_init_t)(pthread_attr_t *);
typedef int (*zvp_ra_pt_attr_setstack_t)(pthread_attr_t *, size_t);
typedef int (*zvp_ra_pt_attr_destroy_t)(pthread_attr_t *);

typedef struct zvp_share_ra_pt_ops {
    zvp_ra_pt_create_t       create;
    zvp_ra_pt_join_t         join;
    zvp_ra_pt_attr_init_t    attr_init;
    zvp_ra_pt_attr_setstack_t attr_setstack;
    zvp_ra_pt_attr_destroy_t attr_destroy;
} zvp_share_ra_pt_ops_t;

typedef struct zvp_share_ra {
    zvp_ra_read_fn_t    read_fn;
    zvp_ra_now_ms_fn_t  now_ms;
    zvp_ra_pt_join_t    pt_join;
    int                 fh;
    uint64_t            limit_bytes;    /* UINT64_MAX 表示一直读到 EOF */
    uint64_t            produced_bytes; /* 预读线程已累计读出的字节数 */
    uint64_t            read_ms;        /* 预读线程累计阻塞在 read_fn 的耗时 (ms) */
    uint8_t            *buf[2];
    size_t              len[2];
    size_t              cap;
    int                 head;           /* 消费端下一个读取的槽位 (0/1) */
    int                 count;          /* 当前已就绪可读的槽位数 (0..2) */
    bool                eof;
    bool                err;
    bool                stop;
    bool                running;
    pthread_mutex_t     mu;
    pthread_cond_t      cv_ready;
    pthread_cond_t      cv_free;
    pthread_t           tid;
} zvp_share_ra_t;

static inline void *zvp_share_ra_thread_main(void *arg)
{
    zvp_share_ra_t *ra = (zvp_share_ra_t *)arg;
    for (;;) {
        pthread_mutex_lock(&ra->mu);
        while (!ra->stop && ra->count >= 2) {
            pthread_cond_wait(&ra->cv_free, &ra->mu);
        }
        if (ra->stop) {
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        if (ra->limit_bytes != UINT64_MAX && ra->produced_bytes >= ra->limit_bytes) {
            ra->eof = true;
            pthread_cond_signal(&ra->cv_ready);
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        int slot = (ra->head + ra->count) & 1;
        uint32_t want = (uint32_t)ra->cap;
        if (ra->limit_bytes != UINT64_MAX) {
            uint64_t left = ra->limit_bytes - ra->produced_bytes;
            if (left < (uint64_t)want) want = (uint32_t)left;
        }
        pthread_mutex_unlock(&ra->mu);

        uint64_t t0 = ra->now_ms ? ra->now_ms() : 0u;
        int rn = ra->read_fn(ra->fh, ra->buf[slot], want);
        uint64_t t1 = ra->now_ms ? ra->now_ms() : 0u;

        pthread_mutex_lock(&ra->mu);
        if (t1 >= t0) {
            ra->read_ms += (t1 - t0);
        }
        if (ra->stop) {
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        if (rn < 0) {
            ra->err = true;
            pthread_cond_signal(&ra->cv_ready);
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        if (rn == 0) {
            ra->eof = true;
            pthread_cond_signal(&ra->cv_ready);
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        ra->len[slot] = (size_t)rn;
        ra->produced_bytes += (uint64_t)rn;
        ra->count++;
        if (ra->limit_bytes != UINT64_MAX && ra->produced_bytes >= ra->limit_bytes) {
            ra->eof = true;
            pthread_cond_signal(&ra->cv_ready);
            pthread_mutex_unlock(&ra->mu);
            break;
        }
        pthread_cond_signal(&ra->cv_ready);
        pthread_mutex_unlock(&ra->mu);
    }
    return NULL;
}

static inline int zvp_share_ra_start(zvp_share_ra_t *ra,
                                     const zvp_share_ra_pt_ops_t *pt,
                                     zvp_ra_read_fn_t read_fn,
                                     zvp_ra_now_ms_fn_t now_ms,
                                     int fh,
                                     uint8_t *buf0,
                                     uint8_t *buf1,
                                     size_t cap,
                                     uint64_t limit_bytes)
{
    if (!ra || !pt || !pt->create || !pt->join || !read_fn ||
        !buf0 || !buf1 || cap == 0u) {
        return -1;
    }
    memset(ra, 0, sizeof(*ra));
    ra->read_fn     = read_fn;
    ra->now_ms      = now_ms;
    ra->pt_join     = pt->join;
    ra->fh          = fh;
    ra->limit_bytes = limit_bytes;
    ra->buf[0]      = buf0;
    ra->buf[1]      = buf1;
    ra->cap         = cap;

    if (pthread_mutex_init(&ra->mu, NULL) != 0) {
        return -1;
    }
    if (pthread_cond_init(&ra->cv_ready, NULL) != 0) {
        pthread_mutex_destroy(&ra->mu);
        return -1;
    }
    if (pthread_cond_init(&ra->cv_free, NULL) != 0) {
        pthread_cond_destroy(&ra->cv_ready);
        pthread_mutex_destroy(&ra->mu);
        return -1;
    }

    pthread_attr_t attr;
    bool use_attr = (pt->attr_init && pt->attr_setstack && pt->attr_init(&attr) == 0);
    if (use_attr) {
        (void)pt->attr_setstack(&attr, ZVP_SHARE_RA_STACK_SZ);
    }
    int crc = pt->create(&ra->tid, use_attr ? &attr : NULL, zvp_share_ra_thread_main, ra);
    if (use_attr && pt->attr_destroy) {
        (void)pt->attr_destroy(&attr);
    }
    if (crc != 0) {
        pthread_cond_destroy(&ra->cv_free);
        pthread_cond_destroy(&ra->cv_ready);
        pthread_mutex_destroy(&ra->mu);
        return -1;
    }
    ra->running = true;
    return 0;
}

/*
 * 借出当前队首已就绪数据块（零拷贝）：
 *   1  = 成功，*out_ptr / *out_len 有效，使用完毕必须调用 zvp_share_ra_release()
 *   0  = 正常到达 EOF 或 limit_bytes
 *  -1  = 读取失败
 */
static inline int zvp_share_ra_acquire(zvp_share_ra_t *ra,
                                       const uint8_t **out_ptr,
                                       size_t *out_len)
{
    if (!ra || !ra->running || !out_ptr || !out_len) return -1;
    pthread_mutex_lock(&ra->mu);
    while (ra->count == 0 && !ra->eof && !ra->err && !ra->stop) {
        pthread_cond_wait(&ra->cv_ready, &ra->mu);
    }
    if (ra->count > 0) {
        int idx = ra->head;
        *out_ptr = ra->buf[idx];
        *out_len = ra->len[idx];
        pthread_mutex_unlock(&ra->mu);
        return 1;
    }
    bool has_err = ra->err;
    pthread_mutex_unlock(&ra->mu);
    return has_err ? -1 : 0;
}

static inline void zvp_share_ra_release(zvp_share_ra_t *ra)
{
    if (!ra || !ra->running) return;
    pthread_mutex_lock(&ra->mu);
    if (ra->count > 0) {
        ra->head = (ra->head + 1) & 1;
        ra->count--;
        pthread_cond_signal(&ra->cv_free);
    }
    pthread_mutex_unlock(&ra->mu);
}

static inline uint64_t zvp_share_ra_read_ms(zvp_share_ra_t *ra)
{
    if (!ra || !ra->running) return 0u;
    pthread_mutex_lock(&ra->mu);
    uint64_t ms = ra->read_ms;
    pthread_mutex_unlock(&ra->mu);
    return ms;
}

static inline void zvp_share_ra_close(zvp_share_ra_t *ra)
{
    if (!ra || !ra->running) return;
    pthread_mutex_lock(&ra->mu);
    ra->stop = true;
    pthread_cond_broadcast(&ra->cv_free);
    pthread_cond_broadcast(&ra->cv_ready);
    pthread_mutex_unlock(&ra->mu);

    (void)ra->pt_join(ra->tid, NULL);
    ra->running = false;
    pthread_cond_destroy(&ra->cv_free);
    pthread_cond_destroy(&ra->cv_ready);
    pthread_mutex_destroy(&ra->mu);
}

#ifdef __cplusplus
}
#endif

#endif /* ZVP_SHARE_RA_H */
