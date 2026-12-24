/*
 * frpc.c - lightweight R1869Y frp client plugin (TCP proxies only).
 *
 * Implements the fatedier/frp v1 wire protocol used by frps v0.61-v0.72
 * (default wireProtocol=v1):
 *   Login (plaintext) -> LoginResp (plaintext) -> control stream switches to
 *   AES-128-CFB (per-direction random IV, key = PBKDF2-SHA1(token,"frp",64))
 *   -> NewProxy(tcp) -> NewProxyResp -> ReqWorkConn -> new work connection
 *   (TCP or yamux stream when tcp_mux=1) -> NewWorkConn -> StartWorkConn ->
 *   raw bidirectional TCP forwarding to local_ip:local_port.
 *
 * No TLS transport and no proxy data encryption/compression: frps must keep
 * the default transport.tls.force=false (plaintext connections allowed) and
 * tcp_mux must match the server (default true on both sides).
 *
 * Provides the standard plugin settings UI over /tmp/run/plugin-frpc.sock:
 *   GET /ui.html, /api/status, /api/health
 */
#include "frpc.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_PROXIES 8
#define P_CFG_DEFAULT   "/tmp/plugins/frpc/frpc.cfg"
#define P_UI_DEFAULT    "/tmp/plugins/frpc/ui.html"
#define P_UI_SOCK       "/tmp/run/plugin-frpc.sock"
#define FRPC_CLIENT_VER "0.61.1-r1869y"

/* ------------------------------------------------------------------ */
/* logging / time helpers                                             */
/* ------------------------------------------------------------------ */
static void flog(const char *fmt, ...)
{
    char body[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(stderr, "[frpc %s] %s\n", ts, body);
    fflush(stderr);
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ */
/* config                                                             */
/* ------------------------------------------------------------------ */
struct proxy_cfg {
    char name[64];
    char local_ip[64];
    int local_port;
    int remote_port;
};

struct frpc_cfg {
    char server_addr[128];
    int server_port;
    int tcp_mux;
    char token[256];
    int nproxies;
    struct proxy_cfg proxies[MAX_PROXIES];
};

static struct frpc_cfg g_cfg;

static char *trim_str(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

static int parse_bool_str(const char *s, int *out)
{
    if (!strcasecmp(s, "1") || !strcasecmp(s, "true") ||
        !strcasecmp(s, "yes") || !strcasecmp(s, "on")) {
        *out = 1;
        return 0;
    }
    if (!strcasecmp(s, "0") || !strcasecmp(s, "false") ||
        !strcasecmp(s, "no") || !strcasecmp(s, "off")) {
        *out = 0;
        return 0;
    }
    return -1;
}

static int parse_port_str(const char *s, int *out)
{
    if (!s || !*s) return -1;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || !end || *end || v < 1 || v > 65535) return -1;
    *out = (int)v;
    return 0;
}

static int valid_name_chars(const char *s)
{
    if (!*s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!(isalnum(*p) || *p == '_' || *p == '-' || *p == '.'))
            return 0;
    }
    return 1;
}

static int valid_host_str(const char *s)
{
    if (!*s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20 || *p == 0x7f) return 0;
    }
    return 1;
}

