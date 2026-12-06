/* Phase 4 integration against a real dsm_manager.
 *   loop HOST PORT N          N threads: 100 generations of id 0 (+20 of id 1) with writes/reads around them
 *   misuse HOST PORT 1        barrier while a page is acquired
 *   wait HOST PORT N NID ID   process: init, enter barrier ID, report how it ended
 *   die  HOST PORT N NID      process: init, wait for a stdin line, then exit abruptly (no finalize) */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "dsm.h"

#define DIE(...) do { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(1); } while (0)
#define ROUNDS 50 /* 2 barriers of id 0 per round = 100 generations */

typedef struct { const char *host; uint16_t port; int nid, nodes; } arg_t;
static atomic_int arrivals[2]; /* test-side count of threads that have entered each id */

static void bar(dsm_ctx_t *c, uint32_t id, int nodes, int *passes)
{
    atomic_fetch_add(&arrivals[id], 1);
    if (DSM_barrier(c, id) != 0) DIE("barrier %u: %s", id, strerror(errno));
    (*passes)++;
    /* nobody may leave generation g before all N entered it */
    if (atomic_load(&arrivals[id]) < *passes * nodes) DIE("premature release of barrier %u pass %d", id, *passes);
}

static void *worker(void *v)
{
    const arg_t *a = v;
    dsm_ctx_t *c = DSM_init(a->host, a->port, a->nodes, a->nid);
    if (!c) DIE("init");
    int p0 = 0, p1 = 0;
    for (int r = 0; r < ROUNDS; r++) {
        if (r % a->nodes == a->nid) {                    /* publish, then the barrier makes it visible to all */
            uint64_t *w = DSM_acquire(c, 0, DSM_WRITE);
            if (!w) DIE("write acquire");
            *w = (uint64_t)r + 1;
            if (DSM_release(c, 0) != 0) DIE("write release");
        }
        bar(c, 0, a->nodes, &p0);
        const uint64_t *rd = DSM_acquire(c, 0, DSM_READ);
        if (!rd) DIE("read acquire");
        if (*rd != (uint64_t)r + 1) DIE("round %d: node %d read %llu", r, a->nid, (unsigned long long)*rd);
        if (DSM_release(c, 0) != 0) DIE("read release");
        bar(c, 0, a->nodes, &p0);                         /* nobody starts the next write before all have read */
    }
    for (int i = 0; i < 20; i++) bar(c, 1, a->nodes, &p1);
    if (DSM_finalize(c) != 0) DIE("finalize");
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 4) return 64;
    const char *host = argv[2];
    uint16_t port = (uint16_t)atoi(argv[3]);
    if (!strcmp(argv[1], "loop") && argc == 5) {
        int n = atoi(argv[4]);
        arg_t a[4];
        pthread_t th[4];
        for (int i = 0; i < n; i++) { a[i] = (arg_t){ host, port, i, n }; pthread_create(&th[i], NULL, worker, &a[i]); }
        for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
        puts("t_04_barrier loop OK");
        return 0;
    }
    if (!strcmp(argv[1], "misuse") && argc == 5) {
        dsm_ctx_t *c = DSM_init(host, port, 1, 0);
        if (!c) DIE("init");
        if (!DSM_acquire(c, 0, DSM_READ)) DIE("acquire");
        if (DSM_barrier(c, 0) == 0 || errno != EBUSY) DIE("barrier with a page acquired was accepted");
        if (DSM_release(c, 0) != 0) DIE("release");
        if (DSM_barrier(c, 0) != 0) DIE("barrier after release");   /* N=1 releases at once; contract OK again */
        if (DSM_finalize(c) != 0) DIE("finalize");
        puts("t_04_barrier misuse OK");
        return 0;
    }
    if (!strcmp(argv[1], "wait") && argc == 7) {
        dsm_ctx_t *c = DSM_init(host, port, atoi(argv[4]), atoi(argv[5]));
        if (!c) return 1;
        puts("ENTERING");
        fflush(stdout);
        int r = DSM_barrier(c, (uint32_t)atoi(argv[6]));
        printf("BARRIER %s\n", r == 0 ? "RELEASED" : strerror(errno));
        DSM_finalize(c);
        return r == 0 ? 0 : 1;
    }
    if (!strcmp(argv[1], "die") && argc == 6) {
        dsm_ctx_t *c = DSM_init(host, port, atoi(argv[4]), atoi(argv[5]));
        if (!c) return 1;
        char b[8];
        if (!fgets(b, sizeof b, stdin)) return 5;
        _exit(3);
    }
    return 64;
}
