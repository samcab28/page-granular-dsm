/* Public DSM API (explicit acquire/release, page-granular SWMR).
 * Ownership: the pointer returned by DSM_acquire belongs to the library; it is
 * valid only between DSM_acquire and the matching DSM_release. A cached copy
 * is NOT permission to access the page: only an active acquire is. */
#ifndef DSM_H
#define DSM_H

#include <stddef.h>
#include <stdint.h>

#define DSM_PAGE_SIZE 4096u
#define DSM_MAX_NODES 4
#define DSM_MAX_PAGES 256

typedef enum { DSM_READ = 1, DSM_WRITE = 2 } dsm_mode_t;

typedef struct dsm_ctx dsm_ctx_t;

/* Connects, validates the session and waits for all `nodes`. NULL on error. */
dsm_ctx_t *DSM_init(const char *host, uint16_t port, int nodes, int nid);
/* Pages in the shared region (valid page_id: 0..n-1). 0 if ctx is NULL. */
uint32_t DSM_num_pages(const dsm_ctx_t *ctx);
/* Blocks until authorised with current data. Local page pointer, NULL on error. */
void *DSM_acquire(dsm_ctx_t *ctx, uint32_t page_id, dsm_mode_t mode);
/* WRITE: publishes the whole page and waits for confirmation. 0 ok, -1 error. */
int DSM_release(dsm_ctx_t *ctx, uint32_t page_id);
/* Reusable collective barrier; requires no page acquired. 0 ok, -1 error. */
int DSM_barrier(dsm_ctx_t *ctx, uint32_t barrier_id);
/* Closes the session and frees sockets, memory and threads. No page acquired. */
int DSM_finalize(dsm_ctx_t *ctx);

#endif
