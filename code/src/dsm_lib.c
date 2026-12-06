/* Worker-side DSM library.
 * Threads: the single application thread (acquire/release/...) and one internal receiver thread
 * that is the only reader of the socket. The receiver answers INVALIDATE immediately, even while
 * the application sleeps in acquire or (phase 4) a barrier.
 * Locks: `mu` guards cache metadata, the pending operation and state; `send_mu` serializes frames
 * on the socket. Neither is ever held while waiting for a reply (cond_wait releases `mu`) and
 * `send_mu` is never taken with `mu` held, so the receiver can always make progress.
 * Memory: cache[p].data belongs to the library; the application may touch it only between
 * acquire and release. A valid cache entry is a revocable copy, NOT permission to use it. */
#define _POSIX_C_SOURCE 200809L
#include "dsm.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net.h"

enum { ST_READY = 1, ST_FAILED = 2 };
enum { OP_NONE = 0, OP_ACQUIRE, OP_RELEASE, OP_BARRIER };
#define BAR_SLOTS 64 /* must match BAR_MAX in barrier.h */

typedef struct { uint8_t data[DSM_PAGE_SIZE]; uint64_t version; int valid; } cpage_t;

struct dsm_ctx {
    int fd, nid, nodes, timeout_ms;
    uint32_t pages;
    uint64_t run_id, next_req;      /* next_req: application thread only */
    atomic_int state, closing;
    pthread_t rx_thr;
    pthread_mutex_t mu, send_mu;
    pthread_cond_t cv;
    cpage_t *cache;                 /* [pages] */
    int held_page, held_mode;       /* -1 / 0 when nothing is granted (mu) */
    struct { int op; uint64_t req; uint32_t page; int mode, done; uint64_t version; uint32_t gen; } pend; /* (mu); page = barrier id for OP_BARRIER */
    struct { int used; uint32_t id, gen; } bgen[BAR_SLOTS]; /* passes completed per barrier id (application thread only) */
};

static int op_timeout_ms(void)
{
    const char *s = getenv("DSM_TIMEOUT_MS");
    long v = s ? strtol(s, NULL, 10) : 0;
    return v > 0 && v < 3600000 ? (int)v : 10000; /* RE-06 default */
}

static void fail(dsm_ctx_t *c)
{
    pthread_mutex_lock(&c->mu);
    atomic_store(&c->state, ST_FAILED);
    pthread_cond_broadcast(&c->cv); /* wake anyone waiting for a reply that will never come */
    pthread_mutex_unlock(&c->mu);
}

static int send_locked(dsm_ctx_t *c, const proto_hdr_t *h, const void *pl)
{
    pthread_mutex_lock(&c->send_mu);
    int r = net_send_frame(c->fd, h, pl, c->timeout_ms);
    pthread_mutex_unlock(&c->send_mu);
    return r;
}

static void on_grant(dsm_ctx_t *c, const proto_hdr_t *h, const uint8_t *pl, int *ok)
{
    pthread_mutex_lock(&c->mu);
    int good = c->pend.op == OP_ACQUIRE && !c->pend.done && c->pend.req == h->request_id &&
               c->pend.page == h->page_id && h->len >= PROTO_GRANT_LEN;
    if (good) {
        cpage_t *cp = &c->cache[h->page_id];
        uint64_t ver = proto_get64(pl);
        if (pl[8] == 1 && h->len == PROTO_GRANT_LEN + DSM_PAGE_SIZE) {
            memcpy(cp->data, pl + PROTO_GRANT_LEN, DSM_PAGE_SIZE);
            cp->version = ver; cp->valid = 1;
        } else if (!(pl[8] == 0 && h->len == PROTO_GRANT_LEN && cp->valid && cp->version == ver)) {
            good = 0; /* "no data" is only legal when our cached copy is exactly that version */
        }
    }
    if (good) {
        c->held_page = (int)h->page_id; c->held_mode = c->pend.mode;
        c->pend.done = 1;
        pthread_cond_broadcast(&c->cv);
    }
    pthread_mutex_unlock(&c->mu);
    *ok = good;
}

