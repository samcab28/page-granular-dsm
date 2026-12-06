/* dsm_manager: central coordinator. Single thread + poll(): it never blocks waiting for a
 * peer, so a slow or fragmenting node cannot stall the others (RF-07).
 * Phase 2: registration (1..N nodes, unique ids, no late joins), HELLO_OK barrier-by-event,
 * BYE/ABORT. Policy (RE-07): losing a registered node aborts the whole session. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "barrier.h"
#include "log.h"
#include "net.h"
#include "page_dir.h"

#define MAXC 16 /* simultaneous connections (registered + not yet registered) */

typedef struct { int fd; int nid; net_rx_t rx; } conn_t;

static struct {
    int nodes, pages, timeout_ms, listen_fd, registered, byes, active;
    uint64_t run_id;
    dsm_log_t *log;
    dir_t *dir;
    barset_t bars;
    conn_t conns[MAXC];
    int taken[DSM_MAX_NODES];
} g;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void send_code(int fd, uint8_t type, uint64_t req, uint32_t code)
{
    uint8_t p[4];
    proto_put32(p, code);
    proto_hdr_t h = { .type = type, .len = 4, .request_id = req };
    net_send_frame(fd, &h, p, 1000); /* best effort: peer may already be gone */
}

static void drop(conn_t *c)
{
    if (c->nid >= 0) { g.taken[c->nid] = 0; if (!g.active) g.registered--; }
    close(c->fd);
    c->fd = -1;
    c->nid = -1;
}

static void shutdown_all(int rc, const char *event, const char *why)
{
    log_event(g.log, -1, 0, 0, event, "%s", why);
    for (int i = 0; i < MAXC; i++)
        if (g.conns[i].fd >= 0) {
            if (g.conns[i].nid >= 0 && rc != 0) send_code(g.conns[i].fd, MSG_ABORT, 0, ERR_SESSION);
            close(g.conns[i].fd);
        }
    close(g.listen_fd);
    free(g.dir);
    log_close(g.log);
    exit(rc);
}

static void reject(conn_t *c, uint64_t req, uint32_t code, int nid)
{
    log_event(g.log, nid, req, 0, "reject", "code=%u reason=%s", code, proto_err_str(code));
    send_code(c->fd, MSG_ERROR, req, code);
    drop(c);
}

static void on_hello(conn_t *c, const proto_hdr_t *h, const uint8_t *pl)
{
    if (h->type != MSG_HELLO || h->len != PROTO_HELLO_LEN) { reject(c, h->request_id, ERR_BAD_REQUEST, -1); return; }
    if ((int)proto_get32(pl) != g.nodes) { reject(c, h->request_id, ERR_BAD_NODES, h->node_id); return; }
    if (h->node_id >= g.nodes) { reject(c, h->request_id, ERR_BAD_NODE, h->node_id); return; }
    if (g.taken[h->node_id]) { reject(c, h->request_id, ERR_DUP_NODE, h->node_id); return; }
    c->nid = h->node_id;
    g.taken[c->nid] = 1;
    g.registered++;
    log_event(g.log, c->nid, h->request_id, 0, "register", "registered=%d/%d", g.registered, g.nodes);
    if (g.registered < g.nodes) return;
    g.active = 1; /* full set present: session starts, no later joins */
    log_event(g.log, -1, 0, 0, "session_start", "nodes=%d pages=%d", g.nodes, g.pages);
    uint8_t ok[PROTO_HELLO_OK_LEN];
    proto_put32(ok, (uint32_t)g.pages);
    proto_put32(ok + 4, (uint32_t)g.nodes);
    proto_put64(ok + 8, g.run_id);
    for (int i = 0; i < MAXC; i++)
        if (g.conns[i].fd >= 0 && g.conns[i].nid >= 0) {
            proto_hdr_t o = { .type = MSG_HELLO_OK, .node_id = (uint16_t)g.conns[i].nid, .len = sizeof ok };
            if (net_send_frame(g.conns[i].fd, &o, ok, 1000) != NET_OK)
                shutdown_all(1, "abort", "cannot deliver HELLO_OK");
        }
}

