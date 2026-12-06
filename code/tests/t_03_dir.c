/* Phase 3: page directory unit tests (no network): directed transitions + randomized model check. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "page_dir.h"
#include "proto.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
#define R DSM_READ
#define W DSM_WRITE

static dir_out_t o;
static uint8_t pat[DSM_PAGE_SIZE];
static void setpat(uint8_t v) { memset(pat, v, sizeof pat); }
#define ACQ(d, n, p, m, r) CHECK(dir_acquire(d, n, p, m, r, &o) == 0)
#define REL_R(d, n, p, r) CHECK(dir_release(d, n, p, NULL, 0, r, &o) == 0)
#define REL_W(d, n, p, r) CHECK(dir_release(d, n, p, pat, DSM_PAGE_SIZE, r, &o) == 0)
#define ACK(d, n, p, r) CHECK(dir_inv_ack(d, n, p, r, &o) == 0)
#define IS(i, k, nd) CHECK(o.a[i].kind == (k) && o.a[i].nid == (nd))

static void test_readers_and_cache(void)
{
    dir_t *d = dir_new(2); CHECK(d);
    ACQ(d, 0, 0, R, 1); CHECK(o.n == 1); IS(0, ACT_GRANT, 0); CHECK(o.a[0].with_data && o.a[0].version == 0);
    ACQ(d, 1, 0, R, 1); CHECK(o.n == 1); IS(0, ACT_GRANT, 1); CHECK(o.a[0].with_data); /* readers coexist */
    REL_R(d, 0, 0, 2); CHECK(o.n == 0);
    ACQ(d, 0, 0, R, 3); CHECK(o.n == 1 && !o.a[0].with_data);   /* version match: permission yes, data no */
    CHECK(dir_check(d) == NULL);
    free(d);
}

static void test_write_waits_acks_fifo(void)
{
    dir_t *d = dir_new(1); CHECK(d);
    ACQ(d, 0, 0, R, 1); ACQ(d, 1, 0, R, 1);
    ACQ(d, 2, 0, W, 1); CHECK(o.n == 0);                 /* waits for active readers */
    REL_R(d, 0, 0, 2); CHECK(o.n == 0);
    REL_R(d, 1, 0, 2); CHECK(o.n == 2);                  /* now invalidates 0 and 1 (2 has no copy) */
    IS(0, ACT_INVALIDATE, 0); IS(1, ACT_INVALIDATE, 1); CHECK(o.a[0].by == 2 && o.a[0].req == 1);
    ACK(d, 0, 0, 1); CHECK(o.n == 0);
    CHECK(dir_inv_ack(d, 0, 0, 1, &o) == ERR_BAD_ACK);   /* duplicate not counted twice */
    CHECK(dir_inv_ack(d, 1, 0, 99, &o) == ERR_BAD_ACK);  /* wrong request id */
    CHECK(dir_inv_ack(d, 3, 0, 1, &o) == ERR_BAD_ACK);   /* node never asked */
    CHECK(dir_page(d, 0)->pending == 2);
    ACK(d, 1, 0, 1); CHECK(o.n == 1); IS(0, ACT_GRANT, 2); CHECK(o.a[0].mode == W && o.a[0].with_data);
    /* FIFO: queued behind the writer, READs do not overtake the queued WRITE */
    ACQ(d, 0, 0, R, 5); ACQ(d, 1, 0, R, 5); ACQ(d, 3, 0, W, 5); CHECK(o.n == 0);
    setpat(0x5A);
    REL_W(d, 2, 0, 3);
    CHECK(o.n == 3); IS(0, ACT_RELEASE_OK, 2); CHECK(o.a[0].version == 1);  /* publish, answer, then unblock */
    IS(1, ACT_GRANT, 0); IS(2, ACT_GRANT, 1);                               /* readers grouped */
    CHECK(o.a[1].with_data && o.a[1].version == 1 && memcmp(dir_data(d, 0), pat, sizeof pat) == 0);
    REL_R(d, 0, 0, 6); CHECK(o.n == 0);
    REL_R(d, 1, 0, 6); CHECK(o.n == 3);                  /* invalidate 0,1,2 for writer 3 */
    CHECK(dir_check(d) == NULL);
    ACK(d, 2, 0, 5); ACK(d, 0, 0, 5); CHECK(o.n == 0);
    ACK(d, 1, 0, 5); CHECK(o.n == 1); IS(0, ACT_GRANT, 3);
    CHECK(dir_page(d, 0)->writer == 3 && dir_page(d, 0)->cached == 8);
    free(d);
}

