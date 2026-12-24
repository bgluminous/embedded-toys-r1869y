/*
 * frpc_yamux.c - minimal client-side yamux session/stream implementation
 * compatible with hashicorp/yamux v0.1.x (used by fatedier/frp TCPMux).
 */
#include "frpc.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define YM_HEADER_SIZE 12
#define YM_INITIAL_WINDOW (256u * 1024u)
#define YM_MAX_FRAME (1024u * 1024u)

enum {
    YM_DATA = 0,
    YM_WINDOW = 1,
    YM_PING = 2,
    YM_GOAWAY = 3
};
enum {
    YM_SYN = 1,
    YM_ACK = 2,
    YM_FIN = 4,
    YM_RST = 8
};

struct ym_stream {
    ym_session_t *sess;
    uint32_t id;
    uint8_t *rbuf;
    size_t rlen;
    size_t rcap;
    uint32_t recv_window;
    uint32_t recv_consumed;
    int64_t send_window;
    int local_closed;
    int remote_closed;
    int reset;
    int closed;
    int refs;
    pthread_mutex_t lock;
    pthread_mutex_t wlock;
    pthread_cond_t rcond;
    pthread_cond_t wcond;
    struct ym_stream *next;
};

struct ym_session {
    int fd;
    int fd_closed;
    pthread_mutex_t send_mu;
    pthread_mutex_t mu;
    pthread_t reader;
    int reader_started;
    int failed;
    int remote_goaway;
    uint32_t next_id;
    int refs;
    struct ym_stream *streams;
};

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int fd_write_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int fd_read_exact(int fd, void *data, size_t len)
{
    uint8_t *p = (uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, p + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static void stream_unref(ym_stream_t *st);

static void stream_wake(ym_stream_t *st)
{
    pthread_cond_broadcast(&st->rcond);
    pthread_cond_broadcast(&st->wcond);
}

static void session_fail(ym_session_t *s, const char *why)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    int first = !s->failed;
    s->failed = 1;
    if (first && why) fprintf(stderr, "yamux: session failed: %s\n", why);
    for (ym_stream_t *st = s->streams; st; st = st->next) {
        pthread_mutex_lock(&st->lock);
        if (!st->closed) {
            st->closed = 1;
            st->reset = 1;
        }
        stream_wake(st);
        pthread_mutex_unlock(&st->lock);
    }
    int fd = s->fd_closed ? -1 : s->fd;
    pthread_mutex_unlock(&s->mu);
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
}

static int session_send_frame(ym_session_t *s, uint8_t type, uint16_t flags,
                              uint32_t stream_id, uint32_t length,
                              const uint8_t *body)
{
    uint8_t hdr[YM_HEADER_SIZE];
    hdr[0] = 0;
    hdr[1] = type;
    put_u16(hdr + 2, flags);
    put_u32(hdr + 4, stream_id);
    put_u32(hdr + 8, length);
    pthread_mutex_lock(&s->send_mu);
    int rc = fd_write_all(s->fd, hdr, sizeof(hdr));
    if (rc == 0 && body && length > 0) rc = fd_write_all(s->fd, body, length);
    pthread_mutex_unlock(&s->send_mu);
    if (rc != 0) session_fail(s, "socket write failed");
    return rc;
}

static void *reader_thread(void *arg)
{
    ym_session_t *s = (ym_session_t *)arg;
    long long last_ping_sent = now_ms();
    long long ping_sent_at = 0;
    int ping_pending = 0;
    uint32_t ping_seq = 0;

    for (;;) {
        long long now = now_ms();
        if (ping_pending && now - ping_sent_at > 45000) {
            session_fail(s, "keepalive timeout");
            break;
        }
        if (!ping_pending && now - last_ping_sent >= 15000) {
            ping_seq++;
            ping_pending = 1;
            ping_sent_at = now;
            last_ping_sent = now;
            if (session_send_frame(s, YM_PING, YM_SYN, 0, ping_seq, NULL) != 0)
                break;
        }
        struct pollfd pfd;
        pfd.fd = s->fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            session_fail(s, "poll error");
            break;
        }
        if (pr == 0) continue;
        if (!(pfd.revents & POLLIN)) {
            session_fail(s, "socket closed");
            break;
        }
        uint8_t hdr[YM_HEADER_SIZE];
        if (fd_read_exact(s->fd, hdr, sizeof(hdr)) != 0) {
            session_fail(s, "read header failed");
            break;
        }
        if (hdr[0] != 0) {
            session_fail(s, "bad yamux version");
            break;
        }
        uint8_t type = hdr[1];
        uint16_t flags = get_u16(hdr + 2);
        uint32_t sid = get_u32(hdr + 4);
        uint32_t len = get_u32(hdr + 8);

        if (type == YM_PING) {
            if (flags & YM_SYN) {
                if (session_send_frame(s, YM_PING, YM_ACK, 0, len, NULL) != 0)
                    break;
            } else if (flags & YM_ACK) {
                if (ping_pending && len == ping_seq) {
                    ping_pending = 0;
                    last_ping_sent = now_ms();
                }
            }
            continue;
        }
        if (type == YM_GOAWAY) {
            pthread_mutex_lock(&s->mu);
            s->remote_goaway = 1;
            pthread_mutex_unlock(&s->mu);
            session_fail(s, "received goaway");
            break;
        }
        if (type != YM_DATA && type != YM_WINDOW) {
            session_fail(s, "invalid frame type");
            break;
        }
        if (type == YM_DATA && len > YM_MAX_FRAME) {
            session_fail(s, "oversized data frame");
            break;
        }
        uint8_t *body = NULL;
        if (type == YM_DATA && len > 0) {
            body = (uint8_t *)malloc(len);
            if (!body) {
                session_fail(s, "out of memory");
                break;
            }
            if (fd_read_exact(s->fd, body, len) != 0) {
                free(body);
                session_fail(s, "read frame body failed");
                break;
            }
        }
        /* find stream and take a temporary reference */
        pthread_mutex_lock(&s->mu);
        ym_stream_t *st = NULL;
        for (ym_stream_t *it = s->streams; it; it = it->next) {
            if (it->id == sid) { st = it; st->refs++; break; }
        }
        pthread_mutex_unlock(&s->mu);
        if (!st) {
            free(body);
            continue;
        }
        if (type == YM_WINDOW) {
            pthread_mutex_lock(&st->lock);
            if (flags & YM_RST) {
                st->reset = 1;
                st->closed = 1;
            }
            if (flags & YM_FIN) st->remote_closed = 1;
            if (flags & YM_ACK) { /* established */ }
            if ((int64_t)st->send_window + (int64_t)len < (int64_t)st->send_window + 0x10000000LL)
                st->send_window += (int64_t)len;
            stream_wake(st);
            pthread_mutex_unlock(&st->lock);
            free(body);
            stream_unref(st);
            continue;
        }
        /* Data frame */
        int bad = 0;
        pthread_mutex_lock(&st->lock);
        if (flags & YM_RST) {
            st->reset = 1;
            st->closed = 1;
        }
        if (flags & YM_FIN) st->remote_closed = 1;
        if (flags & YM_ACK) { /* established */ }
        if (len > 0 && !st->closed && !st->reset) {
            if (len > st->recv_window) {
                bad = 1;
            } else if (!st->reset) {
                if (st->rlen + len > st->rcap) {
                    size_t nc = st->rcap ? st->rcap : 4096;
                    while (nc < st->rlen + len) nc *= 2;
                    if (nc > 512 * 1024) nc = st->rlen + len;
                    uint8_t *nb = (uint8_t *)realloc(st->rbuf, nc);
                    if (!nb) {
                        bad = 1;
                    } else {
                        st->rbuf = nb;
                        st->rcap = nc;
                    }
                }
                if (!bad) {
                    memcpy(st->rbuf + st->rlen, body, len);
                    st->rlen += len;
                    st->recv_window -= len;
                }
            }
        }
        stream_wake(st);
        pthread_mutex_unlock(&st->lock);
        free(body);
        stream_unref(st);
        if (bad) {
            session_fail(s, len > 512 * 1024 ? "receive window exceeded" : "out of memory");
            break;
        }
    }
    session_fail(s, NULL);
    return NULL;
}

