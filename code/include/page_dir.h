/* Page directory: the coordinator's per-page state machine. PURE: no sockets, no clocks.
 * Every call validates first (no state change on error), then returns the actions the caller
 * must perform IN ORDER (e.g. RELEASE_OK before the grants it unblocks).
 *
 * Per page: committed data + version, active writer (or -1), active readers, which nodes hold
 * a cached copy (and its version), nodes whose INV_ACK is awaited, and a FIFO of requests.
 * Rules: a WRITE at the head waits for active accesses, then invalidates every other cached
 * copy and is granted only when all ACKs arrived; consecutive READs at the head are granted
 * together; a READ never overtakes a queued WRITE. */
#ifndef PAGE_DIR_H
#define PAGE_DIR_H

#include <stdint.h>
#include "dsm.h"

#define DIR_MAXQ   DSM_MAX_NODES /* a node has at most one outstanding request in total */
#define DIR_MAXACT 16

enum { ACT_GRANT = 1, ACT_INVALIDATE, ACT_RELEASE_OK };

typedef struct {
    uint8_t kind;
    uint8_t nid;       /* destination node */
    uint8_t mode;      /* GRANT: DSM_READ / DSM_WRITE */
    uint8_t with_data; /* GRANT: committed page must be sent (cache invalid or other version) */
    uint8_t by;        /* INVALIDATE: node whose WRITE caused it */
    uint32_t page;
    uint64_t req;      /* request_id to echo */
    uint64_t version;  /* GRANT: version served; RELEASE_OK: version just published */
} dir_act_t;

typedef struct { dir_act_t a[DIR_MAXACT]; int n; } dir_out_t;

typedef struct { uint8_t nid, mode; uint64_t req; } dir_req_t;

typedef struct {
    uint8_t data[DSM_PAGE_SIZE];
    uint64_t version;
    int writer;                     /* -1: none */
    uint8_t readers, cached, pending; /* node bitmasks */
    uint64_t cver[DSM_MAX_NODES];   /* version of each node's cached copy (valid if cached bit) */
    dir_req_t q[DIR_MAXQ];
    int qn, inv_started;
} dir_page_t;

typedef struct {
    int npages;
    int hold[DSM_MAX_NODES];        /* page requested or held by the node, -1 none */
    dir_page_t pg[DSM_MAX_PAGES];
} dir_t;

dir_t *dir_new(int npages);         /* NULL on bad size/oom */
/* All return 0 or an ERR_* code. */
int dir_acquire(dir_t *d, int nid, uint32_t page, int mode, uint64_t req, dir_out_t *o);
int dir_release(dir_t *d, int nid, uint32_t page, const uint8_t *data, uint32_t len, uint64_t req, dir_out_t *o);
int dir_inv_ack(dir_t *d, int nid, uint32_t page, uint64_t req, dir_out_t *o);

/* A node that left the session (BYE) holds no copies and will never ACK: forget its cache entry on
 * `page` and count any awaited ACK as done. Precondition: !dir_holds(nid). Call once per page. */
void dir_node_leave(dir_t *d, int nid, uint32_t page, dir_out_t *o);

const uint8_t *dir_data(const dir_t *d, uint32_t page);
const dir_page_t *dir_page(const dir_t *d, uint32_t page);
int dir_holds(const dir_t *d, int nid);   /* node has an outstanding/active page */
/* Structural invariants (SWMR). 0 ok, else a description of the first violation. */
const char *dir_check(const dir_t *d);

#endif