static conn_t *conn_of(int nid)
{
    for (int i = 0; i < MAXC; i++) if (g.conns[i].fd >= 0 && g.conns[i].nid == nid) return &g.conns[i];
    return NULL;
}

static int popcount8(unsigned v) { int n = 0; for (; v; v >>= 1) n += (int)(v & 1u); return n; }

/* Performs the directory's actions in order. A failed send means the peer is gone: abort. */
static void exec_actions(const dir_out_t *o)
{
    for (int i = 0; i < o->n; i++) {
        const dir_act_t *a = &o->a[i];
        const dir_page_t *p = dir_page(g.dir, a->page);
        uint8_t buf[PROTO_MAX_PAYLOAD];
        proto_hdr_t h = { .node_id = a->nid, .request_id = a->req, .page_id = a->page };
        conn_t *t = conn_of(a->nid);
        if (!t) shutdown_all(1, "abort", "action for an unregistered node");
        if (a->kind == ACT_GRANT) {
            proto_put64(buf, a->version);
            buf[8] = a->with_data;
            h.type = MSG_GRANT; h.len = PROTO_GRANT_LEN;
            if (a->with_data) { memcpy(buf + PROTO_GRANT_LEN, dir_data(g.dir, a->page), DSM_PAGE_SIZE); h.len += DSM_PAGE_SIZE; }
            log_event(g.log, a->nid, a->req, a->page, "grant", "mode=%c ver=%llu data=%d writer=%d readers=%d pending=%d",
                      a->mode == DSM_WRITE ? 'W' : 'R', (unsigned long long)a->version, a->with_data,
                      p->writer, popcount8(p->readers), popcount8(p->pending));
        } else if (a->kind == ACT_INVALIDATE) {
            h.type = MSG_INVALIDATE; h.len = 0;
            log_event(g.log, a->nid, a->req, a->page, "invalidate", "for=%d pending=%d", a->by, popcount8(p->pending));
        } else {
            proto_put64(buf, a->version);
            h.type = MSG_RELEASE_OK; h.len = PROTO_RELEASE_OK_LEN;
            log_event(g.log, a->nid, a->req, a->page, "publish", "ver=%llu", (unsigned long long)a->version);
        }
        if (net_send_frame(t->fd, &h, buf, 1000) != NET_OK) shutdown_all(1, "abort", "cannot deliver message");
    }
}

/* Invalid request in an active session: explicit rejection of the offender, then controlled abort. */
static void violation(conn_t *c, const proto_hdr_t *h, uint32_t code)
{
    char why[96];
    log_event(g.log, c->nid, h->request_id, h->page_id, "error", "code=%u reason=%s", code, proto_err_str(code));
    send_code(c->fd, MSG_ERROR, h->request_id, code);
    snprintf(why, sizeof why, "node %d violated the protocol: %s", c->nid, proto_err_str(code));
    shutdown_all(1, "abort", why);
}