static void on_invalidate(dsm_ctx_t *c, const proto_hdr_t *h, int *ok)
{
    pthread_mutex_lock(&c->mu);
    int good = h->page_id < c->pages && h->len == 0 && c->held_page != (int)h->page_id;
    if (good) c->cache[h->page_id].valid = 0;     /* drop the copy BEFORE acknowledging */
    pthread_mutex_unlock(&c->mu);
    if (good) {
        proto_hdr_t a = { .type = MSG_INV_ACK, .node_id = (uint16_t)c->nid, .request_id = h->request_id, .page_id = h->page_id };
        good = send_locked(c, &a, NULL) == NET_OK;
    }
    *ok = good;
}

static void on_release_ok(dsm_ctx_t *c, const proto_hdr_t *h, const uint8_t *pl, int *ok)
{
    pthread_mutex_lock(&c->mu);
    int good = c->pend.op == OP_RELEASE && !c->pend.done && c->pend.req == h->request_id &&
               c->pend.page == h->page_id && h->len == PROTO_RELEASE_OK_LEN;
    if (good) {
        c->pend.version = proto_get64(pl);
        c->cache[h->page_id].version = c->pend.version; /* our copy IS the published one */
        c->held_page = -1; c->held_mode = 0;           /* released atomically with the reply: an INVALIDATE right behind it is legal */
        c->pend.done = 1;
        pthread_cond_broadcast(&c->cv);
    }
    pthread_mutex_unlock(&c->mu);
    *ok = good;
}

static void on_barrier_ok(dsm_ctx_t *c, const proto_hdr_t *h, const uint8_t *pl, int *ok)
{
    pthread_mutex_lock(&c->mu);
    int good = c->pend.op == OP_BARRIER && !c->pend.done && c->pend.req == h->request_id &&
               h->len == PROTO_BARRIER_LEN && proto_get32(pl) == c->pend.page && proto_get32(pl + 4) == c->pend.gen;
    if (good) { c->pend.done = 1; pthread_cond_broadcast(&c->cv); }
    pthread_mutex_unlock(&c->mu);
    *ok = good;
}

static void *rx_main(void *arg)
{
    dsm_ctx_t *c = arg;
    uint8_t pl[PROTO_MAX_PAYLOAD];
    for (;;) {
        proto_hdr_t h;
        int r = net_recv_frame(c->fd, &h, pl, -1), ok = 0;
        if (r != NET_OK) { if (!atomic_load(&c->closing)) fail(c); return NULL; }
        switch (h.type) {
        case MSG_GRANT:      on_grant(c, &h, pl, &ok); break;
        case MSG_INVALIDATE: on_invalidate(c, &h, &ok); break;
        case MSG_RELEASE_OK: on_release_ok(c, &h, pl, &ok); break;
        case MSG_BARRIER_OK: on_barrier_ok(c, &h, pl, &ok); break;
        default: break; /* ERROR / ABORT / anything unexpected ends the session */
        }
        if (!ok) { fail(c); return NULL; }
    }
}

dsm_ctx_t *DSM_init(const char *host, uint16_t port, int nodes, int nid)
{
    if (!host || port == 0 || nodes < 1 || nodes > DSM_MAX_NODES || nid < 0 || nid >= nodes) {
        errno = EINVAL;
        return NULL;
    }
    int tmo = op_timeout_ms();
    int fd = net_connect(host, port, tmo);
    if (fd < 0) {
        fprintf(stderr, "DSM_init: cannot connect to %s:%u: %s\n", host, port, fd == NET_TIMEOUT ? "timeout" : "refused/unreachable");
        return NULL;
    }
    uint8_t p[PROTO_HELLO_LEN], ok[PROTO_MAX_PAYLOAD];
    proto_put32(p, (uint32_t)nodes);
    proto_hdr_t h = { .type = MSG_HELLO, .node_id = (uint16_t)nid, .len = sizeof p, .request_id = 1 };
    int r = net_send_frame(fd, &h, p, tmo);
    if (r == NET_OK) r = net_recv_frame(fd, &h, ok, tmo); /* waits for the full set: poll with timeout, no spin */
    if (r != NET_OK) {
        fprintf(stderr, "DSM_init: handshake failed (%s)\n", r == NET_TIMEOUT ? "timeout waiting for all nodes" : "connection lost");
        errno = r == NET_TIMEOUT ? ETIMEDOUT : ECONNRESET;
        close(fd);
        return NULL;
    }
    if (h.type != MSG_HELLO_OK || h.len != PROTO_HELLO_OK_LEN) {
        fprintf(stderr, "DSM_init: rejected: %s\n", h.type == MSG_ERROR && h.len == 4 ? proto_err_str(proto_get32(ok)) : "unexpected reply");
        errno = EPROTO;
        close(fd);
        return NULL;
    }
    dsm_ctx_t *c = calloc(1, sizeof *c);
    uint32_t pages = proto_get32(ok);
    if (c) c->cache = calloc(pages, sizeof *c->cache);
    if (!c || !c->cache) { free(c); close(fd); return NULL; }
    c->fd = fd; c->nid = nid; c->nodes = nodes; c->timeout_ms = tmo;
    c->pages = pages;
    c->run_id = proto_get64(ok + 8);
    c->held_page = -1;
    atomic_init(&c->state, ST_READY);
    atomic_init(&c->closing, 0);
    pthread_mutex_init(&c->mu, NULL);
    pthread_mutex_init(&c->send_mu, NULL);
    pthread_cond_init(&c->cv, NULL);
    if (pthread_create(&c->rx_thr, NULL, rx_main, c) != 0) {
        pthread_cond_destroy(&c->cv); pthread_mutex_destroy(&c->mu); pthread_mutex_destroy(&c->send_mu);
        close(fd); free(c->cache); free(c);
        return NULL;
    }
    return c;
}