/* returns 1 = valid configured, 0 = unconfigured/empty template, -1 = invalid */
static int parse_cfg_file(const char *path, struct frpc_cfg *cfg, char *err, size_t errsz)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->server_port = 7000;
    cfg->tcp_mux = 1;
    if (errsz) err[0] = 0;

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        snprintf(err, errsz, "无法读取配置 %s: %s", path, strerror(errno));
        return -1;
    }
    char raw[16385];
    size_t len = 0;
    while (len < sizeof(raw) - 1) {
        ssize_t n = read(fd, raw + len, sizeof(raw) - 1 - len);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            snprintf(err, errsz, "读取配置失败: %s", strerror(errno));
            return -1;
        }
        if (n == 0) break;
        len += (size_t)n;
    }
    close(fd);
    raw[len] = 0;

    int section = 0; /* 0 none, 1 common, 2 proxy */
    struct proxy_cfg *cur = NULL;
    int any_setting = 0;
    int server_port_set = 0;
    char *save = NULL;
    for (char *line = strtok_r(raw, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ' || line[ll - 1] == '\t'))
            line[--ll] = 0;
        char *s = trim_str(line);
        if (!*s || *s == '#' || *s == ';') continue;
        if (*s == '[') {
            char *close = strchr(s, ']');
            if (!close) {
                snprintf(err, errsz, "无效的配置节: %s", s);
                return -1;
            }
            *close = 0;
            char *name = trim_str(s + 1);
            if (!strcasecmp(name, "common")) {
                section = 1;
                cur = NULL;
            } else {
                if (!valid_name_chars(name) || strlen(name) >= sizeof(cfg->proxies[0].name)) {
                    snprintf(err, errsz, "无效的代理名称: %s", name);
                    return -1;
                }
                for (int i = 0; i < cfg->nproxies; i++) {
                    if (!strcmp(cfg->proxies[i].name, name)) {
                        snprintf(err, errsz, "重复的代理名称: %s", name);
                        return -1;
                    }
                }
                if (cfg->nproxies >= MAX_PROXIES) {
                    snprintf(err, errsz, "代理数量超过上限 %d", MAX_PROXIES);
                    return -1;
                }
                cur = &cfg->proxies[cfg->nproxies++];
                memset(cur, 0, sizeof(*cur));
                snprintf(cur->name, sizeof(cur->name), "%s", name);
                snprintf(cur->local_ip, sizeof(cur->local_ip), "127.0.0.1");
                section = 2;
                any_setting = 1;
            }
            continue;
        }
        if (section == 0) {
            snprintf(err, errsz, "配置项不在任何配置节中: %s", s);
            return -1;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            snprintf(err, errsz, "无效的配置行: %s", s);
            return -1;
        }
        *eq = 0;
        char *key = trim_str(s);
        char *val = trim_str(eq + 1);
        size_t vl = strlen(val);
        if (vl >= 2 && ((val[0] == '"' && val[vl - 1] == '"') ||
                        (val[0] == '\'' && val[vl - 1] == '\''))) {
            val[vl - 1] = 0;
            val++;
            vl -= 2;
        }
        any_setting = 1;
        if (section == 1) {
            if (!strcasecmp(key, "server_addr")) {
                if (vl >= sizeof(cfg->server_addr)) {
                    snprintf(err, errsz, "server_addr 过长");
                    return -1;
                }
                snprintf(cfg->server_addr, sizeof(cfg->server_addr), "%s", val);
            } else if (!strcasecmp(key, "server_port")) {
                if (parse_port_str(val, &cfg->server_port) != 0) {
                    snprintf(err, errsz, "server_port 无效（1..65535）");
                    return -1;
                }
                server_port_set = 1;
            } else if (!strcasecmp(key, "token")) {
                if (vl >= sizeof(cfg->token)) {
                    snprintf(err, errsz, "token 过长");
                    return -1;
                }
                snprintf(cfg->token, sizeof(cfg->token), "%s", val);
            } else if (!strcasecmp(key, "tcp_mux")) {
                if (parse_bool_str(val, &cfg->tcp_mux) != 0) {
                    snprintf(err, errsz, "tcp_mux 必须为 0 或 1");
                    return -1;
                }
            } else if (!strcasecmp(key, "tls_enable")) {
                int b = 0;
                if (parse_bool_str(val, &b) != 0) {
                    snprintf(err, errsz, "tls_enable 必须为 0 或 1");
                    return -1;
                }
                if (b) {
                    snprintf(err, errsz, "当前轻量 frpc 不支持 TLS，请将 tls_enable=0 并保持 frps transport.tls.force=false");
                    return -1;
                }
            }
            /* other legacy/common keys are ignored */
        } else if (section == 2 && cur) {
            if (!strcasecmp(key, "type")) {
                if (strcasecmp(val, "tcp") != 0) {
                    snprintf(err, errsz, "代理 %s 类型仅支持 tcp（当前 %s）", cur->name, val);
                    return -1;
                }
            } else if (!strcasecmp(key, "local_ip")) {
                if (!valid_host_str(val) || vl >= sizeof(cur->local_ip)) {
                    snprintf(err, errsz, "代理 %s 的 local_ip 无效", cur->name);
                    return -1;
                }
                snprintf(cur->local_ip, sizeof(cur->local_ip), "%s", val);
            } else if (!strcasecmp(key, "local_port")) {
                if (parse_port_str(val, &cur->local_port) != 0) {
                    snprintf(err, errsz, "代理 %s 的 local_port 无效（1..65535）", cur->name);
                    return -1;
                }
            } else if (!strcasecmp(key, "remote_port")) {
                if (parse_port_str(val, &cur->remote_port) != 0) {
                    snprintf(err, errsz, "代理 %s 的 remote_port 无效（1..65535）", cur->name);
                    return -1;
                }
            } else if (!strcasecmp(key, "use_encryption") || !strcasecmp(key, "use_compression")) {
                int b = 0;
                if (parse_bool_str(val, &b) != 0) {
                    snprintf(err, errsz, "代理 %s 的 %s 必须为 0 或 1", cur->name, key);
                    return -1;
                }
                if (b) {
                    snprintf(err, errsz, "代理 %s 不支持 %s=1（仅支持明文 TCP 转发）", cur->name, key);
                    return -1;
                }
            }
        }
    }

    if (!cfg->server_addr[0]) {
        if (!any_setting) return 0;
        snprintf(err, errsz, "缺少 server_addr");
        return -1;
    }
    if (!valid_host_str(cfg->server_addr)) {
        snprintf(err, errsz, "server_addr 含非法字符");
        return -1;
    }
    if (!server_port_set) cfg->server_port = 7000;
    if (cfg->server_port < 1 || cfg->server_port > 65535) {
        snprintf(err, errsz, "server_port 超出范围");
        return -1;
    }
    for (int i = 0; i < cfg->nproxies; i++) {
        struct proxy_cfg *p = &cfg->proxies[i];
        if (!valid_host_str(p->local_ip)) {
            snprintf(err, errsz, "代理 %s 的 local_ip 无效", p->name);
            return -1;
        }
        if (p->local_port < 1 || p->local_port > 65535) {
            snprintf(err, errsz, "代理 %s 缺少有效的 local_port", p->name);
            return -1;
        }
        if (p->remote_port < 1 || p->remote_port > 65535) {
            snprintf(err, errsz, "代理 %s 缺少有效的 remote_port", p->name);
            return -1;
        }
        for (int j = 0; j < i; j++) {
            if (cfg->proxies[j].remote_port == p->remote_port) {
                snprintf(err, errsz, "remote_port %d 重复（%s / %s）",
                         p->remote_port, cfg->proxies[j].name, p->name);
                return -1;
            }
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* runtime status                                                     */
/* ------------------------------------------------------------------ */
struct proxy_state {
    char name[64];
    char local_ip[64];
    int local_port;
    int remote_port;
    char remote_addr[64];
    char state[16];
    char error[160];
};

struct frpc_status {
    int configured;
    char config_error[256];
    char server_addr[128];
    int server_port;
    int tcp_mux;
    char state[24];
    char run_id[64];
    char last_error[256];
    long long connected_since;
    int active_conns;
    unsigned int total_conns;
    int nproxies;
    struct proxy_state proxies[MAX_PROXIES];
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct frpc_status g_st;

static void status_init_from_cfg(const struct frpc_cfg *cfg, int pr, const char *cfg_err)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_st, 0, sizeof(g_st));
    g_st.configured = (pr == 1);
    if (cfg_err) snprintf(g_st.config_error, sizeof(g_st.config_error), "%s", cfg_err);
    snprintf(g_st.server_addr, sizeof(g_st.server_addr), "%s", cfg->server_addr);
    g_st.server_port = cfg->server_port;
    g_st.tcp_mux = cfg->tcp_mux;
    g_st.nproxies = cfg->nproxies;
    for (int i = 0; i < cfg->nproxies; i++) {
        struct proxy_state *ps = &g_st.proxies[i];
        snprintf(ps->name, sizeof(ps->name), "%s", cfg->proxies[i].name);
        snprintf(ps->local_ip, sizeof(ps->local_ip), "%s", cfg->proxies[i].local_ip);
        ps->local_port = cfg->proxies[i].local_port;
        ps->remote_port = cfg->proxies[i].remote_port;
        snprintf(ps->state, sizeof(ps->state), "pending");
    }
    if (pr == 1) snprintf(g_st.state, sizeof(g_st.state), "connecting");
    else if (pr == 0) snprintf(g_st.state, sizeof(g_st.state), "unconfigured");
    else snprintf(g_st.state, sizeof(g_st.state), "invalid");
    pthread_mutex_unlock(&g_lock);
}

static void status_set_state(const char *state, const char *err, int set_err)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_st.state, sizeof(g_st.state), "%s", state);
    if (set_err) {
        snprintf(g_st.last_error, sizeof(g_st.last_error), "%s", err ? err : "");
        if (strcmp(state, "connected") != 0) {
            g_st.connected_since = 0;
        }
    }
    pthread_mutex_unlock(&g_lock);
}

