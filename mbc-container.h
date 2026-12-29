/* mbc-container.h - MBC1 container for .mbc bytecode images.
 *
 * Unlike a raw QuickJS/qjs-ng style serialized object, a .mbc file is a
 * self-describing, sectioned container validated before any bytecode is
 * deserialized or executed:
 *
 *   offset  size  field
 *   0       4     magic "MBC1"
 *   4       2     header_len (u16 LE, = 32)
 *   6       2     flags (u16 LE; bit0 = payload is bytecode)
 *   8       4     bc_version (u32 LE; must equal payload[0])
 *   12      4     payload_len (u32 LE)
 *   16      4     payload_crc32 (u32 LE, IEEE CRC-32 of payload)
 *   20      4     total_len (u32 LE; must equal file length, no trailing)
 *   24      4     section_count (u32 LE, = 1)
 *   28      4     reserved (0)
 *   32      16    section[0]: type "CODE", offset u32, len u32, crc32 u32
 *   48      ...   payload (legacy serialized bytecode object)
 *
 * Legacy raw payloads (no magic, first byte = BC_VERSION) remain readable
 * everywhere; only newly emitted .mbc/.mbcc/C-array images are wrapped.
 * All integers are little-endian regardless of host, so images are portable.
 */
#ifndef MBC_CONTAINER_H
#define MBC_CONTAINER_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MBC1_HEADER_LEN 32u
#define MBC1_SECTION_LEN 16u
#define MBC1_PREFIX_LEN (MBC1_HEADER_LEN + MBC1_SECTION_LEN)
#define MBC1_FLAG_BYTECODE 0x0001u

