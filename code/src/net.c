#define _POSIX_C_SOURCE 200809L
#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 /* non-Linux dev hosts: tests ignore SIGPIPE instead */
#endif

static atomic_ulong g_send_calls, g_recv_calls;

unsigned long net_send_calls(void) { return atomic_load(&g_send_calls); }
unsigned long net_recv_calls(void) { return atomic_load(&g_recv_calls); }

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static size_t chunk_limit(void)
{
    const char *s = getenv("DSM_IO_CHUNK");
    long v = (s && *s) ? strtol(s, NULL, 10) : 0;
    return (v >= 1 && v <= 7) ? (size_t)v : (size_t)-1;
}

/* Blocks until fd is ready or the deadline passes. EINTR resumes with the remaining time. */
static int wait_fd(int fd, short ev, int64_t deadline)
{
    for (;;) {
        int to = -1;
        if (deadline >= 0) {
            int64_t left = deadline - now_ms();
            to = left > 0 ? (int)left : 0;
        }
        struct pollfd p = { .fd = fd, .events = ev, .revents = 0 };
        int r = poll(&p, 1, to);
        if (r > 0) return NET_OK; /* POLLERR/HUP surface from send/recv itself */
        if (r == 0) return NET_TIMEOUT;
        if (errno != EINTR) return NET_ERR;
    }
}

static int io_all(int fd, uint8_t *buf, size_t n, int timeout_ms, int sending)
{
    int64_t deadline = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    size_t cap = chunk_limit(), done = 0;
    while (done < n) {
        int w = wait_fd(fd, sending ? POLLOUT : POLLIN, deadline);
        if (w != NET_OK) return w;
        size_t want = n - done < cap ? n - done : cap;
        ssize_t r;
        if (sending) {
            atomic_fetch_add(&g_send_calls, 1);
            r = send(fd, buf + done, want, MSG_NOSIGNAL);
        } else {
            atomic_fetch_add(&g_recv_calls, 1);
            r = recv(fd, buf + done, want, 0);
            if (r == 0) return NET_EOF;
        }
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue; /* back to poll */
            if (errno == EPIPE || errno == ECONNRESET) return NET_EOF;
            return NET_ERR;
        }
        done += (size_t)r;
    }
    return NET_OK;
}

int net_send_all(int fd, const void *buf, size_t n, int timeout_ms)
{
    return io_all(fd, (uint8_t *)(uintptr_t)buf, n, timeout_ms, 1);
}

int net_recv_all(int fd, void *buf, size_t n, int timeout_ms)
{
    return io_all(fd, buf, n, timeout_ms, 0);
}

int net_send_frame(int fd, const proto_hdr_t *h, const void *payload, int timeout_ms)
{
    uint8_t buf[PROTO_HDR_LEN + PROTO_MAX_PAYLOAD];
    if (h->len > PROTO_MAX_PAYLOAD || (h->len && !payload)) return NET_PROTO;
    proto_hdr_encode(h, buf);
    if (h->len) memcpy(buf + PROTO_HDR_LEN, payload, h->len);
    return net_send_all(fd, buf, PROTO_HDR_LEN + h->len, timeout_ms);
}

int net_recv_frame(int fd, proto_hdr_t *h, void *payload, int timeout_ms)
{
    uint8_t hb[PROTO_HDR_LEN];
    int r = net_recv_all(fd, hb, sizeof hb, timeout_ms);
    if (r != NET_OK) return r;
    if (proto_hdr_decode(hb, h) != 0) return NET_PROTO;
    if (h->len == 0) return NET_OK;
    /* Any non-OK result leaves the stream desynchronized: caller must abort the session. */
    return net_recv_all(fd, payload, h->len, timeout_ms);
}

void net_prepare(int fd)
{
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}

int net_connect(const char *host, uint16_t port, int timeout_ms)
{
    char ps[8];
    snprintf(ps, sizeof ps, "%u", (unsigned)port);
    struct addrinfo hints, *res, *a;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, ps, &hints, &res) != 0) { errno = EHOSTUNREACH; return NET_ERR; }
    int64_t deadline = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    int rc = NET_ERR, saved = ECONNREFUSED;
    for (a = res; a; a = a->ai_next) {
        int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) { saved = errno; continue; }
        int fl = fcntl(fd, F_GETFL);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int c = connect(fd, a->ai_addr, a->ai_addrlen);
        if (c < 0 && errno == EINPROGRESS) {
            int w = wait_fd(fd, POLLOUT, deadline);
            if (w != NET_OK) { rc = w; saved = ETIMEDOUT; close(fd); continue; }
            int e = 0; socklen_t l = sizeof e;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &l);
            if (e) { errno = e; c = -1; } else c = 0;
        }
        if (c == 0) {
            fcntl(fd, F_SETFL, fl);
            net_prepare(fd);
            freeaddrinfo(res);
            return fd;
        }
        saved = errno; rc = NET_ERR;
        close(fd);
    }
    freeaddrinfo(res);
    errno = saved;
    return rc;
}

int net_listen(const char *bind_addr, uint16_t port, uint16_t *bound)
{
    char ps[8];
    snprintf(ps, sizeof ps, "%u", (unsigned)port);
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(bind_addr, ps, &hints, &res) != 0) { errno = EINVAL; return NET_ERR; }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol), one = 1;
    if (fd < 0) { int e = errno; freeaddrinfo(res); errno = e; return NET_ERR; }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if (bind(fd, res->ai_addr, res->ai_addrlen) != 0 || listen(fd, 16) != 0 ||
        getsockname(fd, (struct sockaddr *)&ss, &sl) != 0) {
        int e = errno; close(fd); freeaddrinfo(res); errno = e; return NET_ERR;
    }
    freeaddrinfo(res);
    *bound = ntohs(ss.ss_family == AF_INET6 ? ((struct sockaddr_in6 *)&ss)->sin6_port
                                            : ((struct sockaddr_in *)&ss)->sin_port);
    return fd;
}

void net_rx_init(net_rx_t *rx) { rx->have = 0; rx->frame_len = 0; }

int net_rx_fill(int fd, net_rx_t *rx)
{
    size_t space = sizeof rx->buf - rx->have, cap = chunk_limit();
    if (space == 0) return NET_PROTO; /* caller forgot to pop a complete frame */
    atomic_fetch_add(&g_recv_calls, 1);
    ssize_t r = recv(fd, rx->buf + rx->have, space < cap ? space : cap, 0);
    if (r == 0) return NET_EOF;
    if (r < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return NET_AGAIN;
        return (errno == ECONNRESET || errno == EPIPE) ? NET_EOF : NET_ERR;
    }
    rx->have += (size_t)r;
    return NET_OK;
}

int net_rx_next(net_rx_t *rx, proto_hdr_t *h, const uint8_t **payload)
{
    if (rx->have < PROTO_HDR_LEN) return NET_AGAIN;
    if (proto_hdr_decode(rx->buf, h) != 0) return NET_PROTO;
    size_t total = PROTO_HDR_LEN + h->len;
    if (rx->have < total) return NET_AGAIN;
    rx->frame_len = total;
    *payload = rx->buf + PROTO_HDR_LEN;
    return NET_OK;
}

void net_rx_pop(net_rx_t *rx)
{
    memmove(rx->buf, rx->buf + rx->frame_len, rx->have - rx->frame_len);
    rx->have -= rx->frame_len;
    rx->frame_len = 0;
}
