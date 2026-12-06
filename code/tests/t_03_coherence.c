/* Phase 3 integration: several DSM workers (one thread + one context each) against a real
 * dsm_manager over loopback TCP. Usage: t_03_coherence HOST PORT s1|s3|misuse
 * Test threads coordinate with a timed step counter (test scaffolding, not part of the protocol). */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dsm.h"

#define DIE(...) do { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(1); } while (0)

static pthread_mutex_t smu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t scv = PTHREAD_COND_INITIALIZER;
static int step, holders, readers_done, loops_done;

static void bump(int *v, int to_at_least)
{
    pthread_mutex_lock(&smu);
    if (to_at_least) { if (*v < to_at_least) *v = to_at_least; } else (*v)++;
    pthread_cond_broadcast(&scv);
    pthread_mutex_unlock(&smu);
}

/* Waits until *v >= want, or dies after 8 s (a protocol deadlock must fail the test, not hang it). */
static void until(const int *v, int want, const char *what)
{
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_sec += 8;
    pthread_mutex_lock(&smu);
    while (*v < want)
        if (pthread_cond_timedwait(&scv, &smu, &dl) == ETIMEDOUT) DIE("timeout waiting for %s", what);
    pthread_mutex_unlock(&smu);
}

static void check_fill(const uint8_t *p, uint8_t v, const char *who)
{
    for (size_t i = 0; i < DSM_PAGE_SIZE; i++)
        if (p[i] != v) DIE("%s: byte %zu is 0x%02x, want 0x%02x", who, i, p[i], v);
}

typedef struct { const char *host; uint16_t port; int nid, nodes; } arg_t;

static dsm_ctx_t *join(const arg_t *a)
{
    dsm_ctx_t *c = DSM_init(a->host, a->port, a->nodes, a->nid);
    if (!c) DIE("node %d: DSM_init failed", a->nid);
    return c;
}

static void write_fill(dsm_ctx_t *c, uint32_t pg, uint8_t v)
{
    uint8_t *p = DSM_acquire(c, pg, DSM_WRITE);
    if (!p) DIE("acquire WRITE page %u: %s", pg, strerror(errno));
    memset(p, v, DSM_PAGE_SIZE);
    if (DSM_release(c, pg) != 0) DIE("release WRITE");
}

static void read_expect(dsm_ctx_t *c, uint32_t pg, uint8_t v, const char *who, int hold_for_peers)
{
    const uint8_t *p = DSM_acquire(c, pg, DSM_READ);
    if (!p) DIE("%s acquire READ: %s", who, strerror(errno));
    check_fill(p, v, who);
    if (hold_for_peers) { bump(&holders, 0); until(&holders, 2, "both readers to hold the page at once"); }
    if (DSM_release(c, pg) != 0) DIE("%s release READ", who);
}

/* RT-02: 3 nodes. n0 writes; n1,n2 read concurrently; n0 writes again (needs their ACKs); both re-read. */
static void *s1(void *v)
{
    const arg_t *a = v;
    dsm_ctx_t *c = join(a);
    if (a->nid == 0) {
        write_fill(c, 0, 0xA1);
        bump(&step, 1);
        until(&step, 2, "readers to finish the first round");
        write_fill(c, 0, 0xB2);                   /* blocks until n1 and n2 acknowledge the invalidation */
        bump(&step, 3);
    } else {
        until(&step, 1, "first publication");
        read_expect(c, 0, 0xA1, "first read", 1); /* both readers hold the page simultaneously */
        bump(&readers_done, 0);
        if (a->nid == 1) { until(&readers_done, 2, "both readers released"); bump(&step, 2); }
        until(&step, 3, "second publication");
        read_expect(c, 0, 0xB2, "read after invalidation", 0);
        read_expect(c, 0, 0xB2, "repeated read (cache hit)", 0);
    }
    if (DSM_finalize(c) != 0) DIE("node %d finalize", a->nid);
    return NULL;
}

