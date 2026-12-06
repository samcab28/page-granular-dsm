/* CSV event log. Columns: run_id,component,seq,t_ns,node_id,request_id,page_id,event,detail
 * seq is a per-log increasing counter (coordinator order is the audit order); t_ns is
 * CLOCK_MONOTONIC (not comparable across machines). `detail` is space-separated key=value
 * and must not contain commas. A NULL log is a no-op. Thread-safe. */
#ifndef LOG_H
#define LOG_H

#include <stdint.h>

typedef struct dsm_log dsm_log_t;

dsm_log_t *log_open(const char *path, const char *component, uint64_t run_id);
void log_event(dsm_log_t *l, int node_id, uint64_t request_id, uint32_t page_id,
               const char *event, const char *fmt, ...) __attribute__((format(printf, 6, 7)));
void log_close(dsm_log_t *l);

#endif
