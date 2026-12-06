#include "proto.h"

void proto_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
void proto_put32(uint8_t *p, uint32_t v) { proto_put16(p, (uint16_t)(v >> 16)); proto_put16(p + 2, (uint16_t)v); }
void proto_put64(uint8_t *p, uint64_t v) { proto_put32(p, (uint32_t)(v >> 32)); proto_put32(p + 4, (uint32_t)v); }
uint16_t proto_get16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t proto_get32(const uint8_t *p) { return ((uint32_t)proto_get16(p) << 16) | proto_get16(p + 2); }
uint64_t proto_get64(const uint8_t *p) { return ((uint64_t)proto_get32(p) << 32) | proto_get32(p + 4); }

void proto_hdr_encode(const proto_hdr_t *h, uint8_t out[PROTO_HDR_LEN])
{
    out[0] = PROTO_VERSION;
    out[1] = h->type;
    proto_put16(out + 2, h->node_id);
    proto_put32(out + 4, h->len);
    proto_put64(out + 8, h->request_id);
    proto_put32(out + 16, h->page_id);
}

int proto_hdr_decode(const uint8_t in[PROTO_HDR_LEN], proto_hdr_t *h)
{
    if (in[0] != PROTO_VERSION) return -1;
    if (in[1] < 1 || in[1] > MSG_TYPE_MAX) return -1;
    uint32_t len = proto_get32(in + 4);
    if (len > PROTO_MAX_PAYLOAD) return -1;
    h->type = in[1];
    h->node_id = proto_get16(in + 2);
    h->len = len;
    h->request_id = proto_get64(in + 8);
    h->page_id = proto_get32(in + 16);
    return 0;
}

const char *proto_err_str(uint32_t code)
{
    switch (code) {
    case ERR_BAD_NODE:    return "node id out of range";
    case ERR_DUP_NODE:    return "duplicate node id";
    case ERR_BAD_NODES:   return "node count differs from the session";
    case ERR_BAD_REQUEST: return "malformed or unexpected request";
    case ERR_SESSION:     return "session aborted, closed or timed out";
    case ERR_BAD_PAGE:    return "page_id out of range";
    case ERR_BAD_MODE:    return "invalid access mode";
    case ERR_BUSY:        return "node already holds or awaits a page";
    case ERR_NOT_HOLDER:  return "release of a page not held";
    case ERR_BAD_ACK:     return "unexpected or duplicate invalidation ACK";
    case ERR_BAD_BARRIER: return "bad barrier generation, duplicate arrival or too many barriers";
    default:              return "unknown error";
    }
}