/* Contention: 4 nodes mix increments (page 0 and page 1) with consistency-checking reads. */
#define K 150
static void *s3(void *v)
{
    const arg_t *a = v;
    dsm_ctx_t *c = join(a);
    uint64_t last = 0;
    for (int i = 0; i < K; i++) {
        uint32_t pg = i % 3 == 2 ? 1 : 0;
        if (i % 3 == 1) {
            const uint8_t *p = DSM_acquire(c, 0, DSM_READ);
            if (!p) DIE("n%d read: %s", a->nid, strerror(errno));
            uint64_t cnt;
            memcpy(&cnt, p, 8);
            if (cnt < last) DIE("n%d: counter went backwards %llu < %llu", a->nid, (unsigned long long)cnt, (unsigned long long)last);
            for (size_t b = 8; b < DSM_PAGE_SIZE; b++) if (p[b] != (uint8_t)cnt) DIE("n%d: torn page at byte %zu", a->nid, b);
            last = cnt;
            if (DSM_release(c, 0) != 0) DIE("release READ");
        } else {
            uint8_t *p = DSM_acquire(c, pg, DSM_WRITE);
            if (!p) DIE("n%d write: %s", a->nid, strerror(errno));
            uint64_t cnt;
            memcpy(&cnt, p, 8);
            cnt++;                                  /* exclusive read-modify-write */
            memcpy(p, &cnt, 8);
            memset(p + 8, (uint8_t)cnt, DSM_PAGE_SIZE - 8);
            if (DSM_release(c, pg) != 0) DIE("release WRITE");
        }
    }
    bump(&loops_done, 0);
    if (a->nid == 0) {
        until(&loops_done, a->nodes, "all nodes to finish");
        for (uint32_t pg = 0; pg < 2; pg++) {
            const uint8_t *p = DSM_acquire(c, pg, DSM_READ);
            uint64_t cnt;
            if (!p) DIE("final read");
            memcpy(&cnt, p, 8);
            uint64_t want = (uint64_t)a->nodes * (pg == 0 ? (K + 2) / 3 : K / 3);
            if (cnt != want) DIE("page %u: counter %llu, want %llu (lost updates)", pg, (unsigned long long)cnt, (unsigned long long)want);
            DSM_release(c, pg);
        }
    }
    if (DSM_finalize(c) != 0) DIE("node %d finalize", a->nid);
    return NULL;
}

static void misuse(const arg_t *a)
{
    dsm_ctx_t *c = join(a);
    if (DSM_num_pages(c) != 2) DIE("pages");
    if (DSM_acquire(c, 99, DSM_READ) || errno != EINVAL) DIE("page out of range accepted");
    if (DSM_acquire(c, 0, (dsm_mode_t)0) || errno != EINVAL) DIE("mode 0 accepted");
    if (DSM_acquire(c, 0, (dsm_mode_t)3) || errno != EINVAL) DIE("mode 3 accepted");
    if (DSM_release(c, 0) == 0) DIE("release without acquire accepted");
    if (!DSM_acquire(c, 0, DSM_READ)) DIE("valid acquire failed");
    if (DSM_acquire(c, 1, DSM_READ) || errno != EBUSY) DIE("nested acquire accepted");
    if (DSM_finalize(c) == 0 || errno != EBUSY) DIE("finalize with a page held accepted");
    if (DSM_release(c, 1) == 0) DIE("release of a different page accepted");
    if (DSM_release(c, 0) != 0) DIE("release");
    if (DSM_release(c, 0) == 0) DIE("double release accepted");
    uint8_t *p = DSM_acquire(c, 1, DSM_WRITE);
    if (!p) DIE("acquire after release");
    p[0] = 7;
    if (DSM_release(c, 1) != 0) DIE("write release");
    if (DSM_finalize(c) != 0) DIE("finalize");
}

int main(int argc, char **argv)
{
    if (argc != 4) return 64;
    int nodes = !strcmp(argv[3], "s1") ? 3 : !strcmp(argv[3], "s3") ? 4 : 1;
    arg_t a[4];
    pthread_t th[4];
    for (int i = 0; i < nodes; i++) a[i] = (arg_t){ argv[1], (uint16_t)atoi(argv[2]), i, nodes };
    if (nodes == 1) { misuse(&a[0]); puts("t_03_coherence misuse OK"); return 0; }
    for (int i = 0; i < nodes; i++) pthread_create(&th[i], NULL, nodes == 3 ? s1 : s3, &a[i]);
    for (int i = 0; i < nodes; i++) pthread_join(th[i], NULL);
    printf("t_03_coherence %s OK\n", argv[3]);
    return 0;
}
