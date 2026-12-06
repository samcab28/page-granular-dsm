/* Phase 2 probe. Modes:
 *   lib  HOST PORT NODES NID [hold]  DSM_init -> "OK ..."; with hold waits for a stdin line; DSM_finalize.
 *   raw  HOST PORT NODES NID         hand-made HELLO (no local validation); prints the manager's reply.
 *   junk HOST PORT                   sends an invalid header; prints how the manager reacts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "net.h"

static int dial(const char *host, const char *port)
{
    int fd = net_connect(host, (uint16_t)atoi(port), 5000);
    if (fd < 0) { puts("CONNECT_FAIL"); exit(4); }
    return fd;
}

static void report(int fd)
{
    proto_hdr_t h;
    uint8_t pl[PROTO_MAX_PAYLOAD];
    int r = net_recv_frame(fd, &h, pl, 5000);
    if (r == NET_OK && h.type == MSG_ERROR && h.len == 4) printf("ERROR code=%u\n", proto_get32(pl));
    else if (r == NET_OK && h.type == MSG_HELLO_OK) puts("HELLO_OK");
    else if (r == NET_OK) printf("TYPE %u\n", h.type);
    else printf("%s\n", r == NET_EOF ? "EOF" : "FAIL");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    if (argc >= 5 && !strcmp(argv[1], "lib")) {
        dsm_ctx_t *c = DSM_init(argv[2], (uint16_t)atoi(argv[3]), atoi(argv[4]), atoi(argv[5]));
        if (!c) return 1;
        printf("OK nid=%s pages=%u\n", argv[5], DSM_num_pages(c));
        fflush(stdout);
        if (argc > 6) { char b[16]; if (!fgets(b, sizeof b, stdin)) return 5; }
        return DSM_finalize(c) == 0 ? 0 : 3;
    }
    if (argc == 6 && !strcmp(argv[1], "raw")) {
        int fd = dial(argv[2], argv[3]);
        uint8_t p[4];
        proto_put32(p, (uint32_t)atoi(argv[4]));
        proto_hdr_t h = { .type = MSG_HELLO, .node_id = (uint16_t)atoi(argv[5]), .len = 4, .request_id = 7 };
        if (net_send_frame(fd, &h, p, 5000) != NET_OK) return 4;
        report(fd);
        h.type = MSG_BYE; h.len = 0;
        net_send_frame(fd, &h, NULL, 1000);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "junk")) {
        int fd = dial(argv[2], argv[3]);
        uint8_t j[PROTO_HDR_LEN];
        memset(j, 0xEE, sizeof j);
        net_send_all(fd, j, sizeof j, 1000);
        report(fd);
        return 0;
    }
    fputs("bad probe usage\n", stderr);
    return 64;
}
