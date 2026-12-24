/*
 * frpc_crypto.c - MD5 / SHA1 / PBKDF2-SHA1 / AES-128-CFB used by the
 * R1869Y frpc plugin.  Wire format follows fatedier/frp (wire protocol v1):
 *   privilege_key = md5(token + timestamp)
 *   control stream after login = AES-128-CFB, key = PBKDF2-SHA1(token,
 *   salt="frp", iter=64, 16 bytes), each direction prefixed with a random
 *   16-byte IV on first write.
 */
#include "frpc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* MD5                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[4];
    uint64_t bits;
    uint8_t buf[64];
} md5_ctx_t;

static uint32_t rotl32(uint32_t x, int n)
{
    return (x << n) | (x >> (32 - n));
}

static void md5_transform(uint32_t state[4], const uint8_t block[64])
{
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };
    static const uint8_t R[64] = {
        7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
        5,9,14,20, 5,9,14,20, 5,9,14,20, 5,9,14,20,
        4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
        6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
    };
    uint32_t M[16];
    for (int i = 0; i < 16; i++) {
        const uint8_t *p = block + i * 4;
        M[i] = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f, g;
        if (i < 16) { f = (b & c) | (~b & d); g = (uint32_t)i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (uint32_t)((5 * i + 1) % 16); }
        else if (i < 48) { f = b ^ c ^ d; g = (uint32_t)((3 * i + 5) % 16); }
        else { f = c ^ (b | ~d); g = (uint32_t)((7 * i) % 16); }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + K[i] + M[g], R[i]);
        a = tmp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

static void md5_init(md5_ctx_t *ctx)
{
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xefcdab89;
    ctx->state[2] = 0x98badcfe;
    ctx->state[3] = 0x10325476;
    ctx->bits = 0;
}

static void md5_update(md5_ctx_t *ctx, const uint8_t *data, size_t len)
{
    size_t idx = (size_t)((ctx->bits >> 3) & 63);
    ctx->bits += (uint64_t)len * 8;
    while (len > 0) {
        size_t take = 64 - idx;
        if (take > len) take = len;
        memcpy(ctx->buf + idx, data, take);
        idx += take;
        data += take;
        len -= take;
        if (idx == 64) {
            md5_transform(ctx->state, ctx->buf);
            idx = 0;
        }
    }
}

static void md5_final(md5_ctx_t *ctx, uint8_t out[16])
{
    uint64_t bits = ctx->bits;
    uint8_t pad[72];
    size_t padlen = 0;
    pad[padlen++] = 0x80;
    size_t idx = (size_t)((bits >> 3) & 63);
    size_t zeros = (idx < 56) ? (56 - idx - 1) : (120 - idx - 1);
    memset(pad + padlen, 0, zeros);
    padlen += zeros;
    for (int i = 0; i < 8; i++) pad[padlen++] = (uint8_t)(bits >> (i * 8));
    md5_update(ctx, pad, padlen);
    for (int i = 0; i < 4; i++) {
        out[i * 4] = (uint8_t)ctx->state[i];
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i] >> 24);
    }
}

void frp_md5(const void *data, size_t len, uint8_t out[16])
{
    md5_ctx_t ctx;
    md5_init(&ctx);
    md5_update(&ctx, (const uint8_t *)data, len);
    md5_final(&ctx, out);
}

void frp_md5_hex(const void *data, size_t len, char out[33])
{
    static const char hex[] = "0123456789abcdef";
    uint8_t d[16];
    frp_md5(data, len, d);
    for (int i = 0; i < 16; i++) {
        out[i * 2] = hex[d[i] >> 4];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[32] = 0;
}

/* ------------------------------------------------------------------ */
/* SHA1 + HMAC-SHA1 + PBKDF2-SHA1                                     */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[5];
    uint64_t bits;
    uint8_t buf[64];
} sha1_ctx_t;

