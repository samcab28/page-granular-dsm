/* Reusable collective barriers. PURE state (no I/O). A barrier is identified by (id, generation):
 * each node counts its own passes through an id; the coordinator accepts exactly one arrival per
 * node per generation, and only for the generation currently open. Completing a generation opens
 * the next one, so a fast node may arrive for g+1 right after being released from g. */
#ifndef BARRIER_H
#define BARRIER_H

#include <stdint.h>
#include "dsm.h"

#define BAR_MAX 64 /* distinct barrier ids per session */

typedef struct {
    int used;
    uint32_t id, gen;               /* gen = generation currently open */
    uint8_t arrived;                /* node bitmask for that generation */
    uint64_t req[DSM_MAX_NODES];    /* each arrival's request_id, to answer it */
} bar_t;

typedef struct { int nodes; bar_t b[BAR_MAX]; } barset_t;

void bar_init(barset_t *s, int nodes);
/* 0 or ERR_BAD_BARRIER / ERR_BAD_NODE (nothing changes on error). *released = 1 when this arrival
 * completed the generation: reqs[] and *done_gen are then valid and the next generation is open. */
int bar_arrive(barset_t *s, int nid, uint32_t id, uint32_t gen, uint64_t req,
               int *released, uint64_t reqs[DSM_MAX_NODES], uint32_t *done_gen);
/* Some node is already blocked in an unfinished generation. */
int bar_waiting(const barset_t *s);

#endif