static void test_leave(void)
{
    dir_t *d = dir_new(1);
    ACQ(d, 0, 0, R, 1); ACQ(d, 1, 0, R, 1);
    REL_R(d, 0, 0, 2); REL_R(d, 1, 0, 2);
    ACQ(d, 2, 0, W, 1); CHECK(o.n == 2);               /* invalidates 0 and 1 */
    ACK(d, 0, 0, 1);
    dir_node_leave(d, 1, 0, &o);                         /* node 1 finalized instead of ACKing */
    CHECK(o.n == 1); IS(0, ACT_GRANT, 2);
    CHECK(dir_page(d, 0)->cached == 4 && dir_check(d) == NULL);
    free(d);
}

static void test_writer_own_cache(void)
{
    dir_t *d = dir_new(1);
    ACQ(d, 0, 0, W, 1); CHECK(o.a[0].with_data);
    setpat(1); REL_W(d, 0, 0, 2);
    ACQ(d, 0, 0, W, 3); CHECK(o.n == 1 && !o.a[0].with_data && o.a[0].version == 1); /* writer reuses its published copy */
    free(d);
}

static void test_errors_leave_state(void)
{
    dir_t *d = dir_new(2);
    CHECK(dir_acquire(d, 0, 2, R, 1, &o) == ERR_BAD_PAGE);
    CHECK(dir_acquire(d, 0, 0, 0, 1, &o) == ERR_BAD_MODE);
    CHECK(dir_acquire(d, 0, 0, 3, 1, &o) == ERR_BAD_MODE);
    CHECK(dir_acquire(d, 9, 0, R, 1, &o) == ERR_BAD_NODE);
    CHECK(dir_release(d, 0, 0, NULL, 0, 1, &o) == ERR_NOT_HOLDER);
    ACQ(d, 0, 0, W, 1);
    CHECK(dir_acquire(d, 0, 1, R, 2, &o) == ERR_BUSY);   /* at most one page per node */
    CHECK(dir_release(d, 0, 0, pat, 100, 2, &o) == ERR_BAD_REQUEST); /* short page never published */
    CHECK(dir_page(d, 0)->version == 0 && dir_page(d, 0)->writer == 0);
    CHECK(dir_release(d, 0, 1, NULL, 0, 2, &o) == ERR_NOT_HOLDER);
    ACQ(d, 1, 0, R, 1); CHECK(o.n == 0);                  /* queued, not granted */
    CHECK(dir_release(d, 1, 0, NULL, 0, 2, &o) == ERR_NOT_HOLDER);
    setpat(9); REL_W(d, 0, 0, 3);
    CHECK(dir_release(d, 1, 0, pat, DSM_PAGE_SIZE, 2, &o) == ERR_BAD_REQUEST); /* READ with payload */
    free(d);
}

/* ---- randomized model check: the model re-derives SWMR and freshness independently of the dir ---- */
#define NN 4
#define NP 2
typedef struct { int st, page, mode; uint64_t req; int cvalid[NP]; uint64_t cver[NP]; } node_t; /* st: 0 idle 1 wait 2 hold */
typedef struct { int nid, page; uint64_t req; } inv_t;

static uint64_t rng;
static unsigned rnd(unsigned n) { rng ^= rng >> 12; rng ^= rng << 25; rng ^= rng >> 27; return (unsigned)((rng * 2685821657736338717ULL) >> 33) % n; }

static node_t nd[NN];
static inv_t inv[64]; static int ninv;
static uint8_t exp_val[NP]; static uint64_t exp_ver[NP];
static unsigned long grants, writes;

