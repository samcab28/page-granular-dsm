/* Robust TCP I/O. Callers must serialize sends per socket (one frame = one
 * net_send_frame call, built in a single buffer so fragments never interleave
 * as long as a single owner/mutex guards the socket). No waiting loop spins:
 * every wait is a poll() with the remaining time of the operation deadline.
 * Debug knob: env DSM_IO_CHUNK=1..7 caps each send()/recv() to that many bytes. */
#ifndef NET_H
#define NET_H

#include <stddef.h>
#include <stdint.h>
#include "proto.h"

#define NET_OK       0
#define NET_EOF     (-1)  /* peer closed (clean boundary or mid-message) */
#define NET_TIMEOUT (-2)
#define NET_ERR     (-3)  /* errno set */
#define NET_PROTO   (-4)  /* invalid frame header */
#define NET_AGAIN    1    /* incremental reader: need more bytes */

/* timeout_ms < 0 means wait forever. Both loop until all n bytes are done. */
int net_send_all(int fd, const void *buf, size_t n, int timeout_ms);
int net_recv_all(int fd, void *buf, size_t n, int timeout_ms);

/* Sends header+payload as one buffer. Precondition: h->len == len <= PROTO_MAX_PAYLOAD. */
int net_send_frame(int fd, const proto_hdr_t *h, const void *payload, int timeout_ms);
/* Receives one frame; payload buffer must hold PROTO_MAX_PAYLOAD bytes. */
int net_recv_frame(int fd, proto_hdr_t *h, void *payload, int timeout_ms);

/* Connects (nonblocking connect + poll). Returns fd >= 0 or a negative NET_* code (errno set). */
int net_connect(const char *host, uint16_t port, int timeout_ms);
/* Listens on bind_addr:port (port 0 = ephemeral). Returns fd or NET_ERR; *bound gets the real port. */
int net_listen(const char *bind_addr, uint16_t port, uint16_t *bound);
/* TCP_NODELAY (+ SO_NOSIGPIPE where MSG_NOSIGNAL does not exist). Call on every new socket. */
void net_prepare(int fd);

/* Incremental frame reader for single-threaded poll loops: a slow or fragmenting peer
 * never blocks the caller. Usage: after poll() says readable -> net_rx_fill once, then
 * while (net_rx_next()==NET_OK) { handle; net_rx_pop(); }. */
typedef struct {
    uint8_t buf[PROTO_HDR_LEN + PROTO_MAX_PAYLOAD];
    size_t have, frame_len;
} net_rx_t;
void net_rx_init(net_rx_t *rx);
int net_rx_fill(int fd, net_rx_t *rx);  /* one recv(): NET_OK got bytes, NET_AGAIN none, NET_EOF, NET_ERR */
int net_rx_next(net_rx_t *rx, proto_hdr_t *h, const uint8_t **payload); /* NET_OK / NET_AGAIN / NET_PROTO */
void net_rx_pop(net_rx_t *rx);

/* Number of send()/recv() syscalls issued by this process (for tests/metrics). */
unsigned long net_send_calls(void);
unsigned long net_recv_calls(void);

#endif