static void on_frame(conn_t *c, const proto_hdr_t *h, const uint8_t *pl)
{
    if (c->nid < 0) { on_hello(c, h, pl); return; }
    if (g.active && h->node_id != c->nid) { violation(c, h, ERR_BAD_REQUEST); return; }
    if (h->type == MSG_BYE) {
        log_event(g.log, c->nid, h->request_id, 0, "bye", "%s", "");
        if (g.active && dir_holds(g.dir, c->nid)) { violation(c, h, ERR_BUSY); return; } /* leaving mid-access */
        if (g.active && bar_waiting(&g.bars)) { violation(c, h, ERR_BAD_BARRIER); return; } /* waiters would hang: abort wakes them */
        int active = g.active, gone = c->nid;
        drop(c);
        for (int pg = 0; active && pg < g.pages; pg++) { /* it will never ACK an invalidation again */
            dir_out_t o;
            dir_node_leave(g.dir, gone, (uint32_t)pg, &o);
            exec_actions(&o);
        }
        if (active && ++g.byes == g.nodes) shutdown_all(0, "session_end", "all nodes finalized");
        return;
    }
    if (!g.active) { violation(c, h, ERR_BAD_REQUEST); return; }
    dir_out_t o;
    int rc;
    switch (h->type) {
    case MSG_ACQUIRE:
        if (h->len != PROTO_ACQUIRE_LEN) { violation(c, h, ERR_BAD_REQUEST); return; }
        log_event(g.log, c->nid, h->request_id, h->page_id, "acquire", "mode=%c", pl[0] == DSM_WRITE ? 'W' : 'R');
        rc = dir_acquire(g.dir, c->nid, h->page_id, pl[0], h->request_id, &o);
        break;
    case MSG_RELEASE:
        log_event(g.log, c->nid, h->request_id, h->page_id, "release", "bytes=%u", h->len);
        rc = dir_release(g.dir, c->nid, h->page_id, pl, h->len, h->request_id, &o);
        break;
    case MSG_INV_ACK:
        log_event(g.log, c->nid, h->request_id, h->page_id, "inv_ack", "for=%d len=%u",
                  h->page_id < (uint32_t)g.pages && dir_page(g.dir, h->page_id)->qn ? dir_page(g.dir, h->page_id)->q[0].nid : -1, h->len);
        rc = h->len ? (int)ERR_BAD_REQUEST : dir_inv_ack(g.dir, c->nid, h->page_id, h->request_id, &o);
        break;
    case MSG_BARRIER: {
        int released;
        uint64_t reqs[DSM_MAX_NODES];
        uint32_t done;
        if (h->len != PROTO_BARRIER_LEN) { violation(c, h, ERR_BAD_REQUEST); return; }
        if (dir_holds(g.dir, c->nid)) { violation(c, h, ERR_BUSY); return; } /* no barrier with an acquired page */
        uint32_t id = proto_get32(pl), gen = proto_get32(pl + 4);
        rc = bar_arrive(&g.bars, c->nid, id, gen, h->request_id, &released, reqs, &done);
        if (rc) { violation(c, h, (uint32_t)rc); return; }
        log_event(g.log, c->nid, h->request_id, 0, "barrier_arrive", "id=%u gen=%u", id, gen);
        if (released) {
            log_event(g.log, -1, 0, 0, "barrier_release", "id=%u gen=%u", id, done);
            for (int n = 0; n < g.nodes; n++) {
                conn_t *t = conn_of(n);
                uint8_t p[PROTO_BARRIER_LEN];
                proto_put32(p, id); proto_put32(p + 4, done);
                proto_hdr_t o = { .type = MSG_BARRIER_OK, .node_id = (uint16_t)n, .len = sizeof p, .request_id = reqs[n] };
                if (!t || net_send_frame(t->fd, &o, p, 1000) != NET_OK) shutdown_all(1, "abort", "cannot deliver BARRIER_OK");
            }
        }
        return;
    }
    default:
        rc = ERR_BAD_REQUEST;
    }
    if (rc) { violation(c, h, (uint32_t)rc); return; }
    exec_actions(&o);
}

static void on_readable(conn_t *c)
{
    int r = net_rx_fill(c->fd, &c->rx);
    if (r == NET_AGAIN) return;
    if (r == NET_OK) {
        proto_hdr_t h;
        const uint8_t *pl;
        int n;
        while (c->fd >= 0 && (n = net_rx_next(&c->rx, &h, &pl)) == NET_OK) {
            on_frame(c, &h, pl);
            if (c->fd >= 0) net_rx_pop(&c->rx);
        }
        if (c->fd < 0 || n == NET_AGAIN) return;
        r = NET_PROTO; /* malformed header: treat the peer as lost */
    }
    if (c->nid < 0) { log_event(g.log, -1, 0, 0, "drop", "unregistered peer r=%d", r); drop(c); return; }
    int nid = c->nid;
    char why[64];
    snprintf(why, sizeof why, "node %d lost (r=%d)", nid, r);
    shutdown_all(1, "abort", why);
}

