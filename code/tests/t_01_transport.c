/* Phase 1: framing + robust I/O over a socketpair. Honors DSM_IO_CHUNK (set by t_01_transport.sh). */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "net.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
#define NFRAMES 40
#define TMO 5000

static const uint32_t lens[] = { 0, 1, 7, 100, DSM_PAGE_SIZE };

static void fill(uint8_t *b, uint32_t n, int seed) { for (uint32_t i = 0; i < n; i++) b[i] = (uint8_t)(i * 31 + seed); }

static void *sender(void *arg)
{
    int fd = *(int *)arg;
    uint8_t pl[DSM_PAGE_SIZE];
    for (int i = 0; i < NFRAMES; i++) {
        proto_hdr_t h = { .type = (uint8_t)(1 + i % MSG_TYPE_MAX), .node_id = (uint16_t)(i % 4),
                          .len = lens[i % 5], .request_id = 0x0102030405060708ULL + (uint64_t)i, .page_id = (uint32_t)i };
        fill(pl, h.len, i);
        if (net_send_frame(fd, &h, pl, TMO) != NET_OK) abort();
    }
    return NULL;
}

static void test_roundtrip(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, sender, &sv[0]) == 0);
    uint8_t pl[PROTO_MAX_PAYLOAD], exp[DSM_PAGE_SIZE];
    for (int i = 0; i < NFRAMES; i++) { /* back-to-back frames: any misalignment breaks the next header */
        proto_hdr_t h;
        CHECK(net_recv_frame(sv[1], &h, pl, TMO) == NET_OK);
        CHECK(h.type == 1 + i % MSG_TYPE_MAX && h.node_id == i % 4 && h.len == lens[i % 5]);
        CHECK(h.request_id == 0x0102030405060708ULL + (uint64_t)i && h.page_id == (uint32_t)i);
        fill(exp, h.len, i);
        CHECK(memcmp(pl, exp, h.len) == 0);
    }
    CHECK(pthread_join(th, NULL) == 0);
    close(sv[0]); close(sv[1]);
}

static void test_wire_layout(void)
{
    proto_hdr_t h = { .type = MSG_GRANT, .node_id = 0x0102, .len = 0x0A0B0C0D & 0xFFF, .request_id = 0x1112131415161718ULL, .page_id = 0x21222324 };
    uint8_t w[PROTO_HDR_LEN];
    proto_hdr_encode(&h, w);
    const uint8_t exp[PROTO_HDR_LEN] = { 1, MSG_GRANT, 0x01, 0x02, 0, 0, 0x0C, 0x0D, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x21, 0x22, 0x23, 0x24 };
    CHECK(memcmp(w, exp, sizeof w) == 0); /* big-endian, fixed offsets */
}

static void send_raw(int fd, const uint8_t *b, size_t n) { CHECK(send(fd, b, n, 0) == (ssize_t)n); }

static void test_invalid_headers(void)
{
    proto_hdr_t h = { .type = MSG_BYE }, out;
    uint8_t w[PROTO_HDR_LEN], pl[PROTO_MAX_PAYLOAD];
    for (int c = 0; c < 4; c++) {
        int sv[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
        proto_hdr_encode(&h, w);
        if (c == 0) w[0] = 9;                          /* bad version */
        if (c == 1) w[1] = 0;                          /* type 0 */
        if (c == 2) w[1] = MSG_TYPE_MAX + 1;           /* unknown type */
        if (c == 3) { w[4] = 0xFF; w[5] = 0xFF; }      /* absurd length: no giant allocation/read */
        send_raw(sv[0], w, sizeof w);
        CHECK(net_recv_frame(sv[1], &out, pl, TMO) == NET_PROTO);
        close(sv[0]); close(sv[1]);
    }
    h.len = PROTO_MAX_PAYLOAD + 1;
    CHECK(net_send_frame(-1, &h, pl, 0) == NET_PROTO); /* refuses to send oversize */
}

static void test_eof_timeout(void)
{
    int sv[2];
    proto_hdr_t h; uint8_t pl[PROTO_MAX_PAYLOAD], w[PROTO_HDR_LEN] = { PROTO_VERSION };
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(net_recv_frame(sv[1], &h, pl, 50) == NET_TIMEOUT); /* idle peer: poll timeout, no spin */
    send_raw(sv[0], w, 5);                                   /* partial header then close */
    close(sv[0]);
    CHECK(net_recv_frame(sv[1], &h, pl, TMO) == NET_EOF);
    close(sv[1]);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    close(sv[0]);                                            /* clean close at boundary */
    CHECK(net_recv_frame(sv[1], &h, pl, TMO) == NET_EOF);
    CHECK(net_send_all(sv[1], w, 1, TMO) == NET_EOF);        /* write to closed peer: EPIPE -> EOF, no SIGPIPE kill */
    close(sv[1]);
}

static void test_chunking(void)
{
    const char *e = getenv("DSM_IO_CHUNK");
    long c = (e && *e) ? strtol(e, NULL, 10) : 0;
    if (c < 1 || c > 7) return;
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    proto_hdr_t h = { .type = MSG_HELLO }, o;
    uint8_t pl[PROTO_MAX_PAYLOAD];
    unsigned long s0 = net_send_calls(), r0 = net_recv_calls();
    CHECK(net_send_frame(sv[0], &h, NULL, TMO) == NET_OK);
    CHECK(net_recv_frame(sv[1], &o, pl, TMO) == NET_OK);
    unsigned long want = (PROTO_HDR_LEN + (unsigned long)c - 1) / (unsigned long)c;
    CHECK(net_send_calls() - s0 == want && net_recv_calls() - r0 == want); /* really fragmented */
    close(sv[0]); close(sv[1]);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN); /* hosts without MSG_NOSIGNAL */
    test_wire_layout();
    test_roundtrip();
    test_invalid_headers();
    test_eof_timeout();
    test_chunking();
    puts("t_01_transport OK");
    return 0;
}
