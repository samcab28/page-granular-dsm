/* Phase 4: barrier state machine (pure) unit tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "barrier.h"
#include "proto.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static barset_t s;
static int rel;
static uint64_t reqs[DSM_MAX_NODES];
static uint32_t dg;
static int arrive(int n, uint32_t id, uint32_t g, uint64_t r) { return bar_arrive(&s, n, id, g, r, &rel, reqs, &dg); }

int main(void)
{
    bar_init(&s, 3);
    CHECK(arrive(0, 5, 0, 10) == 0 && !rel);
    CHECK(arrive(1, 5, 0, 11) == 0 && !rel && bar_waiting(&s));
    CHECK(arrive(0, 5, 0, 12) == ERR_BAD_BARRIER);            /* second arrival of the same generation */
    CHECK(arrive(2, 5, 1, 13) == ERR_BAD_BARRIER);            /* generation not open yet */
    CHECK(arrive(3, 5, 0, 14) == ERR_BAD_NODE);
    CHECK(arrive(2, 5, 0, 15) == 0 && rel && dg == 0);        /* last one releases everybody */
    CHECK(reqs[0] == 10 && reqs[1] == 11 && reqs[2] == 15);   /* each reply correlates with its own request */
    CHECK(!bar_waiting(&s));
    CHECK(arrive(1, 5, 1, 20) == 0 && !rel);                  /* fast node re-enters: generation 1 is open */
    CHECK(arrive(0, 5, 0, 21) == ERR_BAD_BARRIER);            /* stale generation */
    CHECK(arrive(0, 6, 0, 22) == 0 && !rel);                  /* ids are independent */
    CHECK(arrive(0, 7, 3, 23) == ERR_BAD_BARRIER);            /* new ids start at generation 0 */
    CHECK(arrive(0, 5, 1, 24) == 0 && arrive(2, 5, 1, 25) == 0 && rel && dg == 1);

    bar_init(&s, 1);                                           /* N=1: every arrival releases */
    for (uint32_t g = 0; g < 5; g++) CHECK(arrive(0, 1, g, g) == 0 && rel && dg == g);

    bar_init(&s, 2);                                           /* table full */
    for (uint32_t id = 0; id < BAR_MAX; id++) CHECK(arrive(0, id, 0, 1) == 0);
    CHECK(arrive(0, BAR_MAX, 0, 1) == ERR_BAD_BARRIER);
    CHECK(arrive(1, 3, 0, 1) == 0 && rel);                     /* existing ids still work */

    /* model: 4 nodes in random order, 3 ids, 500 generations each: exactly 1 release per generation */
    bar_init(&s, 4);
    uint32_t gen[4][3] = {{0}}, passed[3] = {0};
    int arrived_now[3][4] = {{0}};
    unsigned x = 12345;
    for (int step = 0; step < 20000; step++) {
        x = x * 1103515245u + 12345u;
        int n = (int)((x >> 16) % 4), id = (int)((x >> 8) % 3);
        if (arrived_now[id][n] || gen[n][id] >= 500) continue;
        CHECK(arrive(n, (uint32_t)id, gen[n][id], 1) == 0);
        arrived_now[id][n] = 1;
        if (rel) {
            CHECK(dg == passed[id]);                           /* releases come in order */
            passed[id]++;
            for (int k = 0; k < 4; k++) { CHECK(arrived_now[id][k]); arrived_now[id][k] = 0; gen[k][id]++; }
        }
    }
    CHECK(passed[0] == 500 && passed[1] == 500 && passed[2] == 500);
    puts("t_04_bar OK");
    return 0;
}