static void status_set_connected(const char *run_id)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_st.state, sizeof(g_st.state), "connected");
    snprintf(g_st.run_id, sizeof(g_st.run_id), "%s", run_id ? run_id : "");
    g_st.last_error[0] = 0;
    g_st.connected_since = (long long)time(NULL);
    pthread_mutex_unlock(&g_lock);
}

static void status_set_disconnected(const char *err)
{
    pthread_mutex_lock(&g_lock);
    snprintf(g_st.state, sizeof(g_st.state), "reconnecting");
    snprintf(g_st.last_error, sizeof(g_st.last_error), "%s", err ? err : "连接断开");
    g_st.run_id[0] = 0;
    g_st.connected_since = 0;
    for (int i = 0; i < g_st.nproxies; i++) {
        snprintf(g_st.proxies[i].state, sizeof(g_st.proxies[i].state), "pending");
        g_st.proxies[i].error[0] = 0;
        g_st.proxies[i].remote_addr[0] = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

static int proxy_index_by_name(const char *name)
{
    for (int i = 0; i < g_cfg.nproxies; i++) {
        if (!strcmp(g_cfg.proxies[i].name, name)) return i;
    }
    return -1;
}

static void status_proxy_update(const char *name, const char *state, const char *remote_addr, const char *err)
{
    int idx = proxy_index_by_name(name);
    if (idx < 0) return;
    pthread_mutex_lock(&g_lock);
    struct proxy_state *ps = &g_st.proxies[idx];
    snprintf(ps->state, sizeof(ps->state), "%s", state);
    if (remote_addr) snprintf(ps->remote_addr, sizeof(ps->remote_addr), "%s", remote_addr);
    snprintf(ps->error, sizeof(ps->error), "%s", err ? err : "");
    pthread_mutex_unlock(&g_lock);
}

static void status_conn_add(int delta)
{
    pthread_mutex_lock(&g_lock);
    if (delta > 0) {
        g_st.active_conns += delta;
        g_st.total_conns += (unsigned int)delta;
    } else {
        g_st.active_conns += delta;
        if (g_st.active_conns < 0) g_st.active_conns = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

/* ------------------------------------------------------------------ */
/* JSON helpers                                                       */
/* ------------------------------------------------------------------ */
struct sbuf { char *p; size_t len, cap; int oom; };

static void sb_need(struct sbuf *b, size_t extra)
{
    if (b->oom) return;
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap : 1024;
    while (nc < b->len + extra + 1) nc *= 2;
    char *np = (char *)realloc(b->p, nc);
    if (!np) { b->oom = 1; return; }
    b->p = np;
    b->cap = nc;
}

static void sb_puts(struct sbuf *b, const char *s)
{
    size_t n = strlen(s);
    sb_need(b, n);
    if (b->oom) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void sb_printf(struct sbuf *b, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) sb_puts(b, tmp);
}

static void sb_json_str(struct sbuf *b, const char *s)
{
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            char t[3] = { '\\', (char)c, 0 };
            sb_puts(b, t);
        } else if (c == '\n') sb_puts(b, "\\n");
        else if (c == '\r') sb_puts(b, "\\r");
        else if (c == '\t') sb_puts(b, "\\t");
        else if (c < 0x20 || c == 0x7f) sb_printf(b, "\\u%04x", c);
        else {
            char t[2] = { (char)c, 0 };
            sb_puts(b, t);
        }
    }
    sb_puts(b, "\"");
}

static void json_escape(const char *in, char *out, size_t outsz)
{
    size_t o = 0;
    if (outsz == 0) return;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && o + 2 < outsz; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            if (o + 3 >= outsz) break;
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\r') { out[o++] = '\\'; out[o++] = 'r'; }
        else if (c == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (c < 0x20 || c == 0x7f) {
            int n = snprintf(out + o, outsz - o, "\\u%04x", c);
            if (n < 0) break;
            o += (size_t)n;
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = 0;
}

/* Find "key" and parse a JSON string value into out (unescaped). */
static int json_get_string(const char *json, const char *key, char *out, size_t outsz)
{
    if (outsz) out[0] = 0;
    if (!json || !key) return 0;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != ':') return 0;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return 0;
    p++;
    size_t o = 0;
    while (*p) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') break;
        if (c == '\\' && *p) {
            unsigned char e = (unsigned char)*p++;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'u' && p[0] && p[1] && p[2] && p[3]) {
                unsigned int v = 0;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                }
                p += 4;
                c = (v < 0x80) ? (unsigned char)v : '?';
            } else c = e;
        }
        if (out && outsz && o + 1 < outsz) out[o++] = (char)c;
    }
    if (out && outsz) out[o] = 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* TCP helpers                                                        */
/* ------------------------------------------------------------------ */
static int fd_write_full(int fd, const void *data, size_t len)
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

static int connect_tcp(const char *host, int port, int timeout_ms, char *err, size_t errsz)
{
    if (err && errsz) err[0] = 0;
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    struct addrinfo *res = NULL;
    int gai = getaddrinfo(host, portstr, &hints, &res);
    if (gai != 0) {
        if (err && errsz) snprintf(err, errsz, "解析 %s 失败: %s", host, gai_strerror(gai));
        return -1;
    }
    int fd = -1;
    int last_errno = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { last_errno = errno; continue; }
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno != EINPROGRESS) {
            last_errno = errno;
            close(fd);
            fd = -1;
            continue;
        }
        if (rc != 0) {
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int pr;
            do { pr = poll(&pfd, 1, timeout_ms); } while (pr < 0 && errno == EINTR);
            if (pr <= 0) {
                last_errno = (pr == 0) ? ETIMEDOUT : errno;
                close(fd);
                fd = -1;
                continue;
            }
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
                last_errno = soerr ? soerr : errno;
                close(fd);
                fd = -1;
                continue;
            }
        }
        if (flags >= 0) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        break;
    }
    freeaddrinfo(res);
    if (fd < 0 && err && errsz) {
        const char *es = last_errno ? strerror(last_errno) : "connect failed";
        snprintf(err, errsz, "连接 %s:%d 失败: %s", host, port, es);
    }
    return fd;
}