uint32_t DSM_num_pages(const dsm_ctx_t *ctx) { return ctx ? ctx->pages : 0; }

/* Waits (mu held) for the pending operation. Wall-clock deadline: a clock jump can stretch or
 * shrink it (shortcut: macOS has no CLOCK_MONOTONIC condvars; revisit in phase 6 if needed). */
static int wait_done(dsm_ctx_t *c)
{
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_sec += c->timeout_ms / 1000;
    dl.tv_nsec += (long)(c->timeout_ms % 1000) * 1000000L;
    if (dl.tv_nsec >= 1000000000L) { dl.tv_sec++; dl.tv_nsec -= 1000000000L; }
    while (!c->pend.done && atomic_load(&c->state) == ST_READY)
        if (pthread_cond_timedwait(&c->cv, &c->mu, &dl) == ETIMEDOUT) { errno = ETIMEDOUT; return -1; }
    if (!c->pend.done) { errno = ECONNRESET; return -1; }
    return 0;
}

void *DSM_acquire(dsm_ctx_t *c, uint32_t page_id, dsm_mode_t mode)
{
    if (!c || page_id >= c->pages || (mode != DSM_READ && mode != DSM_WRITE)) { errno = EINVAL; return NULL; }
    pthread_mutex_lock(&c->mu);
    if (atomic_load(&c->state) != ST_READY) { pthread_mutex_unlock(&c->mu); errno = ECONNRESET; return NULL; }
    if (c->held_page >= 0 || c->pend.op != OP_NONE) { pthread_mutex_unlock(&c->mu); errno = EBUSY; return NULL; }
    uint64_t req = ++c->next_req;
    c->pend.op = OP_ACQUIRE; c->pend.req = req; c->pend.page = page_id; c->pend.mode = (int)mode; c->pend.done = 0;
    pthread_mutex_unlock(&c->mu);

    uint8_t m = (uint8_t)mode;
    proto_hdr_t h = { .type = MSG_ACQUIRE, .node_id = (uint16_t)c->nid, .len = 1, .request_id = req, .page_id = page_id };
    int bad = send_locked(c, &h, &m) != NET_OK;
    pthread_mutex_lock(&c->mu);
    if (!bad) bad = wait_done(c) != 0;
    c->pend.op = OP_NONE;
    pthread_mutex_unlock(&c->mu);
    if (bad) { int e = errno ? errno : ECONNRESET; fail(c); errno = e; return NULL; }
    return c->cache[page_id].data;
}