static int parse_int(const char *s, long lo, long hi, int *out)
{
    char *e;
    errno = 0;
    long v = strtol(s, &e, 10);
    if (errno || *s == '\0' || *e != '\0' || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

static int usage(const char *why)
{
    fprintf(stderr, "dsm_manager: %s\nusage: dsm_manager --nodes N(1-4) --pages P(1-256) [--port 0-65535] "
                    "[--bind ADDR] [--timeout-ms T] [--log FILE]\n", why);
    return 2;
}

int main(int argc, char **argv)
{
    int port = 0;
    const char *bind_addr = "127.0.0.1", *logpath = NULL;
    g.nodes = 0; g.pages = 0; g.timeout_ms = 10000;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc) return usage("missing value");
        const char *k = argv[i], *v = argv[i + 1];
        int bad = 0;
        if (!strcmp(k, "--nodes")) bad = parse_int(v, 1, DSM_MAX_NODES, &g.nodes);
        else if (!strcmp(k, "--pages")) bad = parse_int(v, 1, DSM_MAX_PAGES, &g.pages);
        else if (!strcmp(k, "--port")) bad = parse_int(v, 0, 65535, &port);
        else if (!strcmp(k, "--timeout-ms")) bad = parse_int(v, 1, 3600000, &g.timeout_ms);
        else if (!strcmp(k, "--bind")) bind_addr = v;
        else if (!strcmp(k, "--log")) logpath = v;
        else return usage("unknown option");
        if (bad) return usage("invalid value");
    }
    if (!g.nodes || !g.pages) return usage("--nodes and --pages are required");

    for (int i = 0; i < MAXC; i++) { g.conns[i].fd = -1; g.conns[i].nid = -1; net_rx_init(&g.conns[i].rx); }
    g.run_id = ((uint64_t)time(NULL) << 20) ^ (uint64_t)getpid();
    uint16_t bound;
    g.listen_fd = net_listen(bind_addr, (uint16_t)port, &bound);
    if (g.listen_fd < 0) { perror("dsm_manager: listen"); return 1; }
    g.log = logpath ? log_open(logpath, "manager", g.run_id) : NULL;
    if (logpath && !g.log) { perror("dsm_manager: log"); return 1; }
    bar_init(&g.bars, g.nodes);
    g.dir = dir_new(g.pages);
    if (!g.dir) { perror("dsm_manager: dir"); return 1; }
    log_event(g.log, -1, 0, 0, "listening", "port=%u nodes=%d pages=%d", bound, g.nodes, g.pages);
    printf("LISTENING %u\n", bound);
    fflush(stdout);

    int64_t deadline = now_ms() + g.timeout_ms; /* registration window only */
    for (;;) {
        struct pollfd pf[MAXC + 1];
        int idx[MAXC + 1], n = 1;
        pf[0] = (struct pollfd){ .fd = g.listen_fd, .events = POLLIN };
        for (int i = 0; i < MAXC; i++)
            if (g.conns[i].fd >= 0) { pf[n] = (struct pollfd){ .fd = g.conns[i].fd, .events = POLLIN }; idx[n++] = i; }
        int to = -1;
        if (!g.active) { int64_t left = deadline - now_ms(); to = left > 0 ? (int)left : 0; }
        int r = poll(pf, (nfds_t)n, to);
        if (r < 0) { if (errno == EINTR) continue; perror("dsm_manager: poll"); shutdown_all(1, "abort", "poll failed"); }
        if (r == 0) {
            for (int i = 0; i < MAXC; i++)
                if (g.conns[i].fd >= 0 && g.conns[i].nid >= 0) send_code(g.conns[i].fd, MSG_ERROR, 0, ERR_SESSION);
            shutdown_all(1, "abort", "registration timeout");
        }
        if (pf[0].revents & POLLIN) {
            int fd = accept(g.listen_fd, NULL, NULL);
            if (fd >= 0) {
                net_prepare(fd);
                int slot = -1;
                for (int i = 0; i < MAXC && slot < 0; i++) if (g.conns[i].fd < 0) slot = i;
                if (g.active || slot < 0) { /* late join or table full */
                    log_event(g.log, -1, 0, 0, "reject", "late_or_full active=%d", g.active);
                    send_code(fd, MSG_ERROR, 0, ERR_SESSION);
                    close(fd);
                } else {
                    g.conns[slot].fd = fd; g.conns[slot].nid = -1; net_rx_init(&g.conns[slot].rx);
                }
            }
        }
        for (int k = 1; k < n; k++)
            if ((pf[k].revents & (POLLIN | POLLHUP | POLLERR)) && g.conns[idx[k]].fd == pf[k].fd)
                on_readable(&g.conns[idx[k]]);
    }
}