/* ------------------------------------------------------------------ */
/* FRP message framing                                                */
/* ------------------------------------------------------------------ */
static void be64_put(uint8_t *p, uint64_t v)
{
    for (int i = 7; i >= 0; i--) { p[i] = (uint8_t)v; v >>= 8; }
}

static uint64_t be64_get(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}

static int frp_msg_write_cs(frp_cstream_t *cs, uint8_t type, const char *json)
{
    size_t jl = json ? strlen(json) : 0;
    size_t total = 9 + jl;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return -1;
    buf[0] = type;
    be64_put(buf + 1, (uint64_t)jl);
    if (jl) memcpy(buf + 9, json, jl);
    int rc = frp_cstream_write_all(cs, buf, total);
    free(buf);
    return rc;
}

static int frp_msg_read_cs(frp_cstream_t *cs, uint8_t *type, char **json_out, size_t *len_out)
{
    uint8_t hdr[9];
    if (frp_cstream_read_exact(cs, hdr, sizeof(hdr)) != 0) return -1;
    uint64_t len = be64_get(hdr + 1);
    if (len > 65536) return -1;
    char *s = (char *)malloc((size_t)len + 1);
    if (!s) return -1;
    if (len && frp_cstream_read_exact(cs, s, (size_t)len) != 0) {
        free(s);
        return -1;
    }
    s[len] = 0;
    *type = hdr[0];
    *json_out = s;
    if (len_out) *len_out = (size_t)len;
    return 0;
}