int DSM_release(dsm_ctx_t *c, uint32_t page_id)
{
    if (!c) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&c->mu);
    int held = c->held_page, mode = c->held_mode;
    int st = atomic_load(&c->state);
    pthread_mutex_unlock(&c->mu);
    if (held < 0 || (uint32_t)held != page_id) { errno = EINVAL; return -1; }
    if (st != ST_READY) { errno = ECONNRESET; return -1; }

    uint64_t req = ++c->next_req;
    proto_hdr_t h = { .type = MSG_RELEASE, .node_id = (uint16_t)c->nid, .request_id = req, .page_id = page_id };
    if (mode == DSM_READ) { /* end of read: no reply; stream order guarantees later requests see it */
        pthread_mutex_lock(&c->mu); c->held_page = -1; c->held_mode = 0; pthread_mutex_unlock(&c->mu);
        if (send_locked(c, &h, NULL) != NET_OK) { fail(c); errno = ECONNRESET; return -1; }
        return 0;
    }
    pthread_mutex_lock(&c->mu);
    c->pend.op = OP_RELEASE; c->pend.req = req; c->pend.page = page_id; c->pend.done = 0;
    pthread_mutex_unlock(&c->mu);
    h.len = DSM_PAGE_SIZE; /* the whole page; the app has finished writing, the receiver never touches a held page */
    int bad = send_locked(c, &h, c->cache[page_id].data) != NET_OK;
    pthread_mutex_lock(&c->mu);
    if (!bad) bad = wait_done(c) != 0;
    c->pend.op = OP_NONE;
    pthread_mutex_unlock(&c->mu);
    if (bad) { int e = errno ? errno : ECONNRESET; fail(c); errno = e; return -1; }
    return 0;
}

int DSM_barrier(dsm_ctx_t *c, uint32_t barrier_id)
{
    if (!c) { errno = EINVAL; return -1; }
    int slot = -1;
    for (int i = 0; i < BAR_SLOTS; i++) {
        if (c->bgen[i].used && c->bgen[i].id == barrier_id) { slot = i; break; }
        if (!c->bgen[i].used && slot < 0) slot = i;
    }
    if (slot < 0) { errno = ENOSPC; return -1; }
    pthread_mutex_lock(&c->mu);
    int err = atomic_load(&c->state) != ST_READY ? ECONNRESET
            : (c->held_page >= 0 || c->pend.op != OP_NONE) ? EBUSY : 0; /* contract: no page acquired */
    if (err) { pthread_mutex_unlock(&c->mu); errno = err; return -1; }
    if (!c->bgen[slot].used) c->bgen[slot].id = barrier_id;
    uint64_t req = ++c->next_req;
    uint32_t gen = c->bgen[slot].gen;
    c->pend.op = OP_BARRIER; c->pend.req = req; c->pend.page = barrier_id; c->pend.gen = gen; c->pend.done = 0;
    pthread_mutex_unlock(&c->mu);

    uint8_t p[PROTO_BARRIER_LEN];
    proto_put32(p, barrier_id); proto_put32(p + 4, gen);
    proto_hdr_t h = { .type = MSG_BARRIER, .node_id = (uint16_t)c->nid, .len = sizeof p, .request_id = req };
    int bad = send_locked(c, &h, p) != NET_OK;
    pthread_mutex_lock(&c->mu);
    if (!bad) bad = wait_done(c) != 0; /* a session failure broadcasts `cv`: waiters never sleep through an abort */
    c->pend.op = OP_NONE;
    pthread_mutex_unlock(&c->mu);
    if (bad) { int e = errno ? errno : ECONNRESET; fail(c); errno = e; return -1; }
    c->bgen[slot].used = 1;
    c->bgen[slot].gen++;
    return 0;
}

int DSM_finalize(dsm_ctx_t *c)
{
    if (!c) return -1;
    pthread_mutex_lock(&c->mu);
    int ok = atomic_load(&c->state) == ST_READY, busy = c->held_page >= 0;
    pthread_mutex_unlock(&c->mu);
    if (busy && ok) { errno = EBUSY; return -1; } /* contract: only without an acquired page */
    atomic_store(&c->closing, 1);
    if (ok) {
        proto_hdr_t h = { .type = MSG_BYE, .node_id = (uint16_t)c->nid, .request_id = ++c->next_req };
        if (send_locked(c, &h, NULL) != NET_OK) ok = 0;
    }
    shutdown(c->fd, SHUT_RDWR); /* wakes the receiver thread out of poll/recv */
    pthread_join(c->rx_thr, NULL);
    close(c->fd);
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
    pthread_mutex_destroy(&c->send_mu);
    free(c->cache);
    free(c);
    return ok ? 0 : -1;
}