static void sha1_transform(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        const uint8_t *p = block + i * 4;
        w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    }
    for (int i = 16; i < 80; i++)
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
        else { f = b ^ c ^ d; k = 0xca62c1d6; }
        uint32_t t = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(b, 30); b = a; a = t;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

static void sha1_init(sha1_ctx_t *ctx)
{
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xefcdab89;
    ctx->state[2] = 0x98badcfe;
    ctx->state[3] = 0x10325476;
    ctx->state[4] = 0xc3d2e1f0;
    ctx->bits = 0;
}

static void sha1_update(sha1_ctx_t *ctx, const uint8_t *data, size_t len)
{
    size_t idx = (size_t)((ctx->bits >> 3) & 63);
    ctx->bits += (uint64_t)len * 8;
    while (len > 0) {
        size_t take = 64 - idx;
        if (take > len) take = len;
        memcpy(ctx->buf + idx, data, take);
        idx += take;
        data += take;
        len -= take;
        if (idx == 64) {
            sha1_transform(ctx->state, ctx->buf);
            idx = 0;
        }
    }
}

static void sha1_final(sha1_ctx_t *ctx, uint8_t out[20])
{
    uint64_t bits = ctx->bits;
    uint8_t pad[72];
    size_t padlen = 0;
    pad[padlen++] = 0x80;
    size_t idx = (size_t)((bits >> 3) & 63);
    size_t zeros = (idx < 56) ? (56 - idx - 1) : (120 - idx - 1);
    memset(pad + padlen, 0, zeros);
    padlen += zeros;
    for (int i = 7; i >= 0; i--) pad[padlen++] = (uint8_t)(bits >> (i * 8));
    sha1_update(ctx, pad, padlen);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->state[i];
    }
}

static void hmac_sha1(const uint8_t *key, size_t keylen, const uint8_t *data, size_t len, uint8_t out[20])
{
    uint8_t k[64], ipad[64], opad[64];
    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        sha1_ctx_t c;
        sha1_init(&c);
        sha1_update(&c, key, keylen);
        sha1_final(&c, k);
    } else {
        memcpy(k, key, keylen);
    }
    for (int i = 0; i < 64; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    sha1_ctx_t c;
    uint8_t inner[20];
    sha1_init(&c);
    sha1_update(&c, ipad, sizeof(ipad));
    sha1_update(&c, data, len);
    sha1_final(&c, inner);
    sha1_init(&c);
    sha1_update(&c, opad, sizeof(opad));
    sha1_update(&c, inner, sizeof(inner));
    sha1_final(&c, out);
}

static void pbkdf2_sha1_key16(const char *token, uint8_t key[16])
{
    const uint8_t salt[] = { 'f', 'r', 'p' };
    uint8_t pwbuf[64];
    size_t plen = strlen(token);
    if (plen > sizeof(pwbuf)) plen = sizeof(pwbuf);
    memcpy(pwbuf, token, plen);
    uint8_t msg[sizeof(salt) + 4];
    memcpy(msg, salt, sizeof(salt));
    msg[sizeof(salt)] = 0;
    msg[sizeof(salt) + 1] = 0;
    msg[sizeof(salt) + 2] = 0;
    msg[sizeof(salt) + 3] = 1;
    uint8_t u[20], t[20];
    hmac_sha1(pwbuf, plen, msg, sizeof(msg), u);
    memcpy(t, u, 20);
    for (int i = 1; i < 64; i++) {
        hmac_sha1(pwbuf, plen, u, 20, u);
        for (int j = 0; j < 20; j++) t[j] ^= u[j];
    }
    memcpy(key, t, 16);
    memset(pwbuf, 0, sizeof(pwbuf));
    memset(u, 0, sizeof(u));
    memset(t, 0, sizeof(t));
}

int frp_derive_key(const char *token, uint8_t key[16])
{
    pbkdf2_sha1_key16(token ? token : "", key);
    return 0;
}

/* ------------------------------------------------------------------ */
/* AES-128 (encrypt block only; CFB needs encryption for both ways)    */
/* ------------------------------------------------------------------ */
static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t aes_rcon[11] = { 0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36 };