static int hconn_read_exact(hconn_t *hc, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = hconn_read(hc, p + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int frp_msg_write_hc(hconn_t *hc, uint8_t type, const char *json)
{
    size_t jl = json ? strlen(json) : 0;
    uint8_t hdr[9];
    hdr[0] = type;
    be64_put(hdr + 1, (uint64_t)jl);
    if (hconn_write_all(hc, hdr, sizeof(hdr)) != 0) return -1;
    if (jl && hconn_write_all(hc, json, jl) != 0) return -1;
    return 0;
}

static int frp_msg_read_hc(hconn_t *hc, uint8_t *type, char **json_out, size_t *len_out)
{
    uint8_t hdr[9];
    if (hconn_read_exact(hc, hdr, sizeof(hdr)) != 0) return -1;
    uint64_t len = be64_get(hdr + 1);
    if (len > 65536) return -1;
    char *s = (char *)malloc((size_t)len + 1);
    if (!s) return -1;
    if (len && hconn_read_exact(hc, s, (size_t)len) != 0) {
        free(s);
        return -1;
    }
    s[len] = 0;
    *type = hdr[0];
    *json_out = s;
    if (len_out) *len_out = (size_t)len;
    return 0;
}

static void make_auth_json(const char *token, long long ts, char authkey[33])
{
    char tsbuf[32];
    snprintf(tsbuf, sizeof(tsbuf), "%lld", ts);
    char buf[384];
    int n = snprintf(buf, sizeof(buf), "%s%s", token ? token : "", tsbuf);
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    frp_md5_hex(buf, (size_t)n, authkey);
}

/* ------------------------------------------------------------------ */
/* active control connection tracking (for prompt shutdown)           */
/* ------------------------------------------------------------------ */
static pthread_mutex_t g_conn_lock = PTHREAD_MUTEX_INITIALIZER;
static ym_session_t *g_active_ym = NULL;
static int g_active_ctrl_fd = -1;
static volatile int g_shutdown_req = 0;
static volatile sig_atomic_t g_stop_sig = 0;

static int stopping(void)
{
    return g_stop_sig || __atomic_load_n(&g_shutdown_req, __ATOMIC_SEQ_CST);
}

static void client_request_shutdown(void)
{
    __atomic_store_n(&g_shutdown_req, 1, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(&g_conn_lock);
    if (g_active_ym) ym_session_shutdown(g_active_ym);
    if (g_active_ctrl_fd >= 0) shutdown(g_active_ctrl_fd, SHUT_RDWR);
    pthread_mutex_unlock(&g_conn_lock);
}

/* ------------------------------------------------------------------ */
/* work connections (server ReqWorkConn -> local TCP proxy)           */
/* ------------------------------------------------------------------ */
struct work_arg {
    ym_session_t *sess; /* non-NULL when tcp_mux is enabled (extra ref held) */
    char run_id[64];
};

struct copy_arg {
    int lfd;
    hconn_t *work;
};

static void *copy_local_to_work(void *argp)
{
    struct copy_arg *a = (struct copy_arg *)argp;
    uint8_t buf[8192];
    for (;;) {
        ssize_t n = read(a->lfd, buf, sizeof(buf));
        if (n > 0) {
            if (hconn_write_all(a->work, buf, (size_t)n) != 0) break;
        } else if (n == 0) {
            hconn_close_write(a->work);
            break;
        } else {
            if (errno == EINTR) continue;
            hconn_close_write(a->work);
            break;
        }
    }
    return NULL;
}

static void *work_thread(void *argp)
{
    struct work_arg *wa = (struct work_arg *)argp;
    hconn_t wc;
    memset(&wc, 0, sizeof(wc));
    wc.fd = -1;
    ym_stream_t *yst = NULL;
    int lfd = -1;
    char *rjson = NULL;

    if (wa->sess) {
        yst = ym_open_stream(wa->sess);
        if (!yst) {
            flog("work conn: failed to open yamux stream");
            goto done;
        }
        hconn_init_ym(&wc, yst);
    } else {
        char err[160];
        int fd = connect_tcp(g_cfg.server_addr, g_cfg.server_port, 8000, err, sizeof(err));
        if (fd < 0) {
            flog("work conn: %s", err);
            goto done;
        }
        hconn_init_fd(&wc, fd);
    }

    long long ts = (long long)time(NULL);
    char authkey[33];
    make_auth_json(g_cfg.token, ts, authkey);
    char rid_esc[160];
    json_escape(wa->run_id, rid_esc, sizeof(rid_esc));
    char json[512];
    snprintf(json, sizeof(json),
             "{\"run_id\":\"%s\",\"timestamp\":%lld,\"privilege_key\":\"%s\"}",
             rid_esc, ts, authkey);
    if (frp_msg_write_hc(&wc, 'w', json) != 0) {
        flog("work conn: send NewWorkConn failed");
        goto done;
    }

    uint8_t mtype = 0;
    if (frp_msg_read_hc(&wc, &mtype, &rjson, NULL) != 0 || mtype != 's') {
        flog("work conn: read StartWorkConn failed (type=0x%02x)", mtype);
        goto done;
    }
    char pname[64], serr[160];
    json_get_string(rjson, "proxy_name", pname, sizeof(pname));
    json_get_string(rjson, "error", serr, sizeof(serr));
    free(rjson);
    rjson = NULL;
    if (serr[0]) {
        flog("work conn: server error: %s", serr);
        goto done;
    }
    int pidx = proxy_index_by_name(pname);
    if (pidx < 0) {
        flog("work conn: unknown proxy '%s' from server", pname);
        goto done;
    }
    char lerr[160];
    lfd = connect_tcp(g_cfg.proxies[pidx].local_ip, g_cfg.proxies[pidx].local_port, 8000, lerr, sizeof(lerr));
    if (lfd < 0) {
        flog("proxy %s: local connect failed: %s", pname, lerr);
        goto done;
    }
    flog("proxy %s: new connection %s:%d", pname,
         g_cfg.proxies[pidx].local_ip, g_cfg.proxies[pidx].local_port);
    status_conn_add(1);

    struct copy_arg ca;
    ca.lfd = lfd;
    ca.work = &wc;
    pthread_t ct;
    pthread_attr_t cattr;
    pthread_attr_init(&cattr);
    pthread_attr_setstacksize(&cattr, 96 * 1024);
    int have_ct = (pthread_create(&ct, &cattr, copy_local_to_work, &ca) == 0);
    pthread_attr_destroy(&cattr);

    uint8_t buf[8192];
    for (;;) {
        ssize_t n = hconn_read(&wc, buf, sizeof(buf));
        if (n > 0) {
            if (fd_write_full(lfd, buf, (size_t)n) != 0) break;
        } else {
            break;
        }
    }
    shutdown(lfd, SHUT_RDWR);
    if (have_ct) pthread_join(ct, NULL);
    status_conn_add(-1);

done:
    free(rjson);
    if (lfd >= 0) close(lfd);
    if (wc.is_ym && wc.st) hconn_close(&wc);
    else if (wc.fd >= 0) hconn_close(&wc);
    if (wa->sess) ym_session_unref(wa->sess);
    free(wa);
    return NULL;
}

static void spawn_work_thread(ym_session_t *sess, const char *run_id)
{
    struct work_arg *wa = (struct work_arg *)calloc(1, sizeof(*wa));
    if (!wa) return;
    if (sess) {
        ym_session_ref(sess);
        wa->sess = sess;
    }
    snprintf(wa->run_id, sizeof(wa->run_id), "%s", run_id ? run_id : "");
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, work_thread, wa) != 0) {
        flog("failed to create work thread");
        if (wa->sess) ym_session_unref(wa->sess);
        free(wa);
    }
    pthread_attr_destroy(&attr);
}

/* ------------------------------------------------------------------ */
/* client main loop                                                   */
/* ------------------------------------------------------------------ */
static int send_ping(frp_cstream_t *cs)
{
    long long ts = (long long)time(NULL);
    char authkey[33];
    make_auth_json(g_cfg.token, ts, authkey);
    char json[256];
    snprintf(json, sizeof(json), "{\"privilege_key\":\"%s\",\"timestamp\":%lld}", authkey, ts);
    return frp_msg_write_cs(cs, 'h', json);
}

/* Returns 1 if this attempt reached login success, 0 otherwise. */
static int client_attempt(char prev_run_id[64])
{
    char errmsg[256] = "";
    int logged_in = 0;
    int fd = -1;
    hconn_t hc;
    memset(&hc, 0, sizeof(hc));
    hc.fd = -1;
    ym_session_t *s = NULL;
    ym_stream_t *ctrl_st = NULL;
    frp_cstream_t cs;
    int cs_inited = 0;

    char cerr[256];
    fd = connect_tcp(g_cfg.server_addr, g_cfg.server_port, 8000, cerr, sizeof(cerr));
    if (fd < 0) {
        snprintf(errmsg, sizeof(errmsg), "%s", cerr);
        goto cleanup;
    }
    if (g_cfg.tcp_mux) {
        s = ym_session_new(fd);
        if (!s) {
            snprintf(errmsg, sizeof(errmsg), "创建 yamux 会话失败");
            close(fd);
            fd = -1;
            goto cleanup;
        }
        pthread_mutex_lock(&g_conn_lock);
        if (stopping()) {
            pthread_mutex_unlock(&g_conn_lock);
            ym_session_free(s);
            s = NULL;
            goto cleanup;
        }
        g_active_ym = s;
        pthread_mutex_unlock(&g_conn_lock);
        fd = -1; /* owned by yamux session */
        ctrl_st = ym_open_stream(s);
        if (!ctrl_st) {
            snprintf(errmsg, sizeof(errmsg), "打开控制流失败");
            goto cleanup;
        }
        hconn_init_ym(&hc, ctrl_st);
    } else {
        pthread_mutex_lock(&g_conn_lock);
        if (stopping()) {
            pthread_mutex_unlock(&g_conn_lock);
            close(fd);
            fd = -1;
            goto cleanup;
        }
        g_active_ctrl_fd = fd;
        pthread_mutex_unlock(&g_conn_lock);
        hconn_init_fd(&hc, fd);
        fd = -1; /* owned by hc */
    }

    frp_cstream_init(&cs, &hc, g_cfg.token);
    cs_inited = 1;

    /* --- Login (plaintext) --- */
    long long ts = (long long)time(NULL);
    char authkey[33];
    make_auth_json(g_cfg.token, ts, authkey);
    char rid_esc[160];
    json_escape(prev_run_id, rid_esc, sizeof(rid_esc));
    char login[768];
    snprintf(login, sizeof(login),
             "{\"version\":\"%s\",\"hostname\":\"r1869y\",\"os\":\"linux\",\"arch\":\"arm\","
             "\"user\":\"\",\"timestamp\":%lld,\"privilege_key\":\"%s\","
             "\"run_id\":\"%s\",\"pool_count\":0}",
             FRPC_CLIENT_VER, ts, authkey, rid_esc);
    if (frp_msg_write_cs(&cs, 'o', login) != 0) {
        snprintf(errmsg, sizeof(errmsg), "发送 Login 失败");
        goto cleanup;
    }
    uint8_t mtype = 0;
    char *json = NULL;
    if (frp_msg_read_cs(&cs, &mtype, &json, NULL) != 0 || mtype != '1') {
        snprintf(errmsg, sizeof(errmsg), "读取 LoginResp 失败");
        free(json);
        goto cleanup;
    }
    char run_id[64] = "", lerr[200] = "";
    json_get_string(json, "error", lerr, sizeof(lerr));
    json_get_string(json, "run_id", run_id, sizeof(run_id));
    free(json);
    if (lerr[0]) {
        snprintf(errmsg, sizeof(errmsg), "登录 frps 失败: %s", lerr);
        prev_run_id[0] = 0;
        goto cleanup;
    }
    if (!run_id[0]) {
        snprintf(errmsg, sizeof(errmsg), "LoginResp 缺少 run_id");
        goto cleanup;
    }
    snprintf(prev_run_id, 64, "%s", run_id);

    /* Control channel switches to AES-128-CFB after LoginResp. */
    frp_cstream_enable(&cs);

    /* Register configured TCP proxies. */
    for (int i = 0; i < g_cfg.nproxies; i++) {
        char pname[160];
        json_escape(g_cfg.proxies[i].name, pname, sizeof(pname));
        char np[384];
        snprintf(np, sizeof(np),
                 "{\"proxy_name\":\"%s\",\"proxy_type\":\"tcp\",\"remote_port\":%d}",
                 pname, g_cfg.proxies[i].remote_port);
        status_proxy_update(g_cfg.proxies[i].name, "pending", "", "");
        if (frp_msg_write_cs(&cs, 'p', np) != 0) {
            snprintf(errmsg, sizeof(errmsg), "发送 NewProxy 失败");
            goto cleanup;
        }
    }

    logged_in = 1;
    status_set_connected(run_id);
    flog("login to frps %s:%d success: run_id=%s tcp_mux=%d tls=0 proxies=%d",
         g_cfg.server_addr, g_cfg.server_port, run_id, g_cfg.tcp_mux, g_cfg.nproxies);

    long long next_ping = now_ms() + 30000;
    long long last_pong = now_ms();

    for (;;) {
        if (stopping()) break;
        if (!g_cfg.tcp_mux) {
            long long now = now_ms();
            if (now - last_pong > 90000) {
                snprintf(errmsg, sizeof(errmsg), "心跳超时（90 秒无 Pong）");
                break;
            }
            if (now >= next_ping) {
                if (send_ping(&cs) != 0) {
                    snprintf(errmsg, sizeof(errmsg), "发送 Ping 失败");
                    break;
                }
                next_ping = now + 30000;
            }
            struct pollfd pfd;
            pfd.fd = hc.fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, 500);
            if (pr < 0) {
                if (errno == EINTR) continue;
                snprintf(errmsg, sizeof(errmsg), "轮询控制连接失败: %s", strerror(errno));
                break;
            }
            if (pr == 0) continue;
            if (!(pfd.revents & POLLIN)) {
                snprintf(errmsg, sizeof(errmsg), "控制连接已关闭");
                break;
            }
        }
        uint8_t type = 0;
        char *msg = NULL;
        if (frp_msg_read_cs(&cs, &type, &msg, NULL) != 0) {
            snprintf(errmsg, sizeof(errmsg), "与控制服务器的连接已断开");
            break;
        }
        if (type == 'r') {
            /* ReqWorkConn */
            if (g_cfg.tcp_mux) spawn_work_thread(s, run_id);
            else spawn_work_thread(NULL, run_id);
        } else if (type == '2') {
            char pname[64] = "", raddr[64] = "", perr[200] = "";
            json_get_string(msg, "proxy_name", pname, sizeof(pname));
            json_get_string(msg, "remote_addr", raddr, sizeof(raddr));
            json_get_string(msg, "error", perr, sizeof(perr));
            if (pname[0]) {
                if (perr[0]) {
                    status_proxy_update(pname, "error", raddr, perr);
                    flog("proxy %s registration failed: %s", pname, perr);
                } else {
                    status_proxy_update(pname, "running", raddr, "");
                    flog("proxy %s started: remote=%s", pname, raddr[0] ? raddr : "?");
                }
            }
        } else if (type == '4') {
            char perr[160] = "";
            json_get_string(msg, "error", perr, sizeof(perr));
            last_pong = now_ms();
            if (perr[0]) flog("Pong error: %s", perr);
        }
        free(msg);
    }
    if (!stopping() && !errmsg[0])
        snprintf(errmsg, sizeof(errmsg), "与控制服务器的连接已断开");

cleanup:
    pthread_mutex_lock(&g_conn_lock);
    if (s && g_active_ym == s) g_active_ym = NULL;
    if (!g_cfg.tcp_mux && hc.fd >= 0 && g_active_ctrl_fd == hc.fd)
        g_active_ctrl_fd = -1;
    pthread_mutex_unlock(&g_conn_lock);
    if (cs_inited) {
        if (hc.is_ym && hc.st) hconn_close(&hc);
        else if (!hc.is_ym && hc.fd >= 0) hconn_close(&hc);
        pthread_mutex_destroy(&cs.wlock);
    }
    if (fd >= 0) close(fd);
    if (s) {
        ym_session_free(s);
        s = NULL;
    }
    if (!logged_in) {
        if (stopping()) {
            /* normal plugin stop; no error */
        } else {
            if (!errmsg[0]) snprintf(errmsg, sizeof(errmsg), "连接失败");
            status_set_disconnected(errmsg);
            flog("%s", errmsg);
        }
    } else if (!stopping()) {
        if (!errmsg[0]) snprintf(errmsg, sizeof(errmsg), "与控制服务器的连接已断开");
        status_set_disconnected(errmsg);
        flog("%s", errmsg);
    }
    return logged_in;
}

