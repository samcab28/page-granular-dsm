/* Wire protocol: fixed-size big-endian header + opaque payload.
 * Header (20 bytes): ver u8 | type u8 | node_id u16 | len u32 | request_id u64 | page_id u32.
 * Never send C structs or enums: only proto_hdr_encode/decode touch the wire layout. */
#ifndef PROTO_H
#define PROTO_H

#include <stddef.h>
#include <stdint.h>
#include "dsm.h"

#define PROTO_VERSION     1u
#define PROTO_HDR_LEN     20u
#define PROTO_MAX_PAYLOAD (DSM_PAGE_SIZE + 64u)

/* Message types (wire values, fixed). */
#define MSG_HELLO       1u
#define MSG_HELLO_OK    2u
#define MSG_ACQUIRE     3u
#define MSG_GRANT       4u
#define MSG_RELEASE     5u
#define MSG_RELEASE_OK  6u
#define MSG_INVALIDATE  7u
#define MSG_INV_ACK     8u
#define MSG_BARRIER     9u
#define MSG_BARRIER_OK  10u
#define MSG_ERROR       11u
#define MSG_BYE         12u
#define MSG_ABORT       13u
#define MSG_TYPE_MAX    13u

/* Error codes carried (u32) in MSG_ERROR / MSG_ABORT payloads. */
#define ERR_BAD_NODE    1u
#define ERR_DUP_NODE    2u
#define ERR_BAD_NODES   3u
#define ERR_BAD_REQUEST 4u
#define ERR_SESSION     5u
#define ERR_BAD_PAGE    6u
#define ERR_BAD_MODE    7u
#define ERR_BUSY        8u  /* node already has a page acquired or requested */
#define ERR_NOT_HOLDER  9u  /* release of a page the node does not hold */
#define ERR_BAD_ACK     10u /* unexpected, duplicate or mismatched INV_ACK */
#define ERR_BAD_BARRIER 11u /* wrong generation, duplicate arrival or barrier table full */

/* ACQUIRE: mode u8. GRANT: version u64, has_data u8 [+ DSM_PAGE_SIZE bytes when has_data=1].
 * RELEASE: empty (READ) or DSM_PAGE_SIZE bytes (WRITE). RELEASE_OK: new version u64.
 * INVALIDATE / INV_ACK: empty; request_id is the WRITE request that caused the invalidation. */
/* BARRIER / BARRIER_OK: barrier_id u32, generation u32 (request_id echoes the node's own request). */
#define PROTO_BARRIER_LEN  8u
#define PROTO_ACQUIRE_LEN  1u
#define PROTO_GRANT_LEN    9u
#define PROTO_RELEASE_OK_LEN 8u

/* HELLO payload: nodes u32. HELLO_OK payload: pages u32, nodes u32, run_id u64. */
#define PROTO_HELLO_LEN    4u
#define PROTO_HELLO_OK_LEN 16u

typedef struct {
    uint8_t  type;
    uint16_t node_id;
    uint32_t len;        /* payload bytes following the header */
    uint64_t request_id;
    uint32_t page_id;    /* 0 when not applicable */
} proto_hdr_t;

/* Writes PROTO_HDR_LEN bytes into out. Precondition: h->len <= PROTO_MAX_PAYLOAD. */
void proto_hdr_encode(const proto_hdr_t *h, uint8_t out[PROTO_HDR_LEN]);
/* Decodes and validates version, type and len. 0 ok, -1 invalid (nothing is trusted). */
int proto_hdr_decode(const uint8_t in[PROTO_HDR_LEN], proto_hdr_t *h);

void proto_put16(uint8_t *p, uint16_t v);
void proto_put32(uint8_t *p, uint32_t v);
void proto_put64(uint8_t *p, uint64_t v);
uint16_t proto_get16(const uint8_t *p);
uint32_t proto_get32(const uint8_t *p);
uint64_t proto_get64(const uint8_t *p);
const char *proto_err_str(uint32_t code);

#endif