ym_session_t *ym_session_new(int fd)
{
    ym_session_t *s = (ym_session_t *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->fd = fd;
    s->fd_closed = 0;
    s->next_id = 1;
    s->refs = 1;
    pthread_mutex_init(&s->send_mu, NULL);
    pthread_mutex_init(&s->mu, NULL);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    if (pthread_create(&s->reader, &attr, reader_thread, s) != 0) {
        pthread_attr_destroy(&attr);
        pthread_mutex_destroy(&s->send_mu);
        pthread_mutex_destroy(&s->mu);
        free(s);
        return NULL;
    }
    pthread_attr_destroy(&attr);
    s->reader_started = 1;
    return s;
}

void ym_session_shutdown(ym_session_t *s)
{
    if (!s) return;
    session_fail(s, "shutdown requested");
}

void ym_session_free(ym_session_t *s)
{
    if (!s) return;
    session_fail(s, NULL);
    if (s->reader_started) {
        pthread_join(s->reader, NULL);
        s->reader_started = 0;
    }
    pthread_mutex_lock(&s->mu);
    if (!s->fd_closed) {
        s->fd_closed = 1;
        close(s->fd);
        s->fd = -1;
    }
    pthread_mutex_unlock(&s->mu);
    ym_session_unref(s);
}

int ym_session_is_closed(ym_session_t *s)
{
    if (!s) return 1;
    pthread_mutex_lock(&s->mu);
    int r = s->failed;
    pthread_mutex_unlock(&s->mu);
    return r;
}

void ym_session_ref(ym_session_t *s)
{
    if (s) __atomic_add_fetch(&s->refs, 1, __ATOMIC_ACQ_REL);
}

void ym_session_unref(ym_session_t *s)
{
    if (!s) return;
    if (__atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL) == 0) {
        pthread_mutex_destroy(&s->send_mu);
        pthread_mutex_destroy(&s->mu);
        free(s);
    }
}