static void *client_thread(void *arg)
{
    (void)arg;
    char prev_run_id[64] = "";
    int backoff = 1000;
    int first = 1;
    while (!stopping()) {
        status_set_state("connecting", NULL, 0);
        (void)first;
        int ok = client_attempt(prev_run_id);
        first = 0;
        if (stopping()) break;
        if (ok) backoff = 1000;
        int waited = 0;
        while (waited < backoff && !stopping()) {
            usleep(200000);
            waited += 200;
        }
        if (backoff < 30000) backoff *= 2;
        if (backoff > 30000) backoff = 30000;
    }
    status_set_state("stopped", NULL, 0);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* plugin UI socket (ui.html + /api/status + /api/health)             */
/* ------------------------------------------------------------------ */
static int ui_send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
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

static const char *status_code_text(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 500: return "Internal Server Error";
    default: return "OK";
    }
}

static void ui_http_reply(int fd, int code, const char *ctype, const char *body, size_t len, int head_only)
{
    char hdr[384];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                     "Connection: close\r\n\r\n",
                     code, status_code_text(code), ctype, len);
    if (n < 0) return;
    if (ui_send_all(fd, hdr, (size_t)n) != 0) return;
    if (!head_only && len) ui_send_all(fd, body, len);
}

static void ui_json_reply(int fd, int code, const char *json, int head_only)
{
    ui_http_reply(fd, code, "application/json; charset=utf-8", json, strlen(json), head_only);
}

