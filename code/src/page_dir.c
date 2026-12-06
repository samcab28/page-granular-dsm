#include "page_dir.h"
#include "proto.h"

#include <stdlib.h>
#include <string.h>

dir_t *dir_new(int npages)
{
    if (npages < 1 || npages > DSM_MAX_PAGES) return NULL;
    dir_t *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->npages = npages;
    for (int i = 0; i < DSM_MAX_NODES; i++) d->hold[i] = -1;
    for (int i = 0; i < npages; i++) d->pg[i].writer = -1;
    return d;
}

static void emit(dir_out_t *o, dir_act_t a) { o->a[o->n++] = a; }

static void pop(dir_page_t *p)
{
    memmove(&p->q[0], &p->q[1], (size_t)(p->qn - 1) * sizeof p->q[0]);
    p->qn--;
}

static void grant(dir_page_t *p, uint32_t pn, const dir_req_t *r, dir_out_t *o)
{
    uint8_t bit = (uint8_t)(1u << r->nid);
    int hit = (p->cached & bit) && p->cver[r->nid] == p->version;
    p->cached |= bit;
    p->cver[r->nid] = p->version;
    emit(o, (dir_act_t){ .kind = ACT_GRANT, .nid = r->nid, .mode = r->mode, .with_data = !hit,
                         .page = pn, .req = r->req, .version = p->version });
}

/* Grants whatever the head of the queue allows. Called after every state change. */
static void advance(dir_page_t *p, uint32_t pn, dir_out_t *o)
{
    while (p->qn) {
        dir_req_t r = p->q[0];
        if (r.mode == DSM_READ) {
            if (p->writer >= 0) return;
            grant(p, pn, &r, o);
            pop(p);
            p->readers |= (uint8_t)(1u << r.nid);
            continue;
        }
        if (p->writer >= 0 || p->readers) return;         /* previous accesses must finish */
        if (!p->inv_started) {
            p->inv_started = 1;
            p->pending = p->cached & (uint8_t)~(1u << r.nid);
            for (int n = 0; n < DSM_MAX_NODES; n++)
                if (p->pending & (1u << n))
                    emit(o, (dir_act_t){ .kind = ACT_INVALIDATE, .nid = (uint8_t)n, .by = r.nid,
                                         .page = pn, .req = r.req, .version = p->version });
        }
        if (p->pending) return;                           /* all ACKs first */
        grant(p, pn, &r, o);
        pop(p);
        p->writer = r.nid;
        p->inv_started = 0;
        return;
    }
}

int dir_acquire(dir_t *d, int nid, uint32_t page, int mode, uint64_t req, dir_out_t *o)
{
    o->n = 0;
    if (nid < 0 || nid >= DSM_MAX_NODES) return ERR_BAD_NODE;
    if (page >= (uint32_t)d->npages) return ERR_BAD_PAGE;
    if (mode != DSM_READ && mode != DSM_WRITE) return ERR_BAD_MODE;
    if (d->hold[nid] >= 0) return ERR_BUSY;
    dir_page_t *p = &d->pg[page];
    p->q[p->qn++] = (dir_req_t){ .nid = (uint8_t)nid, .mode = (uint8_t)mode, .req = req };
    d->hold[nid] = (int)page;
    advance(p, page, o);
    return 0;
}

int dir_release(dir_t *d, int nid, uint32_t page, const uint8_t *data, uint32_t len, uint64_t req, dir_out_t *o)
{
    o->n = 0;
    if (nid < 0 || nid >= DSM_MAX_NODES) return ERR_BAD_NODE;
    if (page >= (uint32_t)d->npages) return ERR_BAD_PAGE;
    if (d->hold[nid] != (int)page) return ERR_NOT_HOLDER;
    dir_page_t *p = &d->pg[page];
    if (p->writer == nid) {
        if (len != DSM_PAGE_SIZE) return ERR_BAD_REQUEST;  /* an incomplete page is never published */
        memcpy(p->data, data, DSM_PAGE_SIZE);
        p->version++;
        p->writer = -1;
        p->cached |= (uint8_t)(1u << nid);                 /* the writer keeps the copy it just published */
        p->cver[nid] = p->version;
        d->hold[nid] = -1;
        emit(o, (dir_act_t){ .kind = ACT_RELEASE_OK, .nid = (uint8_t)nid, .page = page, .req = req, .version = p->version });
    } else if (p->readers & (1u << nid)) {
        if (len != 0) return ERR_BAD_REQUEST;
        p->readers &= (uint8_t)~(1u << nid);
        d->hold[nid] = -1;
    } else {
        return ERR_NOT_HOLDER;                             /* still queued, not granted */
    }
    advance(p, page, o);
    return 0;
}

int dir_inv_ack(dir_t *d, int nid, uint32_t page, uint64_t req, dir_out_t *o)
{
    o->n = 0;
    if (nid < 0 || nid >= DSM_MAX_NODES) return ERR_BAD_NODE;
    if (page >= (uint32_t)d->npages) return ERR_BAD_PAGE;
    dir_page_t *p = &d->pg[page];
    /* Only the head WRITE has invalidations in flight; a duplicate finds its bit already cleared. */
    if (!p->inv_started || !(p->pending & (1u << nid)) || p->q[0].req != req) return ERR_BAD_ACK;
    p->pending &= (uint8_t)~(1u << nid);
    p->cached &= (uint8_t)~(1u << nid);
    advance(p, page, o);
    return 0;
}

void dir_node_leave(dir_t *d, int nid, uint32_t page, dir_out_t *o)
{
    o->n = 0;
    if (nid < 0 || nid >= DSM_MAX_NODES || page >= (uint32_t)d->npages) return;
    dir_page_t *p = &d->pg[page];
    uint8_t bit = (uint8_t)(1u << nid);
    p->cached &= (uint8_t)~bit;
    if (p->inv_started && (p->pending & bit)) p->pending &= (uint8_t)~bit;
    advance(p, page, o);
}

const uint8_t *dir_data(const dir_t *d, uint32_t page) { return d->pg[page].data; }
const dir_page_t *dir_page(const dir_t *d, uint32_t page) { return &d->pg[page]; }
int dir_holds(const dir_t *d, int nid) { return d->hold[nid] >= 0; }

const char *dir_check(const dir_t *d)
{
    for (int i = 0; i < d->npages; i++) {
        const dir_page_t *p = &d->pg[i];
        if (p->writer >= 0 && p->readers) return "writer and readers coexist";
        if (p->writer >= 0 && (p->cached & ~(1u << p->writer))) return "writer with other valid copies";
        if (p->pending & ~p->cached) return "pending ACK without cached copy";
        if (p->qn > DIR_MAXQ) return "queue overflow";
    }
    return NULL;
}