static void apply(dir_t *d)
{
    for (int i = 0; i < o.n; i++) {
        dir_act_t a = o.a[i];
        if (a.kind == ACT_GRANT) {
            node_t *n = &nd[a.nid];
            CHECK(n->st == 1 && n->page == (int)a.page && n->mode == a.mode && n->req == a.req);
            CHECK(a.version == exp_ver[a.page]);              /* INV-2: latest committed version */
            uint8_t want[DSM_PAGE_SIZE]; memset(want, exp_val[a.page], sizeof want);
            CHECK(memcmp(dir_data(d, a.page), want, sizeof want) == 0);
            if (!a.with_data) CHECK(n->cvalid[a.page] && n->cver[a.page] == a.version); /* cache hit really current */
            n->cvalid[a.page] = 1; n->cver[a.page] = a.version;
            for (int k = 0; k < NN; k++) {                    /* INV-1 observed from outside */
                if (k == a.nid || nd[k].st != 2 || nd[k].page != (int)a.page) continue;
                CHECK(a.mode == R && nd[k].mode == R);
            }
            n->st = 2; grants++;
        } else if (a.kind == ACT_INVALIDATE) {
            CHECK(nd[a.nid].st != 2 || nd[a.nid].page != (int)a.page); /* never invalidate an active access */
            inv[ninv++] = (inv_t){ a.nid, (int)a.page, a.req };
        } else {
            CHECK(a.version == exp_ver[a.page] + 1);
            exp_ver[a.page]++;
        }
    }
    CHECK(dir_check(d) == NULL);
}

static void run_seed(uint64_t seed, int steps)
{
    dir_t *d = dir_new(NP); CHECK(d);
    memset(nd, 0, sizeof nd); memset(exp_val, 0, sizeof exp_val); memset(exp_ver, 0, sizeof exp_ver); ninv = 0;
    rng = seed * 0x9E3779B97F4A7C15ULL | 1;
    for (int s = 0; s < steps + 2000; s++) {
        int drain = s >= steps, busy = ninv;
        for (int i = 0; i < NN; i++) busy |= nd[i].st != 0;
        if (drain && !busy) break;
        int n = (int)rnd(NN);
        unsigned act = rnd(3);
        if (act == 2 && nd[n].st == 0 && rnd(8) == 0) {          /* node leaves: cache gone, invalidations moot */
            for (int pg = 0; pg < NP; pg++) {
                nd[n].cvalid[pg] = 0;
                for (int k = 0; k < ninv;) if (inv[k].nid == n && inv[k].page == pg) inv[k] = inv[--ninv]; else k++;
                dir_node_leave(d, n, (uint32_t)pg, &o); apply(d);
            }
        } else if (act == 0 && ninv) {                                  /* deliver an invalidation (any order) */
            int k = (int)rnd((unsigned)ninv); inv_t v = inv[k]; inv[k] = inv[--ninv];
            nd[v.nid].cvalid[v.page] = 0;
            CHECK(dir_inv_ack(d, v.nid, (uint32_t)v.page, v.req, &o) == 0); apply(d);
        } else if (nd[n].st == 0 && !drain) {
            nd[n].st = 1; nd[n].page = (int)rnd(NP); nd[n].mode = rnd(2) ? W : R; nd[n].req = rnd(1000) + 1;
            CHECK(dir_acquire(d, n, (uint32_t)nd[n].page, nd[n].mode, nd[n].req, &o) == 0); apply(d);
        } else if (nd[n].st == 2) {
            int pg = nd[n].page;
            if (nd[n].mode == W) {
                uint8_t v = (uint8_t)(rnd(250) + 1); memset(pat, v, sizeof pat);
                CHECK(dir_release(d, n, (uint32_t)pg, pat, DSM_PAGE_SIZE, 7, &o) == 0);
                exp_val[pg] = v; writes++;
                nd[n].cver[pg] = exp_ver[pg] + 1; nd[n].cvalid[pg] = 1;
            } else {
                CHECK(dir_release(d, n, (uint32_t)pg, NULL, 0, 7, &o) == 0);
            }
            nd[n].st = 0; apply(d);
        }
    }
    for (int i = 0; i < NN; i++) CHECK(nd[i].st == 0);           /* liveness: everything drained */
    CHECK(ninv == 0);
    for (int p = 0; p < NP; p++) CHECK(dir_page(d, (uint32_t)p)->version == exp_ver[p]);
    free(d);
}

int main(void)
{
    test_readers_and_cache();
    test_write_waits_acks_fifo();
    test_writer_own_cache();
    test_leave();
    test_errors_leave_state();
    for (uint64_t s = 1; s <= 300; s++) run_seed(s, 1500);
    CHECK(grants > 10000 && writes > 1000);
    printf("t_03_dir OK (%lu grants, %lu writes in randomized runs)\n", grants, writes);
    return 0;
}