ym_stream_t *ym_open_stream(ym_session_t *s)
{
    if (!s) return NULL;
    ym_stream_t *st = (ym_stream_t *)calloc(1, sizeof(*st));
    if (!st) return NULL;
    st->sess = s;
    st->recv_window = YM_INITIAL_WINDOW;
    st->send_window = YM_INITIAL_WINDOW;
    st->refs = 1;
    pthread_mutex_init(&st->lock, NULL);
    pthread_mutex_init(&st->wlock, NULL);
    pthread_cond_init(&st->rcond, NULL);
    pthread_cond_init(&st->wcond, NULL);
    pthread_mutex_lock(&s->mu);
    if (s->failed || s->remote_goaway) {
        pthread_mutex_unlock(&s->mu);
        pthread_mutex_destroy(&st->lock);
        pthread_mutex_destroy(&st->wlock);
        pthread_cond_destroy(&st->rcond);
        pthread_cond_destroy(&st->wcond);
        free(st);
        return NULL;
    }
    uint32_t id = s->next_id;
    s->next_id += 2;
    if (s->next_id < 3) s->next_id = 3;
    st->id = id;
    st->next = s->streams;
    s->streams = st;
    __atomic_add_fetch(&s->refs, 1, __ATOMIC_ACQ_REL); /* stream owns one session ref */
    pthread_mutex_unlock(&s->mu);
    if (session_send_frame(s, YM_WINDOW, YM_SYN, id, 0, NULL) != 0) {
        ym_stream_close(st);
        return NULL;
    }
    return st;
}

static void stream_unref(ym_stream_t *st)
{
    if (!st) return;
    if (__atomic_sub_fetch(&st->refs, 1, __ATOMIC_ACQ_REL) == 0) {
        ym_session_t *s = st->sess;
        pthread_mutex_destroy(&st->lock);
        pthread_mutex_destroy(&st->wlock);
        pthread_cond_destroy(&st->rcond);
        pthread_cond_destroy(&st->wcond);
        free(st->rbuf);
        free(st);
        ym_session_unref(s);
    }
}

ssize_t ym_stream_read(ym_stream_t *st, void *buf, size_t len)
{
    if (!st || !buf || len == 0) return len == 0 ? 0 : -1;
    uint8_t *out = (uint8_t *)buf;
    pthread_mutex_lock(&st->lock);
    for (;;) {
        if (st->reset || st->closed) {
            pthread_mutex_unlock(&st->lock);
            return -1;
        }
        if (st->rlen > 0) {
            size_t n = st->rlen < len ? st->rlen : len;
            memcpy(out, st->rbuf, n);
            if (n < st->rlen) memmove(st->rbuf, st->rbuf + n, st->rlen - n);
            st->rlen -= n;
            st->recv_window += (uint32_t)n;
            st->recv_consumed += (uint32_t)n;
            uint32_t delta = 0;
            if (st->recv_consumed >= 32768 || (st->recv_window <= 65536 && st->recv_consumed > 0)) {
                delta = st->recv_consumed;
                st->recv_consumed = 0;
            }
            pthread_mutex_unlock(&st->lock);
            if (delta > 0)
                session_send_frame(st->sess, YM_WINDOW, 0, st->id, delta, NULL);
            return (ssize_t)n;
        }
        if (st->remote_closed) {
            pthread_mutex_unlock(&st->lock);
            return 0;
        }
        pthread_cond_wait(&st->rcond, &st->lock);
    }
}

