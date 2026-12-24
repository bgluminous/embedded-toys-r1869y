#ifndef R1869Y_FRPC_H
#define R1869Y_FRPC_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* Generic byte stream: either a raw TCP fd or a yamux stream. */
typedef struct ym_session ym_session_t;
typedef struct ym_stream ym_stream_t;

typedef struct {
    int is_ym;
    int fd;
    ym_stream_t *st;
} hconn_t;

void hconn_init_fd(hconn_t *c, int fd);
void hconn_init_ym(hconn_t *c, ym_stream_t *st);
ssize_t hconn_read(hconn_t *c, void *buf, size_t len);
int hconn_write_all(hconn_t *c, const void *buf, size_t len);
void hconn_close_write(hconn_t *c);
void hconn_close(hconn_t *c);

/* Minimal client-side yamux (hashicorp/yamux wire compatible). */
ym_session_t *ym_session_new(int fd);
void ym_session_ref(ym_session_t *s);
void ym_session_unref(ym_session_t *s);
void ym_session_shutdown(ym_session_t *s);
void ym_session_free(ym_session_t *s);
int ym_session_is_closed(ym_session_t *s);
ym_stream_t *ym_open_stream(ym_session_t *s);
ssize_t ym_stream_read(ym_stream_t *st, void *buf, size_t len);
int ym_stream_write_all(ym_stream_t *st, const void *buf, size_t len);
void ym_stream_close_write(ym_stream_t *st);
void ym_stream_close(ym_stream_t *st);

/* FRP crypto helpers: MD5 auth key + control-channel AES-128-CFB stream. */
typedef struct {
    uint32_t round_keys[44];
} aes128_ctx_t;

typedef struct {
    aes128_ctx_t aes;
    uint8_t iv[16];
    uint8_t stream[16];
    size_t stream_offset;
} aes_cfb_ctx_t;

void frp_md5(const void *data, size_t len, uint8_t out[16]);
void frp_md5_hex(const void *data, size_t len, char out[33]);
void frp_get_auth_key(const char *token, int64_t timestamp, char out[33]);
int frp_crypto_random(uint8_t *buf, size_t len);
int frp_derive_key(const char *token, uint8_t key[16]);

void frp_aes128_init(aes128_ctx_t *ctx, const uint8_t key[16]);
void frp_aes_cfb_init(aes_cfb_ctx_t *ctx, const uint8_t key[16], const uint8_t iv[16]);
void frp_aes_cfb_crypt(aes_cfb_ctx_t *ctx, const uint8_t *in, uint8_t *out, size_t len);
void frp_aes_cfb_decrypt(aes_cfb_ctx_t *ctx, const uint8_t *in, uint8_t *out, size_t len);

typedef struct {
    hconn_t *hc;
    int enabled;
    int iv_sent;
    int iv_recv;
    uint8_t key[16];
    aes_cfb_ctx_t enc;
    aes_cfb_ctx_t dec;
    pthread_mutex_t wlock;
} frp_cstream_t;

void frp_cstream_init(frp_cstream_t *c, hconn_t *hc, const char *token);
void frp_cstream_enable(frp_cstream_t *c);
int frp_cstream_write_all(frp_cstream_t *c, const void *buf, size_t len);
int frp_cstream_read_exact(frp_cstream_t *c, void *buf, size_t len);

#endif
