#include "barrier.h"

#include <string.h>
#include "proto.h"

void bar_init(barset_t *s, int nodes) { memset(s, 0, sizeof *s); s->nodes = nodes; }

int bar_arrive(barset_t *s, int nid, uint32_t id, uint32_t gen, uint64_t req,
               int *released, uint64_t reqs[DSM_MAX_NODES], uint32_t *done_gen)
{
    *released = 0;
    if (nid < 0 || nid >= s->nodes) return ERR_BAD_NODE;
    bar_t *b = NULL, *free_slot = NULL;
    for (int i = 0; i < BAR_MAX; i++) {
        if (s->b[i].used && s->b[i].id == id) { b = &s->b[i]; break; }
        if (!s->b[i].used && !free_slot) free_slot = &s->b[i];
    }
    if (!b) {
        if (!free_slot || gen != 0) return ERR_BAD_BARRIER; /* new ids start at generation 0 */
        b = free_slot;
        b->used = 1; b->id = id; b->gen = 0; b->arrived = 0;
    }
    uint8_t bit = (uint8_t)(1u << nid);
    if (gen != b->gen || (b->arrived & bit)) return ERR_BAD_BARRIER;
    b->arrived |= bit;
    b->req[nid] = req;
    if (b->arrived != (uint8_t)((1u << s->nodes) - 1u)) return 0;
    memcpy(reqs, b->req, sizeof b->req);
    *done_gen = b->gen;
    b->gen++;
    b->arrived = 0;
    *released = 1;
    return 0;
}

int bar_waiting(const barset_t *s)
{
    for (int i = 0; i < BAR_MAX; i++) if (s->b[i].used && s->b[i].arrived) return 1;
    return 0;
}