static char *build_status_json(void)
{
    struct frpc_status st;
    pthread_mutex_lock(&g_lock);
    st = g_st;
    pthread_mutex_unlock(&g_lock);

    struct sbuf b;
    memset(&b, 0, sizeof(b));
    sb_puts(&b, "{\"ok\":true,\"configured\":");
    sb_puts(&b, st.configured ? "true" : "false");
    sb_puts(&b, ",\"state\":");
    sb_json_str(&b, st.state);
    sb_puts(&b, ",\"config_error\":");
    sb_json_str(&b, st.config_error);
    sb_puts(&b, ",\"server_addr\":");
    sb_json_str(&b, st.server_addr);
    sb_printf(&b, ",\"server_port\":%d,\"tcp_mux\":%s", st.server_port, st.tcp_mux ? "true" : "false");
    sb_puts(&b, ",\"run_id\":");
    sb_json_str(&b, st.run_id);
    sb_puts(&b, ",\"last_error\":");
    sb_json_str(&b, st.last_error);
    sb_printf(&b, ",\"connected_since\":%lld,\"active_conns\":%d,\"total_conns\":%u",
              st.connected_since, st.active_conns, st.total_conns);
    sb_puts(&b, ",\"proxies\":[");
    for (int i = 0; i < st.nproxies && i < MAX_PROXIES; i++) {
        struct proxy_state *ps = &st.proxies[i];
        if (i) sb_puts(&b, ",");
        sb_puts(&b, "{\"name\":");
        sb_json_str(&b, ps->name);
        sb_puts(&b, ",\"local_ip\":");
        sb_json_str(&b, ps->local_ip);
        sb_printf(&b, ",\"local_port\":%d,\"remote_port\":%d", ps->local_port, ps->remote_port);
        sb_puts(&b, ",\"remote_addr\":");
        sb_json_str(&b, ps->remote_addr);
        sb_puts(&b, ",\"state\":");
        sb_json_str(&b, ps->state);
        sb_puts(&b, ",\"error\":");
        sb_json_str(&b, ps->error);
        sb_puts(&b, "}");
    }
    sb_puts(&b, "]}");
    if (b.oom) {
        free(b.p);
        return NULL;
    }
    return b.p;
}

static const char *ui_file_path(void)
{
    static char path[256];
    const char *env = getenv("FRPC_UI");
    if (env && *env) return env;
    env = getenv("PLUGIN_DIR");
    if (env && *env) {
        snprintf(path, sizeof(path), "%s/ui.html", env);
        return path;
    }
    return P_UI_DEFAULT;
}