static void aes_add_round_key(uint8_t s[16], const uint32_t *rk)
{
    for (int c = 0; c < 4; c++) {
        uint32_t w = rk[c];
        s[c * 4 + 0] ^= (uint8_t)(w >> 24);
        s[c * 4 + 1] ^= (uint8_t)(w >> 16);
        s[c * 4 + 2] ^= (uint8_t)(w >> 8);
        s[c * 4 + 3] ^= (uint8_t)w;
    }
}

void frp_aes128_init(aes128_ctx_t *ctx, const uint8_t key[16])
{
    uint32_t w[44];
    for (int i = 0; i < 4; i++) {
        w[i] = ((uint32_t)key[i * 4] << 24) | ((uint32_t)key[i * 4 + 1] << 16) |
               ((uint32_t)key[i * 4 + 2] << 8) | (uint32_t)key[i * 4 + 3];
    }
    for (int i = 4; i < 44; i++) {
        uint32_t t = w[i - 1];
        if (i % 4 == 0) {
            t = (t << 8) | (t >> 24);
            t = ((uint32_t)aes_sbox[(t >> 24) & 0xff] << 24) |
                ((uint32_t)aes_sbox[(t >> 16) & 0xff] << 16) |
                ((uint32_t)aes_sbox[(t >> 8) & 0xff] << 8) |
                ((uint32_t)aes_sbox[t & 0xff]);
            t ^= (uint32_t)aes_rcon[i / 4] << 24;
        }
        w[i] = w[i - 4] ^ t;
    }
    memcpy(ctx->round_keys, w, sizeof(w));
}

static void aes_encrypt_block2(const aes128_ctx_t *ctx, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    memcpy(s, in, 16);
    aes_add_round_key(s, &ctx->round_keys[0]);
    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++) s[i] = aes_sbox[s[i]];
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;
        t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (round != 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t a = s[c * 4], b = s[c * 4 + 1], cc = s[c * 4 + 2], d = s[c * 4 + 3];
                uint8_t x = a ^ b ^ cc ^ d;
                uint8_t a2 = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1b : 0));
                uint8_t b2 = (uint8_t)((b << 1) ^ ((b & 0x80) ? 0x1b : 0));
                uint8_t c2 = (uint8_t)((cc << 1) ^ ((cc & 0x80) ? 0x1b : 0));
                uint8_t d2 = (uint8_t)((d << 1) ^ ((d & 0x80) ? 0x1b : 0));
                s[c * 4] = a ^ x ^ a2 ^ b2;
                s[c * 4 + 1] = b ^ x ^ b2 ^ c2;
                s[c * 4 + 2] = cc ^ x ^ c2 ^ d2;
                s[c * 4 + 3] = d ^ x ^ d2 ^ a2;
            }
        }
        aes_add_round_key(s, &ctx->round_keys[round * 4]);
    }
    memcpy(out, s, 16);
}

void frp_aes_cfb_init(aes_cfb_ctx_t *ctx, const uint8_t key[16], const uint8_t iv[16])
{
    frp_aes128_init(&ctx->aes, key);
    memcpy(ctx->iv, iv, 16);
    memset(ctx->stream, 0, 16);
    ctx->stream_offset = 16;
}

void frp_aes_cfb_crypt(aes_cfb_ctx_t *ctx, const uint8_t *in, uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (ctx->stream_offset >= 16) {
            aes_encrypt_block2(&ctx->aes, ctx->iv, ctx->stream);
            ctx->stream_offset = 0;
        }
        uint8_t inb = in[i];
        uint8_t outb = inb ^ ctx->stream[ctx->stream_offset];
        ctx->iv[ctx->stream_offset] = outb;
        ctx->stream_offset++;
        out[i] = outb;
    }
}