int ym_stream_write_all(ym_stream_t *st, const void *buf, size_t len)
{
    if (!st) return -1;
    const uint8_t *p = (const uint8_t *)buf;
    pthread_mutex_lock(&st->wlock);
    size_t off = 0;
    while (off < len) {
        pthread_mutex_lock(&st->lock);
        while (st->send_window <= 0 && !st->reset && !st->closed && !st->local_closed)
            pthread_cond_wait(&st->wcond, &st->lock);
        if (st->reset || st->closed || st->local_closed) {
            pthread_mutex_unlock(&st->lock);
            pthread_mutex_unlock(&st->wlock);
            return -1;
        }
        size_t chunk = len - off;
        if ((int64_t)chunk > st->send_window) chunk = (size_t)st->send_window;
        if (chunk > 16384) chunk = 16384;
        st->send_window -= (int64_t)chunk;
        uint32_t id = st->id;
        pthread_mutex_unlock(&st->lock);
        if (session_send_frame(st->sess, YM_DATA, 0, id, (uint32_t)chunk, p + off) != 0) {
            pthread_mutex_unlock(&st->wlock);
            return -1;
        }
        off += chunk;
    }
    pthread_mutex_unlock(&st->wlock);
    return 0;
}

void ym_stream_close_write(ym_stream_t *st)
{
    if (!st) return;
    pthread_mutex_lock(&st->lock);
    int need = !st->local_closed && !st->closed && !st->reset;
    st->local_closed = 1;
    stream_wake(st);
    pthread_mutex_unlock(&st->lock);
    if (need) session_send_frame(st->sess, YM_WINDOW, YM_FIN, st->id, 0, NULL);
}

void ym_stream_close(ym_stream_t *st)
{
    if (!st) return;
    ym_session_t *s = st->sess;
    pthread_mutex_lock(&s->mu);
    ym_stream_t **pp = &s->streams;
    while (*pp) {
        if (*pp == st) { *pp = st->next; break; }
        pp = &(*pp)->next;
    }
    pthread_mutex_unlock(&s->mu);
    pthread_mutex_lock(&st->lock);
    int need_fin = !st->local_closed && !st->closed && !st->reset;
    st->local_closed = 1;
    st->closed = 1;
    stream_wake(st);
    pthread_mutex_unlock(&st->lock);
    if (need_fin) session_send_frame(s, YM_WINDOW, YM_FIN, st->id, 0, NULL);
    stream_unref(st);
}

/* ------------------------------------------------------------------ */
/* hconn wrappers                                                     */
/* ------------------------------------------------------------------ */
void hconn_init_fd(hconn_t *c, int fd)
{
    c->is_ym = 0;
    c->fd = fd;
    c->st = NULL;
}

void hconn_init_ym(hconn_t *c, ym_stream_t *st)
{
    c->is_ym = 1;
    c->fd = -1;
    c->st = st;
}

ssize_t hconn_read(hconn_t *c, void *buf, size_t len)
{
    if (!c) return -1;
    if (c->is_ym) return ym_stream_read(c->st, buf, len);
    ssize_t n;
    do { n = read(c->fd, buf, len); } while (n < 0 && errno == EINTR);
    return n;
}

int hconn_write_all(hconn_t *c, const void *buf, size_t len)
{
    if (!c) return -1;
    if (c->is_ym) return ym_stream_write_all(c->st, buf, len);
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(c->fd, p + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

void hconn_close_write(hconn_t *c)
{
    if (!c) return;
    if (c->is_ym) ym_stream_close_write(c->st);
    else if (c->fd >= 0) shutdown(c->fd, SHUT_WR);
}

void hconn_close(hconn_t *c)
{
    if (!c) return;
    if (c->is_ym) {
        if (c->st) ym_stream_close(c->st);
        c->st = NULL;
    } else if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
}