static void ui_handle_client(int fd)
{
    struct timeval tv;
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    char req[8192];
    size_t len = 0;
    while (len < sizeof(req) - 1) {
        ssize_t n = recv(fd, req + len, sizeof(req) - 1 - len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        len += (size_t)n;
        req[len] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    if (len == 0) return;
    req[len] = 0;
    char *eol = strstr(req, "\r\n");
    if (!eol) {
        ui_json_reply(fd, 400, "{\"ok\":false,\"error\":\"bad request\"}", 0);
        return;
    }
    *eol = 0;
    char *sp1 = strchr(req, ' ');
    if (!sp1) {
        ui_json_reply(fd, 400, "{\"ok\":false,\"error\":\"bad request\"}", 0);
        return;
    }
    *sp1 = 0;
    const char *method = req;
    char *target = sp1 + 1;
    char *sp2 = strchr(target, ' ');
    if (sp2) *sp2 = 0;
    int head_only = !strcmp(method, "HEAD");
    if (strcmp(method, "GET") && strcmp(method, "HEAD")) {
        ui_json_reply(fd, 405, "{\"ok\":false,\"error\":\"method not allowed\"}", head_only);
        return;
    }
    char *q = strchr(target, '?');
    if (q) *q = 0;
    if (!strcmp(target, "/") || !strcmp(target, "/ui.html") || !strcmp(target, "/index.html")) {
        const char *path = ui_file_path();
        int ufd = open(path, O_RDONLY);
        if (ufd < 0) {
            const char *nf = "ui.html not found\n";
            ui_http_reply(fd, 404, "text/plain; charset=utf-8", nf, strlen(nf), head_only);
            return;
        }
        struct stat stbuf;
        if (fstat(ufd, &stbuf) != 0 || stbuf.st_size < 0 || stbuf.st_size > 131072) {
            close(ufd);
            const char *er = "ui.html too large\n";
            ui_http_reply(fd, 500, "text/plain; charset=utf-8", er, strlen(er), head_only);
            return;
        }
        size_t sz = (size_t)stbuf.st_size;
        char *buf = (char *)malloc(sz + 1);
        if (!buf) {
            close(ufd);
            ui_json_reply(fd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
            return;
        }
        size_t got = 0;
        while (got < sz) {
            ssize_t n = read(ufd, buf + got, sz - got);
            if (n <= 0) { if (n < 0 && errno == EINTR) continue; break; }
            got += (size_t)n;
        }
        close(ufd);
        buf[got] = 0;
        ui_http_reply(fd, 200, "text/html; charset=utf-8", buf, got, head_only);
        free(buf);
        return;
    }
    if (!strcmp(target, "/api/status")) {
        char *json = build_status_json();
        if (!json) ui_json_reply(fd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
        else {
            ui_json_reply(fd, 200, json, head_only);
            free(json);
        }
        return;
    }
    if (!strcmp(target, "/api/health")) {
        ui_json_reply(fd, 200, "{\"ok\":true,\"service\":\"frpc-plugin\"}", head_only);
        return;
    }
    if (!strcmp(target, "/favicon.ico")) {
        ui_http_reply(fd, 204, "text/plain; charset=utf-8", "", 0, head_only);
        return;
    }
    ui_json_reply(fd, 404, "{\"ok\":false,\"error\":\"not found\"}", head_only);
}

static int ui_listen(void)
{
    unlink(P_UI_SOCK);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        flog("ui socket failed: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", P_UI_SOCK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        flog("ui bind %s failed: %s", P_UI_SOCK, strerror(errno));
        close(fd);
        return -1;
    }
    chmod(P_UI_SOCK, 0600);
    if (listen(fd, 8) != 0) {
        flog("ui listen %s failed: %s", P_UI_SOCK, strerror(errno));
        close(fd);
        unlink(P_UI_SOCK);
        return -1;
    }
    return fd;
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */
static void on_signal(int sig)
{
    (void)sig;
    g_stop_sig = 1;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s [--check FILE]\n"
            "       %s            (daemon; config from $PLUGIN_CFG or %s)\n",
            prog, prog, P_CFG_DEFAULT);
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "--check")) {
        struct frpc_cfg cfg;
        char err[256];
        int pr = parse_cfg_file(argv[2], &cfg, err, sizeof(err));
        if (pr < 0) {
            printf("INVALID: %s\n", err);
            return 1;
        }
        if (pr == 0) {
            printf("UNCONFIGURED\n");
            return 2;
        }
        printf("VALID: server=%s:%d tcp_mux=%d token=%s proxies=%d",
               cfg.server_addr, cfg.server_port, cfg.tcp_mux,
               cfg.token[0] ? "set" : "empty", cfg.nproxies);
        for (int i = 0; i < cfg.nproxies; i++) {
            printf(" [%s tcp %s:%d -> :%d]", cfg.proxies[i].name,
                   cfg.proxies[i].local_ip, cfg.proxies[i].local_port,
                   cfg.proxies[i].remote_port);
        }
        printf("\n");
        return 0;
    }
    if (argc >= 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") ||
                      !strcmp(argv[1], "--version"))) {
        usage(argv[0]);
        return 0;
    }

    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGHUP, SIG_IGN);

    const char *cfgpath = getenv("PLUGIN_CFG");
    if (!cfgpath || !*cfgpath) cfgpath = P_CFG_DEFAULT;
    char cfg_err[256] = "";
    int pr = parse_cfg_file(cfgpath, &g_cfg, cfg_err, sizeof(cfg_err));
    status_init_from_cfg(&g_cfg, pr, cfg_err);
    if (pr == 1) {
        flog("config loaded: server=%s:%d tcp_mux=%d token=%s proxies=%d",
             g_cfg.server_addr, g_cfg.server_port, g_cfg.tcp_mux,
             g_cfg.token[0] ? "set" : "empty", g_cfg.nproxies);
        for (int i = 0; i < g_cfg.nproxies; i++)
            flog("  proxy %s: tcp %s:%d -> remote_port %d", g_cfg.proxies[i].name,
                 g_cfg.proxies[i].local_ip, g_cfg.proxies[i].local_port,
                 g_cfg.proxies[i].remote_port);
    } else if (pr == 0) {
        flog("config is empty (unconfigured); open plugin settings in the Web console");
    } else {
        flog("config invalid: %s", cfg_err);
    }

    int ui_fd = ui_listen();
    if (ui_fd < 0) return 1;

    pthread_t client_th;
    int client_started = 0;
    if (pr == 1) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 160 * 1024);
        if (pthread_create(&client_th, &attr, client_thread, NULL) == 0)
            client_started = 1;
        else
            flog("failed to create client thread");
        pthread_attr_destroy(&attr);
    }

    while (!g_stop_sig) {
        struct pollfd pfd;
        pfd.fd = ui_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int prpoll = poll(&pfd, 1, 200);
        if (prpoll < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (prpoll == 0) continue;
        if (pfd.revents & POLLIN) {
            int cfd = accept(ui_fd, NULL, NULL);
            if (cfd >= 0) {
                ui_handle_client(cfd);
                close(cfd);
            }
        }
    }

    if (client_started) {
        client_request_shutdown();
        pthread_join(client_th, NULL);
    }
    close(ui_fd);
    unlink(P_UI_SOCK);
    return 0;
}