void frp_aes_cfb_decrypt(aes_cfb_ctx_t *ctx, const uint8_t *in, uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (ctx->stream_offset >= 16) {
            aes_encrypt_block2(&ctx->aes, ctx->iv, ctx->stream);
            ctx->stream_offset = 0;
        }
        uint8_t cipher = in[i];
        uint8_t plain = cipher ^ ctx->stream[ctx->stream_offset];
        ctx->iv[ctx->stream_offset] = cipher;
        ctx->stream_offset++;
        out[i] = plain;
    }
}

/* ------------------------------------------------------------------ */
/* misc helpers                                                        */
/* ------------------------------------------------------------------ */
void frp_get_auth_key(const char *token, int64_t timestamp, char out[33])
{
    char buf[320];
    int n = snprintf(buf, sizeof(buf), "%s%lld", token ? token : "", (long long)timestamp);
    if (n < 0) n = 0;
    if ((size_t)n > sizeof(buf)) n = (int)sizeof(buf);
    frp_md5_hex(buf, (size_t)n, out);
}

int frp_crypto_random(uint8_t *buf, size_t len)
{
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        size_t off = 0;
        while (off < len) {
            ssize_t n = read(fd, buf + off, len - off);
            if (n > 0) { off += (size_t)n; continue; }
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        close(fd);
        if (off == len) return 0;
    }
    /* fallback: not cryptographically strong, only used if urandom missing */
    static uint32_t seed = 0;
    if (!seed) seed = (uint32_t)time(NULL) ^ (uint32_t)getpid();
    for (size_t i = 0; i < len; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (uint8_t)(seed >> 16);
    }
    return 0;
}

static int hconn_read_exact(frp_cstream_t *c, uint8_t *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = hconn_read(c->hc, buf + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

void frp_cstream_init(frp_cstream_t *c, hconn_t *hc, const char *token)
{
    memset(c, 0, sizeof(*c));
    c->hc = hc;
    frp_derive_key(token ? token : "", c->key);
    pthread_mutex_init(&c->wlock, NULL);
}

void frp_cstream_enable(frp_cstream_t *c)
{
    c->enabled = 1;
    c->iv_sent = 0;
    c->iv_recv = 0;
}

int frp_cstream_write_all(frp_cstream_t *c, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    pthread_mutex_lock(&c->wlock);
    int rc = 0;
    if (!c->enabled) {
        rc = hconn_write_all(c->hc, p, len);
        pthread_mutex_unlock(&c->wlock);
        return rc;
    }
    if (!c->iv_sent) {
        uint8_t iv[16];
        frp_crypto_random(iv, sizeof(iv));
        if (hconn_write_all(c->hc, iv, sizeof(iv)) != 0) {
            pthread_mutex_unlock(&c->wlock);
            return -1;
        }
        frp_aes_cfb_init(&c->enc, c->key, iv);
        c->iv_sent = 1;
    }
    if (len > 0) {
        uint8_t *tmp = (uint8_t *)malloc(len);
        if (!tmp) {
            pthread_mutex_unlock(&c->wlock);
            return -1;
        }
        frp_aes_cfb_crypt(&c->enc, p, tmp, len);
        rc = hconn_write_all(c->hc, tmp, len);
        memset(tmp, 0, len);
        free(tmp);
    }
    pthread_mutex_unlock(&c->wlock);
    return rc;
}

int frp_cstream_read_exact(frp_cstream_t *c, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    if (!c->enabled) return hconn_read_exact(c, p, len);
    if (!c->iv_recv) {
        uint8_t iv[16];
        if (hconn_read_exact(c, iv, sizeof(iv)) != 0) return -1;
        frp_aes_cfb_init(&c->dec, c->key, iv);
        c->iv_recv = 1;
    }
    size_t off = 0;
    while (off < len) {
        ssize_t n = hconn_read(c->hc, p + off, len - off);
        if (n <= 0) return -1;
        frp_aes_cfb_decrypt(&c->dec, p + off, p + off, (size_t)n);
        off += (size_t)n;
    }
    return 0;
}
