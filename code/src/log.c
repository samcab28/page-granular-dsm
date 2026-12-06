#define _POSIX_C_SOURCE 200809L
#include "log.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct dsm_log {
    FILE *f;
    const char *component;
    uint64_t run_id, seq;
    pthread_mutex_t mu;
};

dsm_log_t *log_open(const char *path, const char *component, uint64_t run_id)
{
    if (!path) return NULL;
    dsm_log_t *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->f = fopen(path, "w");
    if (!l->f) { free(l); return NULL; }
    l->component = component;
    l->run_id = run_id;
    pthread_mutex_init(&l->mu, NULL);
    fputs("run_id,component,seq,t_ns,node_id,request_id,page_id,event,detail\n", l->f);
    fflush(l->f);
    return l;
}

void log_event(dsm_log_t *l, int node_id, uint64_t request_id, uint32_t page_id,
               const char *event, const char *fmt, ...)
{
    if (!l) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    pthread_mutex_lock(&l->mu);
    fprintf(l->f, "%016" PRIx64 ",%s,%" PRIu64 ",%" PRId64 ",%d,%" PRIu64 ",%u,%s,",
            l->run_id, l->component, ++l->seq, (int64_t)((int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec),
            node_id, request_id, page_id, event);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(l->f, fmt, ap);
    va_end(ap);
    fputc('\n', l->f);
    fflush(l->f); /* audit trail must survive a crash/abort */
    pthread_mutex_unlock(&l->mu);
}

void log_close(dsm_log_t *l)
{
    if (!l) return;
    fclose(l->f);
    pthread_mutex_destroy(&l->mu);
    free(l);
}