static inline uint32_t mbc1_crc32(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int k;
    for (i = 0; i < len; i++) {
        crc ^= buf[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc ^ 0xFFFFFFFFu;
}

static inline void mbc1_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static inline void mbc1_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline uint16_t mbc1_get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t mbc1_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* cmochicode AOT bundle: same "MBC1" magic, different layout
 * (version u16=1 at 4, header_len u32=64 at 8, 32-byte sections).
 * It is NOT a bytecode container; never unwrap it as one. */
static inline int mbc1_is_cmochi_bundle(const uint8_t *buf, size_t len)
{
    return buf && len >= 12 && memcmp(buf, "MBC1", 4) == 0 &&
           mbc1_get_u16(buf + 4) == 1 && mbc1_get_u32(buf + 8) == 64;
}

/* Mochi MBC2 (sectioned TLV design, not yet in this tree): reject cleanly
 * instead of misparsing the magic as a legacy bc_version byte. */
static inline int mbc_is_mbc2(const uint8_t *buf, size_t len)
{
    return buf && len >= 4 && memcmp(buf, "MBC2", 4) == 0;
}

static inline int mbc1_is_container(const uint8_t *buf, size_t len)
{
    return buf && len >= 4 && memcmp(buf, "MBC1", 4) == 0;
}

/* Wrap a raw payload. Returns malloc'd buffer (free with free()) or NULL.
 * Already-wrapped input is copied unchanged. */
static inline uint8_t *mbc1_wrap(const uint8_t *payload, size_t payload_len,
                                 size_t *out_len)
{
    uint8_t *out;
    uint32_t crc;
    if (!payload || payload_len == 0 || payload_len > 0xFFFFFFFFu - MBC1_PREFIX_LEN)
        return NULL;
    if (mbc1_is_container(payload, payload_len)) {
        out = (uint8_t *)malloc(payload_len);
        if (out) {
            memcpy(out, payload, payload_len);
            *out_len = payload_len;
        }
        return out;
    }
    out = (uint8_t *)malloc(payload_len + MBC1_PREFIX_LEN);
    if (!out)
        return NULL;
    crc = mbc1_crc32(payload, payload_len);
    memset(out, 0, MBC1_PREFIX_LEN);
    memcpy(out, "MBC1", 4);
    mbc1_put_u16(out + 4, (uint16_t)MBC1_HEADER_LEN);
    mbc1_put_u16(out + 6, (uint16_t)MBC1_FLAG_BYTECODE);
    mbc1_put_u32(out + 8, payload[0]); /* bc_version */
    mbc1_put_u32(out + 12, (uint32_t)payload_len);
    mbc1_put_u32(out + 16, crc);
    mbc1_put_u32(out + 20, (uint32_t)(payload_len + MBC1_PREFIX_LEN));
    mbc1_put_u32(out + 24, 1); /* section_count */
    memcpy(out + MBC1_HEADER_LEN, "CODE", 4);
    mbc1_put_u32(out + MBC1_HEADER_LEN + 4, MBC1_PREFIX_LEN);
    mbc1_put_u32(out + MBC1_HEADER_LEN + 8, (uint32_t)payload_len);
    mbc1_put_u32(out + MBC1_HEADER_LEN + 12, crc);
    memcpy(out + MBC1_PREFIX_LEN, payload, payload_len);
    *out_len = payload_len + MBC1_PREFIX_LEN;
    return out;
}

/* Validate and locate the payload.
 * Returns 0 and sets payload pointers for a container or a legacy raw
 * payload; returns -1 with a static reason string for a damaged container.
 * A buffer starting with the magic is never treated as legacy. */
static inline int mbc1_unwrap(const uint8_t *buf, size_t len,
                              const uint8_t **payload, size_t *payload_len,
                              const char **reason)
{
    uint32_t plen, total, crc;
    if (reason) *reason = NULL;
    if (!buf || len == 0) {
        if (reason) *reason = "empty image";
        return -1;
    }
    if (mbc_is_mbc2(buf, len)) {
        if (reason) *reason = "MBC2 container not supported by this mbvm yet";
        return -1;
    }
    if (mbc1_is_cmochi_bundle(buf, len)) {
        if (reason) *reason = "cmochicode AOT bundle (MBC1 magic, bundle layout), not a bytecode container";
        return -1;
    }
    if (!mbc1_is_container(buf, len)) {
        *payload = buf;
        *payload_len = len;
        return 0; /* legacy raw payload */
    }
    if (len < MBC1_PREFIX_LEN) {
        if (reason) *reason = "truncated MBC1 header";
        return -1;
    }
    if (mbc1_get_u16(buf + 4) != MBC1_HEADER_LEN) {
        if (reason) *reason = "bad MBC1 header length";
        return -1;
    }
    if (!(mbc1_get_u16(buf + 6) & MBC1_FLAG_BYTECODE)) {
        if (reason) *reason = "MBC1 payload is not bytecode";
        return -1;
    }
    plen = mbc1_get_u32(buf + 12);
    crc = mbc1_get_u32(buf + 16);
    total = mbc1_get_u32(buf + 20);
    if (mbc1_get_u32(buf + 24) != 1 ||
        memcmp(buf + MBC1_HEADER_LEN, "CODE", 4) != 0) {
        if (reason) *reason = "bad MBC1 section table";
        return -1;
    }
    if (total != len || plen == 0 ||
        (uint64_t)MBC1_PREFIX_LEN + plen != total ||
        mbc1_get_u32(buf + MBC1_HEADER_LEN + 4) != MBC1_PREFIX_LEN ||
        mbc1_get_u32(buf + MBC1_HEADER_LEN + 8) != plen ||
        mbc1_get_u32(buf + MBC1_HEADER_LEN + 12) != crc) {
        if (reason) *reason = "MBC1 length/section mismatch (truncated or trailing bytes)";
        return -1;
    }
    if (mbc1_get_u32(buf + 8) != buf[MBC1_PREFIX_LEN]) {
        if (reason) *reason = "MBC1 bc_version mismatch";
        return -1;
    }
    if (mbc1_crc32(buf + MBC1_PREFIX_LEN, plen) != crc) {
        if (reason) *reason = "MBC1 payload CRC32 mismatch";
        return -1;
    }
    *payload = buf + MBC1_PREFIX_LEN;
    *payload_len = plen;
    return 0;
}

#endif /* MBC_CONTAINER_H */
