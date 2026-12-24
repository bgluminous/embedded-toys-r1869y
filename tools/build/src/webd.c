/* webd: tiny static HTTP server + plugin-mgr control API for R1869Y.
 *
 * Serves the management page from /mnt/userdata/srv/web (fallback
 * /usr/share/web) and proxies JSON API calls to the plugin-mgr UNIX control
 * socket (/tmp/run/plugin-mgr.sock).  No external dependencies, single
 * threaded, Connection: close, IPv4.
 *
 * Usage: webd [-p port]     (default port 80)
 *
 * API:
 *   GET  /api/health
 *   GET  /api/system         (CPU / memory / uptime / load / userdata+/tmp / mtd)
 *   GET  /api/list
 *   GET  /api/status?id=<ID>
 *   GET  /api/log?id=<ID>&bytes=<1..8192>
 *   POST /api/action   (application/x-www-form-urlencoded: action=...&id=...)
 *        action: start|stop|restart|reload|enable|disable|scan|uninstall
 *                reload with id = re-read disk .xil + .cfg into RAM and restart
 *   POST /api/upload   (raw .xil plugin package body, <= 2 MiB; XIL1869Y only)
 *   GET/POST /api/config?id=<id> (read/save local plugin .cfg, <= 8 KiB)
 *        streams to /mnt/userdata/plugins/.incoming.tmp, then plugin-mgr INSTALL
 *   GET  /api/panel/<id>.js   (staged plugin root panel.js UI extension)
 *   ANY  /api/plugin/<id>/... (proxy to plugin settings UI/API at /tmp/run/plugin-<id>.sock)
 *   GET  /api/files?path=<rel>   (list directory under /mnt/userdata)
 *   GET  /api/files/size?path=<rel> (recursive folder size)
 *   GET  /api/files/usage?path=<rel> (current directory usage composition)
 *   GET  /api/file?path=<rel>    (download file for editing/download)
 *   POST /api/file?path=<rel>[&overwrite=1] (raw file upload/save, <= 2 MiB)
 *   POST /api/files/op          (op=mkdir|delete|rename, path=, dst=)
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define CTL_SOCK      "/tmp/run/plugin-mgr.sock"
#define WEB_PRIMARY   "/mnt/userdata/srv/web"
#define WEB_FALLBACK  "/usr/share/web"
#define PKG_LOCAL_DIR "/mnt/userdata/plugins"
#define PKG_UPLOAD_TMP "/mnt/userdata/plugins/.incoming.tmp"
#define PKG_CFG_TMP    "/mnt/userdata/plugins/.cfg.incoming.tmp"
#define CFG_WEB_MAX    8192
#define FILE_ROOT      "/mnt/userdata"
#define PKG_MAGIC      "XIL1869Y"
#define MAX_REQ       16384
#define MAX_BODY      4096
#define MAX_UPLOAD    (2 * 1024 * 1024)
#define MAX_PATH      512
#define MAX_CTL       131072
#define MAX_FILE      (1024 * 1024)

static char g_req[MAX_REQ + 1];
static char g_hdrs[MAX_REQ + 1];
static char g_body[MAX_BODY + 1];
static char g_path[MAX_PATH + 1];
static char g_query[MAX_REQ + 1];
static char g_ctl[MAX_CTL + 1];

static int send_all(int fd, const void *buf, size_t len)
{
    const char *p = (const char *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, p + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static const char *reason_phrase(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default:  return "Error";
    }
}

static int http_send(int fd, int code, const char *ctype, const char *body,
                     size_t len, int head_only)
{
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Cache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Connection: close\r\n"
                     "\r\n",
                     code, reason_phrase(code), ctype, len);
    if (n < 0 || (size_t)n >= sizeof(hdr)) return -1;
    if (send_all(fd, hdr, (size_t)n) != 0) return -1;
    if (!head_only && len > 0 && send_all(fd, body, len) != 0) return -1;
    return 0;
}

static int http_text(int fd, int code, const char *text, int head_only)
{
    return http_send(fd, code, "text/plain; charset=utf-8", text, strlen(text), head_only);
}

static int http_json(int fd, int code, const char *json, int head_only)
{
    return http_send(fd, code, "application/json; charset=utf-8", json, strlen(json), head_only);
}

static int valid_id(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n > 20) return 0;
    for (const char *p = id; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return 0;
    return 1;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dstsz, int plus_space)
{
    size_t o = 0;
    if (dstsz == 0) return;
    for (const unsigned char *p = (const unsigned char *)src; *p && o + 1 < dstsz; p++) {
        if (*p == '%' && p[1] && p[2]) {
            int h = hexval(p[1]), l = hexval(p[2]);
            if (h >= 0 && l >= 0) {
                dst[o++] = (char)((h << 4) | l);
                p += 2;
                continue;
            }
        }
        if (*p == '+' && plus_space) dst[o++] = ' ';
        else dst[o++] = (char)*p;
    }
    dst[o] = 0;
}

static int get_param(const char *query, const char *key, char *out, size_t outsz)
{
    size_t klen = strlen(key);
    const char *p = query;
    out[0] = 0;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t plen = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', plen);
        if (eq) {
            size_t nlen = (size_t)(eq - p);
            if (nlen == klen && strncasecmp(p, key, klen) == 0) {
                char tmp[MAX_REQ + 1];
                size_t vlen = plen - nlen - 1;
                if (vlen > MAX_REQ) vlen = MAX_REQ;
                memcpy(tmp, eq + 1, vlen);
                tmp[vlen] = 0;
                url_decode(tmp, out, outsz, 1);
                return 1;
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

/* Send one command line to plugin-mgr control socket, read JSON reply. */
static int ctl_cmd_timeout(const char *cmd, char *out, size_t outsz, int timeout_sec)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv;
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", CTL_SOCK);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    size_t clen = strlen(cmd);
    char line[600];
    if (clen + 2 > sizeof(line)) { close(fd); return -1; }
    memcpy(line, cmd, clen);
    line[clen] = '\n';
    if (send_all(fd, line, clen + 1) != 0) { close(fd); return -1; }
    shutdown(fd, SHUT_WR);
    size_t got = 0;
    while (got + 1 < outsz) {
        ssize_t n = recv(fd, out + got, outsz - 1 - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    while (got > 0 && (out[got - 1] == '\n' || out[got - 1] == '\r')) got--;
    out[got] = 0;
    return got > 0 ? 0 : -1;
}

static int ctl_cmd(const char *cmd, char *out, size_t outsz)
{
    return ctl_cmd_timeout(cmd, out, outsz, 3);
}

static const char *mime_type(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm")) return "text/html; charset=utf-8";
    if (!strcasecmp(dot, ".css")) return "text/css; charset=utf-8";
    if (!strcasecmp(dot, ".js")) return "application/javascript; charset=utf-8";
    if (!strcasecmp(dot, ".json")) return "application/json; charset=utf-8";
    if (!strcasecmp(dot, ".svg")) return "image/svg+xml";
    if (!strcasecmp(dot, ".png")) return "image/png";
    if (!strcasecmp(dot, ".ico")) return "image/x-icon";
    if (!strcasecmp(dot, ".txt")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

static int serve_file(int cfd, const char *urlpath, int head_only)
{
    char full[1024];
    int fd = -1;
    struct stat st;
    const char *roots[2] = { WEB_PRIMARY, WEB_FALLBACK };
    for (int i = 0; i < 2 && fd < 0; i++) {
        int n = snprintf(full, sizeof(full), "%s%s", roots[i], urlpath);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        int f = open(full, O_RDONLY);
        if (f < 0) continue;
        if (fstat(f, &st) == 0 && S_ISREG(st.st_mode)) fd = f;
        else close(f);
    }
    if (fd < 0) return http_text(cfd, 404, "Not Found\n", head_only);
    if (st.st_size < 0 || st.st_size > MAX_FILE) {
        close(fd);
        return http_text(cfd, 500, "File too large\n", head_only);
    }
    size_t len = (size_t)st.st_size;
    char *buf = len ? malloc(len) : NULL;
    if (len && !buf) {
        close(fd);
        return http_text(cfd, 500, "Out of memory\n", head_only);
    }
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, buf + got, len - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != len) {
        free(buf);
        return http_text(cfd, 500, "Read error\n", head_only);
    }
    int rc = http_send(cfd, 200, mime_type(urlpath), buf ? buf : "", len, head_only);
    free(buf);
    return rc;
}

/* ------------------------------------------------------------------ */
/* file manager API: confined to /mnt/userdata/srv                    */
/* ------------------------------------------------------------------ */
#define FILE_REL_MAX 448
static int write_all_fd(int fd, const void *buf, size_t len);

struct jbuf { char *p; size_t len, cap; int oom; };

static void jb_need(struct jbuf *j, size_t extra)
{
    if (j->oom) return;
    if (j->len + extra + 1 <= j->cap) return;
    size_t nc = j->cap ? j->cap : 4096;
    while (nc < j->len + extra + 1) nc *= 2;
    char *np = realloc(j->p, nc);
    if (!np) { j->oom = 1; return; }
    j->p = np;
    j->cap = nc;
}

static void jb_puts(struct jbuf *j, const char *s)
{
    size_t n = strlen(s);
    jb_need(j, n);
    if (j->oom) return;
    memcpy(j->p + j->len, s, n);
    j->len += n;
    j->p[j->len] = 0;
}

static void jb_printf(struct jbuf *j, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) jb_puts(j, tmp);
}

static void jb_json_str(struct jbuf *j, const char *s)
{
    jb_puts(j, "\"");
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { char t[3] = {'\\', (char)c, 0}; jb_puts(j, t); }
        else if (c == '\n') jb_puts(j, "\\n");
        else if (c == '\r') jb_puts(j, "\\r");
        else if (c == '\t') jb_puts(j, "\\t");
        else if (c < 0x20 || c == 0x7f) jb_printf(j, "\\u%04x", c);
        else { char t[2] = {(char)c, 0}; jb_puts(j, t); }
    }
    jb_puts(j, "\"");
}

/* Validate a relative path under FILE_ROOT: no empty/dot/dotdot segments,
 * no backslash/control chars, no hidden/dot names. allow_empty = root itself. */
static int file_rel_check(const char *in, char *out, size_t outsz, int allow_empty)
{
    if (!in || !out || outsz < 2) return -1;
    out[0] = 0;
    if (!*in) return allow_empty ? 0 : -1;
    size_t o = 0;
    const char *p = in;
    while (*p) {
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t n = (size_t)(p - s);
        if (n == 0 || n > 200) return -1;
        if (s[0] == '.') return -1;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x20 || c == 0x7f || c == '\\') return -1;
        }
        if (o && o + 1 >= outsz) return -1;
        if (o) out[o++] = '/';
        if (o + n >= outsz) return -1;
        memcpy(out + o, s, n);
        o += n;
        if (*p == '/') {
            p++;
            if (!*p) return -1;
        }
    }
    out[o] = 0;
    return 0;
}

static void file_parent_of(const char *rel, char *parent, size_t psz)
{
    const char *sl = strrchr(rel, '/');
    if (!sl) { if (psz) parent[0] = 0; return; }
    size_t n = (size_t)(sl - rel);
    if (n >= psz) n = psz ? psz - 1 : 0;
    memcpy(parent, rel, n);
    if (psz) parent[n] = 0;
}

static int file_build_full(const char *rel, char *full, size_t fsz)
{
    if (!rel || !*rel) return snprintf(full, fsz, "%s", FILE_ROOT) >= (int)fsz ? -1 : 0;
    int n = snprintf(full, fsz, "%s/%s", FILE_ROOT, rel);
    return (n < 0 || (size_t)n >= fsz) ? -1 : 0;
}

static int file_text_name(const char *name, unsigned long long size)
{
    if (size > 65536) return 0;
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    static const char *exts[] = { ".txt", ".cfg", ".conf", ".ini", ".json", ".md", ".sh",
                                  ".log", ".js", ".css", ".html", ".htm", ".xml", ".list",
                                  ".state", NULL };
    for (int i = 0; exts[i]; i++)
        if (!strcasecmp(dot, exts[i])) return 1;
    return 0;
}

struct fentry {
    char name[256];
    int isdir;
    unsigned long long size;
    long long mtime;
    int text;
};

static int fentry_cmp(const void *pa, const void *pb)
{
    const struct fentry *a = (const struct fentry *)pa;
    const struct fentry *b = (const struct fentry *)pb;
    if (a->isdir != b->isdir) return b->isdir - a->isdir;
    return strcasecmp(a->name, b->name);
}

static int file_rm_rf(const char *path, int depth)
{
    if (depth > 16) return -1;
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        int err = 0;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[1024];
            int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
            if (n < 0 || (size_t)n >= sizeof(child)) { err = 1; continue; }
            if (file_rm_rf(child, depth + 1) != 0) err = 1;
        }
        closedir(d);
        if (err) return -1;
        return rmdir(path);
    }
    return unlink(path);
}

static int file_dir_size_calc(const char *path, int depth, unsigned long long *bytes,
                              unsigned long long *files, unsigned long long *dirs)
{
    if (depth > 16) return -1;
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *de;
    int err = 0;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[1024];
        int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) { err = 1; continue; }
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            (*dirs)++;
            if (file_dir_size_calc(child, depth + 1, bytes, files, dirs) != 0) err = 1;
        } else if (S_ISREG(st.st_mode)) {
            *bytes += (unsigned long long)st.st_size;
            (*files)++;
        }
    }
    closedir(d);
    return err ? -1 : 0;
}

static int handle_api_files_size(int cfd, const char *query, int head_only)
{
    char raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    raw[0] = 0;
    get_param(query, "path", raw, sizeof(raw));
    if (file_rel_check(raw, rel, sizeof(rel), 1) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", head_only);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", head_only);
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode))
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"directory not found\"}", head_only);
    unsigned long long bytes = 0, files = 0, dirs = 0;
    if (file_dir_size_calc(full, 0, &bytes, &files, &dirs) != 0)
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot fully read directory\"}", head_only);
    struct jbuf j;
    memset(&j, 0, sizeof(j));
    jb_puts(&j, "{\"ok\":true,\"path\":");
    jb_json_str(&j, rel);
    jb_printf(&j, ",\"size\":%llu,\"files\":%llu,\"dirs\":%llu}", bytes, files, dirs);
    if (j.oom) { free(j.p); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only); }
    int rc = http_json(cfd, 200, j.p, head_only);
    free(j.p);
    return rc;
}

static int handle_api_files_usage(int cfd, const char *query, int head_only)
{
    char raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    raw[0] = 0;
    get_param(query, "path", raw, sizeof(raw));
    if (file_rel_check(raw, rel, sizeof(rel), 1) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", head_only);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", head_only);
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode))
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"directory not found\"}", head_only);
    DIR *d = opendir(full);
    if (!d)
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"directory not found\"}", head_only);
    struct jbuf j;
    memset(&j, 0, sizeof(j));
    jb_puts(&j, "{\"ok\":true,\"path\":");
    jb_json_str(&j, rel);
    jb_puts(&j, ",\"entries\":[");
    unsigned long long total = 0;
    int count = 0, first = 1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && count < 512) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[1024];
        int n = snprintf(child, sizeof(child), "%s/%s", full, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) continue;
        struct stat cst;
        if (lstat(child, &cst) != 0) continue;
        unsigned long long sz = 0;
        const char *typ = NULL;
        if (S_ISDIR(cst.st_mode)) {
            typ = "dir";
            unsigned long long fb = 0, ff = 0, fd = 0;
            if (file_dir_size_calc(child, 0, &fb, &ff, &fd) == 0) sz = fb;
        } else if (S_ISREG(cst.st_mode)) {
            typ = "file";
            sz = (unsigned long long)cst.st_size;
        } else {
            continue;
        }
        if (!first) jb_puts(&j, ",");
        first = 0;
        jb_puts(&j, "{\"name\":");
        jb_json_str(&j, de->d_name);
        jb_printf(&j, ",\"type\":\"%s\",\"size\":%llu}", typ, sz);
        total += sz;
        count++;
    }
    closedir(d);
    jb_printf(&j, "],\"total\":%llu}", total);
    if (j.oom) { free(j.p); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only); }
    int rc = http_json(cfd, 200, j.p, head_only);
    free(j.p);
    return rc;
}

static int handle_api_files_list(int cfd, const char *query, int head_only)
{
    char raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    raw[0] = 0;
    get_param(query, "path", raw, sizeof(raw));
    if (file_rel_check(raw, rel, sizeof(rel), 1) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", head_only);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", head_only);
    DIR *d = opendir(full);
    if (!d)
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"directory not found\"}", head_only);
    struct fentry *ents = calloc(512, sizeof(*ents));
    int count = 0;
    if (!ents) { closedir(d); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only); }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && count < 512) {
        if (de->d_name[0] == '.') continue;
        char child[1024];
        int n = snprintf(child, sizeof(child), "%s/%s", full, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
        struct fentry *e = &ents[count];
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        e->isdir = S_ISDIR(st.st_mode) ? 1 : 0;
        e->size = S_ISREG(st.st_mode) ? (unsigned long long)st.st_size : 0;
        e->mtime = (long long)st.st_mtime;
        e->text = S_ISREG(st.st_mode) ? file_text_name(e->name, e->size) : 0;
        count++;
    }
    closedir(d);
    qsort(ents, (size_t)count, sizeof(*ents), fentry_cmp);
    struct jbuf j;
    memset(&j, 0, sizeof(j));
    jb_puts(&j, "{\"ok\":true,\"root\":\"/mnt/userdata\",\"path\":");
    jb_json_str(&j, rel);
    jb_puts(&j, ",\"abs\":");
    jb_json_str(&j, full);
    char parent[FILE_REL_MAX + 1];
    file_parent_of(rel, parent, sizeof(parent));
    jb_puts(&j, ",\"parent\":");
    if (!rel[0]) jb_puts(&j, "null");
    else jb_json_str(&j, parent);
    jb_puts(&j, ",\"entries\":[");
    for (int i = 0; i < count; i++) {
        struct fentry *e = &ents[i];
        if (i) jb_puts(&j, ",");
        jb_puts(&j, "{\"name\":");
        jb_json_str(&j, e->name);
        jb_printf(&j, ",\"type\":\"%s\",\"size\":%llu,\"mtime\":%lld,\"text\":%s}",
                  e->isdir ? "dir" : "file", e->size, e->mtime, e->text ? "true" : "false");
    }
    jb_puts(&j, "]}");
    free(ents);
    if (j.oom) { free(j.p); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only); }
    int rc = http_json(cfd, 200, j.p, head_only);
    free(j.p);
    return rc;
}

static int handle_api_file_download(int cfd, const char *query, int head_only)
{
    char raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    raw[0] = 0;
    if (!get_param(query, "path", raw, sizeof(raw)) ||
        file_rel_check(raw, rel, sizeof(rel), 0) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", head_only);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", head_only);
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode))
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"file not found\"}", head_only);
    int fd = open(full, O_RDONLY);
    if (fd < 0)
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot open file\"}", head_only);
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"file not found\"}", head_only);
    }
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    char fn[256];
    size_t fi = 0;
    for (const unsigned char *p = (const unsigned char *)base; *p && fi + 1 < sizeof(fn); p++) {
        unsigned char c = *p;
        if (c < 0x20 || c >= 0x7f || c == '"' || c == '\\') c = '_';
        fn[fi++] = (char)c;
    }
    fn[fi] = 0;
    if (!fn[0]) snprintf(fn, sizeof(fn), "download.bin");
    char hdr[768];
    int hn = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\n"
                      "Content-Type: application/octet-stream\r\n"
                      "Content-Length: %lld\r\n"
                      "Content-Disposition: attachment; filename=\"%s\"\r\n"
                      "Cache-Control: no-store\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "Connection: close\r\n"
                      "\r\n",
                      (long long)st.st_size, fn);
    if (hn < 0 || (size_t)hn >= sizeof(hdr) || send_all(cfd, hdr, (size_t)hn) != 0) {
        close(fd);
        return -1;
    }
    if (!head_only) {
        char buf[8192];
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n < 0) { if (errno == EINTR) continue; break; }
            if (n == 0) break;
            if (send_all(cfd, buf, (size_t)n) != 0) break;
        }
    }
    close(fd);
    return 0;
}

static int handle_api_file_write(int cfd, size_t content_len, const char *pre, size_t prelen, const char *query)
{
    char raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    raw[0] = 0;
    if (!get_param(query, "path", raw, sizeof(raw)) ||
        file_rel_check(raw, rel, sizeof(rel), 0) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", 0);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", 0);
    char ow[8] = "";
    int overwrite = get_param(query, "overwrite", ow, sizeof(ow)) && !strcmp(ow, "1");
    char parent[FILE_REL_MAX + 1], pfull[FILE_REL_MAX + 600];
    file_parent_of(rel, parent, sizeof(parent));
    if (file_build_full(parent, pfull, sizeof(pfull)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", 0);
    struct stat pst;
    if (stat(pfull, &pst) != 0 || !S_ISDIR(pst.st_mode))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"parent directory not found\"}", 0);
    struct stat tst;
    if (lstat(full, &tst) == 0) {
        if (!S_ISREG(tst.st_mode))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"cannot overwrite non-regular file\"}", 0);
        if (!overwrite)
            return http_json(cfd, 409, "{\"ok\":false,\"error\":\"file already exists\"}", 0);
    }
    char tmpfull[FILE_REL_MAX + 640];
    if (snprintf(tmpfull, sizeof(tmpfull), "%s/.upload.tmp", pfull) >= (int)sizeof(tmpfull))
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"path too long\"}", 0);
    int ofd = open(tmpfull, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ofd < 0)
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot create upload file\"}", 0);
    size_t written = 0;
    int err = 0;
    size_t take = prelen > content_len ? content_len : prelen;
    if (take && write_all_fd(ofd, pre, take) != 0) err = 1;
    written = take;
    char buf[8192];
    while (!err && written < content_len) {
        size_t want = content_len - written;
        if (want > sizeof(buf)) want = sizeof(buf);
        ssize_t n = recv(cfd, buf, want, 0);
        if (n < 0) { if (errno == EINTR) continue; err = 1; break; }
        if (n == 0) { err = 1; break; }
        if (write_all_fd(ofd, buf, (size_t)n) != 0) { err = 1; break; }
        written += (size_t)n;
    }
    if (!err && fsync(ofd) != 0) err = 1;
    if (close(ofd) != 0) err = 1;
    if (err || rename(tmpfull, full) != 0) {
        unlink(tmpfull);
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"upload interrupted or write failed\"}", 0);
    }
    struct jbuf j;
    memset(&j, 0, sizeof(j));
    jb_puts(&j, "{\"ok\":true,\"path\":");
    jb_json_str(&j, rel);
    jb_printf(&j, ",\"size\":%zu}", content_len);
    if (j.oom) { free(j.p); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", 0); }
    int rc = http_json(cfd, 200, j.p, 0);
    free(j.p);
    return rc;
}

static int handle_api_file_op(int cfd, int head_only)
{
    char op[16], raw[MAX_REQ + 1], rel[FILE_REL_MAX + 1], full[FILE_REL_MAX + 600];
    op[0] = raw[0] = 0;
    if (!get_param(g_body, "op", op, sizeof(op)) || !op[0])
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"missing op\"}", head_only);
    if (!get_param(g_body, "path", raw, sizeof(raw)))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"missing path\"}", head_only);
    if (file_rel_check(raw, rel, sizeof(rel), 0) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid path\"}", head_only);
    if (file_build_full(rel, full, sizeof(full)) != 0)
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"path too long\"}", head_only);
    if (!strcasecmp(op, "mkdir")) {
        struct stat st;
        if (lstat(full, &st) == 0)
            return http_json(cfd, 409, "{\"ok\":false,\"error\":\"already exists\"}", head_only);
        char parent[FILE_REL_MAX + 1], pfull[FILE_REL_MAX + 600];
        file_parent_of(rel, parent, sizeof(parent));
        if (file_build_full(parent, pfull, sizeof(pfull)) != 0 ||
            stat(pfull, &st) != 0 || !S_ISDIR(st.st_mode))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"parent directory not found\"}", head_only);
        if (mkdir(full, 0755) != 0)
            return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot create folder\"}", head_only);
    } else if (!strcasecmp(op, "delete")) {
        struct stat st;
        if (lstat(full, &st) != 0)
            return http_json(cfd, 404, "{\"ok\":false,\"error\":\"not found\"}", head_only);
        if (file_rm_rf(full, 0) != 0)
            return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot delete\"}", head_only);
    } else if (!strcasecmp(op, "rename")) {
        char dstraw[512], dst[256];
        dstraw[0] = 0;
        if (!get_param(g_body, "dst", dstraw, sizeof(dstraw)) ||
            file_rel_check(dstraw, dst, sizeof(dst), 0) != 0 || strchr(dst, '/'))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid new name\"}", head_only);
        char parent[FILE_REL_MAX + 1], newrel[FILE_REL_MAX + 300], newfull[FILE_REL_MAX + 700];
        file_parent_of(rel, parent, sizeof(parent));
        if (parent[0]) snprintf(newrel, sizeof(newrel), "%s/%s", parent, dst);
        else snprintf(newrel, sizeof(newrel), "%s", dst);
        if (file_build_full(newrel, newfull, sizeof(newfull)) != 0)
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"name too long\"}", head_only);
        struct stat st;
        if (lstat(full, &st) != 0)
            return http_json(cfd, 404, "{\"ok\":false,\"error\":\"not found\"}", head_only);
        if (lstat(newfull, &st) == 0)
            return http_json(cfd, 409, "{\"ok\":false,\"error\":\"target already exists\"}", head_only);
        if (rename(full, newfull) != 0)
            return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot rename\"}", head_only);
        struct jbuf j;
        memset(&j, 0, sizeof(j));
        jb_puts(&j, "{\"ok\":true,\"path\":");
        jb_json_str(&j, newrel);
        jb_puts(&j, "}");
        if (j.oom) { free(j.p); return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only); }
        int rc = http_json(cfd, 200, j.p, head_only);
        free(j.p);
        return rc;
    } else {
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"unknown op\"}", head_only);
    }
    return http_json(cfd, 200, "{\"ok\":true}", head_only);
}

/* ------------------------------------------------------------------ */
/* system resource monitoring: /api/system (procfs + statvfs)         */
/* ------------------------------------------------------------------ */
static char g_sys[16384];

static int sys_read_file(const char *path, char *buf, size_t maxlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got + 1 < maxlen) {
        ssize_t n = read(fd, buf + got, maxlen - 1 - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    buf[got] = 0;
    return got > 0 ? (int)got : -1;
}

struct cpu_times {
    unsigned long long total;
    unsigned long long idle;
};

static int sys_read_cpu(struct cpu_times *t)
{
    char buf[2048];
    if (sys_read_file("/proc/stat", buf, sizeof(buf)) < 0) return -1;
    char *p = buf;
    if (strncmp(p, "cpu ", 4) != 0) return -1;
    p += 4;
    unsigned long long v[10];
    memset(v, 0, sizeof(v));
    int n = 0;
    while (n < 10) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n') break;
        char *end = NULL;
        unsigned long long x = strtoull(p, &end, 10);
        if (!end || end == p) break;
        v[n++] = x;
        p = end;
    }
    if (n < 4) return -1;
    unsigned long long total = 0;
    for (int i = 0; i < n && i < 8; i++) total += v[i];
    t->total = total;
    t->idle = v[3] + (n > 4 ? v[4] : 0);
    return 0;
}

static int sys_fs_usage(const char *path, unsigned long long *total_kb,
                        unsigned long long *used_kb, unsigned long long *free_kb)
{
    struct statvfs st;
    if (statvfs(path, &st) != 0) return -1;
    unsigned long long fr = st.f_frsize ? (unsigned long long)st.f_frsize : (unsigned long long)st.f_bsize;
    if (fr == 0) return -1;
    unsigned long long total = (unsigned long long)st.f_blocks * fr / 1024;
    unsigned long long freeb = (unsigned long long)st.f_bfree * fr / 1024;
    unsigned long long avail = (unsigned long long)st.f_bavail * fr / 1024;
    *total_kb = total;
    *used_kb = total > freeb ? total - freeb : 0;
    *free_kb = avail;
    return 0;
}

static unsigned long long sys_dir_size(const char *path, int depth, unsigned long long *files)
{
    if (depth > 5) return 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    unsigned long long total = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[600];
        int n = snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) total += sys_dir_size(full, depth + 1, files);
        else if (S_ISREG(st.st_mode)) {
            total += (unsigned long long)st.st_size;
            if (files) (*files)++;
        }
    }
    closedir(d);
    return total;
}

static void jadd(size_t *off, const char *fmt, ...)
{
    if (*off >= sizeof(g_sys) - 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_sys + *off, sizeof(g_sys) - *off, fmt, ap);
    va_end(ap);
    if (n > 0) {
        *off += (size_t)n;
        if (*off >= sizeof(g_sys)) *off = sizeof(g_sys) - 1;
    }
}

/* Per-MTD used/free space: userdata uses statvfs (JFFS2 live); other partitions count
 * non-0xFF bytes once and cache the result (rootfs/nvrofs/imagefs/zloader/uboot are static). */
struct mtd_use_cache { unsigned int size_b; unsigned int used_b; int valid; };
static struct mtd_use_cache g_mtd_use[16];

static int sys_mtd_nonff(const char *dev, unsigned int size_b, unsigned int *used_b)
{
    int idx = -1;
    if (strncmp(dev, "mtd", 3) == 0) idx = atoi(dev + 3);
    if (idx >= 0 && idx < 16 && g_mtd_use[idx].valid && g_mtd_use[idx].size_b == size_b) {
        *used_b = g_mtd_use[idx].used_b;
        return 0;
    }
    char path[32];
    snprintf(path, sizeof(path), "/dev/%s", dev);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    unsigned char *buf = malloc(32768);
    if (!buf) { close(fd); return -1; }
    unsigned int used = 0, rem = size_b;
    while (rem > 0) {
        size_t want = rem > 32768 ? 32768 : rem;
        ssize_t n = read(fd, buf, want);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        for (ssize_t i = 0; i < n; i++) if (buf[i] != 0xFF) used++;
        rem -= (unsigned int)n;
    }
    close(fd);
    free(buf);
    if (rem != 0) return -1;
    if (idx >= 0 && idx < 16) {
        g_mtd_use[idx].size_b = size_b;
        g_mtd_use[idx].used_b = used;
        g_mtd_use[idx].valid = 1;
    }
    *used_b = used;
    return 0;
}

static int handle_api_system(int cfd, int head_only)
{
    char buf[8192];
    long long mem_total = 0, mem_free = 0, mem_buffers = 0, mem_cached = 0;
    long long swap_total = 0, swap_free = 0, mem_avail = 0;
    long long mem_shmem = 0, mem_slab = 0, mem_sreclaim = 0, mem_sunreclaim = 0;
    long long mem_kstack = 0, mem_pgtables = 0, mem_anon = 0;
    int has_avail = 0;
    if (sys_read_file("/proc/meminfo", buf, sizeof(buf)) > 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            char key[32];
            long long val = 0;
            if (sscanf(line, "%31[^:]: %lld", key, &val) != 2) continue;
            if (!strcmp(key, "MemTotal")) mem_total = val;
            else if (!strcmp(key, "MemFree")) mem_free = val;
            else if (!strcmp(key, "Buffers")) mem_buffers = val;
            else if (!strcmp(key, "Cached")) mem_cached = val;
            else if (!strcmp(key, "MemAvailable")) { mem_avail = val; has_avail = 1; }
            else if (!strcmp(key, "SwapTotal")) swap_total = val;
            else if (!strcmp(key, "SwapFree")) swap_free = val;
            else if (!strcmp(key, "Shmem")) mem_shmem = val;
            else if (!strcmp(key, "Slab")) mem_slab = val;
            else if (!strcmp(key, "SReclaimable")) mem_sreclaim = val;
            else if (!strcmp(key, "SUnreclaim")) mem_sunreclaim = val;
            else if (!strcmp(key, "KernelStack")) mem_kstack = val;
            else if (!strcmp(key, "PageTables")) mem_pgtables = val;
            else if (!strcmp(key, "AnonPages")) mem_anon = val;
        }
    }
    if (!has_avail) mem_avail = mem_free + mem_buffers + mem_cached;
    if (mem_avail > mem_total) mem_avail = mem_total;
    if (mem_avail < 0) mem_avail = 0;
    long long mem_used = mem_total > mem_avail ? mem_total - mem_avail : 0;

    double uptime = 0, l1 = 0, l5 = 0, l15 = 0;
    int running = 0, procs = 0;
    if (sys_read_file("/proc/uptime", buf, sizeof(buf)) > 0)
        sscanf(buf, "%lf", &uptime);
    if (sys_read_file("/proc/loadavg", buf, sizeof(buf)) > 0)
        sscanf(buf, "%lf %lf %lf %d/%d", &l1, &l5, &l15, &running, &procs);

    double cpu_pct = 0;
    static int cpu_have = 0;
    static unsigned long long cpu_total_prev = 0, cpu_idle_prev = 0;
    struct cpu_times now, prev;
    if (sys_read_cpu(&now) == 0) {
        if (cpu_have) {
            prev.total = cpu_total_prev;
            prev.idle = cpu_idle_prev;
        } else {
            usleep(120000);
            prev = now;
            if (sys_read_cpu(&now) != 0) now = prev;
        }
        unsigned long long dt = now.total - prev.total;
        unsigned long long di = now.idle - prev.idle;
        if (dt > 0) {
            if (di > dt) di = dt;
            cpu_pct = 100.0 * (double)(dt - di) / (double)dt;
            if (cpu_pct < 0) cpu_pct = 0;
            if (cpu_pct > 100) cpu_pct = 100;
        }
        cpu_total_prev = now.total;
        cpu_idle_prev = now.idle;
        cpu_have = 1;
    }

    unsigned long long ud_t = 0, ud_u = 0, ud_f = 0;
    if (sys_fs_usage("/mnt/userdata", &ud_t, &ud_u, &ud_f) != 0) { ud_t = ud_u = ud_f = 0; }
    double ud_pct = ud_t ? (double)ud_u * 100.0 / (double)ud_t : 0;
    /* 老内核 tmpfs 的 statfs 返回 0 块，改为统计 /tmp 下普通文件占用（含插件暂存） */
    unsigned long long tmp_files = 0;
    unsigned long long tmp_used = sys_dir_size("/tmp", 0, &tmp_files) / 1024;

    size_t o = 0;
    g_sys[0] = 0;
    jadd(&o, "{\"ok\":true,\"uptime\":%.1f,\"load\":[%.2f,%.2f,%.2f],\"running\":%d,\"procs\":%d,\"cpu_pct\":%.1f,",
         uptime, l1, l5, l15, running, procs, cpu_pct);
    jadd(&o, "\"mem\":{\"total_kb\":%lld,\"free_kb\":%lld,\"buffers_kb\":%lld,\"cached_kb\":%lld,\"avail_kb\":%lld,\"used_kb\":%lld,\"swap_total_kb\":%lld,\"swap_free_kb\":%lld,"
             "\"shmem_kb\":%lld,\"slab_kb\":%lld,\"sreclaim_kb\":%lld,\"sunreclaim_kb\":%lld,\"kernel_stack_kb\":%lld,\"page_tables_kb\":%lld,\"anon_kb\":%lld},",
         mem_total, mem_free, mem_buffers, mem_cached, mem_avail, mem_used, swap_total, swap_free,
         mem_shmem, mem_slab, mem_sreclaim, mem_sunreclaim, mem_kstack, mem_pgtables, mem_anon);
    jadd(&o, "\"storage\":{\"userdata\":{\"total_kb\":%llu,\"used_kb\":%llu,\"free_kb\":%llu,\"use_pct\":%.1f},\"tmp\":{\"used_kb\":%llu,\"files\":%llu}},",
         ud_t, ud_u, ud_f, ud_pct, tmp_used, tmp_files);
    jadd(&o, "\"mtd\":[");
    if (sys_read_file("/proc/mtd", buf, sizeof(buf)) > 0) {
        char *save = NULL;
        int first = 1;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            if (strncmp(line, "mtd", 3) != 0) continue;
            char dev[32] = "", name[64] = "";
            unsigned long long sz = 0, er = 0;
            if (sscanf(line, "%31[^:]: %llx %llx \"%63[^\"]\"", dev, &sz, &er, name) != 4) continue;
            const char *mount = "";
            int rw = 0;
            if (!strcmp(name, "nvrofs")) mount = "/mnt/nvrofs";
            else if (!strcmp(name, "imagefs")) mount = "/mnt/imagefs";
            else if (!strcmp(name, "rootfs")) mount = "/";
            else if (!strcmp(name, "userdata")) { mount = "/mnt/userdata"; rw = 1; }
            unsigned long long used_kb = 0, free_kb = 0;
            double use_pct = 0;
            int have_usage = 0;
            if (rw && ud_t) {
                used_kb = ud_u;
                free_kb = ud_f;
                use_pct = ud_pct;
                have_usage = 1;
            } else if (sz > 0 && sz <= 0xFFFFFFFFu) {
                unsigned int used_b = 0;
                if (sys_mtd_nonff(dev, (unsigned int)sz, &used_b) == 0) {
                    used_kb = (used_b + 512u) / 1024u;
                    free_kb = (sz > used_b ? sz - used_b : 0) / 1024u;
                    use_pct = 100.0 * (double)used_b / (double)sz;
                    have_usage = 1;
                }
            }
            unsigned long long blocks = (er > 0 && sz >= er) ? sz / er : 0;
            jadd(&o, "%s{\"dev\":\"%s\",\"name\":\"%s\",\"size_kb\":%llu,\"blocks\":%llu,\"mount\":\"%s\",\"rw\":%s",
                 first ? "" : ",", dev, name, sz / 1024, blocks, mount, rw ? "true" : "false");
            if (have_usage)
                jadd(&o, ",\"used_kb\":%llu,\"free_kb\":%llu,\"use_pct\":%.1f", used_kb, free_kb, use_pct);
            jadd(&o, "}");
            first = 0;
        }
    }
    jadd(&o, "]}");
    return http_json(cfd, 200, g_sys, head_only);
}

/* Generic UI extension script: root panel.js of a staged plugin package.
 * The panel learns about it from the plugin file list and loads it without
 * any plugin-specific knowledge. */
#define PANEL_JS_MAX 65536
static int handle_api_panel(int cfd, const char *path, int head_only)
{
    const char *f = path + strlen("/api/panel/");
    size_t flen = strlen(f);
    if (flen <= 3 || strcmp(f + flen - 3, ".js") != 0)
        return http_text(cfd, 404, "Not Found\n", head_only);
    size_t idlen = flen - 3;
    char id[32];
    if (idlen == 0 || idlen >= sizeof(id))
        return http_text(cfd, 404, "Not Found\n", head_only);
    memcpy(id, f, idlen);
    id[idlen] = 0;
    if (!valid_id(id))
        return http_text(cfd, 404, "Not Found\n", head_only);
    char full[128];
    if (snprintf(full, sizeof(full), "/tmp/plugins/%s/panel.js", id) >= (int)sizeof(full))
        return http_text(cfd, 404, "Not Found\n", head_only);
    int fd = open(full, O_RDONLY);
    if (fd < 0)
        return http_text(cfd, 404, "Not Found\n", head_only);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > PANEL_JS_MAX) {
        close(fd);
        return http_text(cfd, 404, "Not Found\n", head_only);
    }
    size_t len = (size_t)st.st_size;
    char *buf = len ? malloc(len) : NULL;
    if (len && !buf) {
        close(fd);
        return http_text(cfd, 500, "Out of memory\n", head_only);
    }
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, buf + got, len - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != len) {
        free(buf);
        return http_text(cfd, 500, "Read error\n", head_only);
    }
    int rc = http_send(cfd, 200, "application/javascript; charset=utf-8", buf ? buf : "", len, head_only);
    free(buf);
    return rc;
}

static int handle_api_get(int cfd, const char *path, const char *query, int head_only)
{
    char id[64];
    if (!strncmp(path, "/api/panel/", 11)) {
        return handle_api_panel(cfd, path, head_only);
    }
    if (!strcmp(path, "/api/health")) {
        return http_json(cfd, 200, "{\"ok\":true,\"service\":\"webd\"}", head_only);
    }
    if (!strcmp(path, "/api/system")) {
        return handle_api_system(cfd, head_only);
    }
    if (!strcmp(path, "/api/list")) {
        if (ctl_cmd("LIST", g_ctl, sizeof(g_ctl)) != 0)
            return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", head_only);
        return http_json(cfd, 200, g_ctl, head_only);
    }
    if (!strcmp(path, "/api/status") || !strcmp(path, "/api/info")) {
        if (!get_param(query, "id", id, sizeof(id)) || !valid_id(id))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
        char cmd[128];
        snprintf(cmd, sizeof(cmd), "STATUS %s", id);
        if (ctl_cmd(cmd, g_ctl, sizeof(g_ctl)) != 0)
            return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", head_only);
        return http_json(cfd, 200, g_ctl, head_only);
    }
    if (!strcmp(path, "/api/config")) {
        if (!get_param(query, "id", id, sizeof(id)) || !valid_id(id))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
        char cmd[128];
        snprintf(cmd, sizeof(cmd), "GETCFG %s", id);
        if (ctl_cmd(cmd, g_ctl, sizeof(g_ctl)) != 0)
            return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", head_only);
        return http_json(cfd, 200, g_ctl, head_only);
    }
    if (!strcmp(path, "/api/files/usage")) {
        return handle_api_files_usage(cfd, query, head_only);
    }
    if (!strcmp(path, "/api/files/size")) {
        return handle_api_files_size(cfd, query, head_only);
    }
    if (!strcmp(path, "/api/files")) {
        return handle_api_files_list(cfd, query, head_only);
    }
    if (!strcmp(path, "/api/file")) {
        return handle_api_file_download(cfd, query, head_only);
    }
    if (!strcmp(path, "/api/log")) {
        if (!get_param(query, "id", id, sizeof(id)) || !valid_id(id))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
        int bytes = 4096;
        char bs[32];
        if (get_param(query, "bytes", bs, sizeof(bs)) && bs[0]) {
            char *end = NULL;
            long v = strtol(bs, &end, 10);
            if (!end || *end || v <= 0 || v > 8192)
                return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid bytes\"}", head_only);
            bytes = (int)v;
        }
        char cmd[160];
        snprintf(cmd, sizeof(cmd), "LOG %s %d", id, bytes);
        if (ctl_cmd(cmd, g_ctl, sizeof(g_ctl)) != 0)
            return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", head_only);
        return http_json(cfd, 200, g_ctl, head_only);
    }
    return http_json(cfd, 404, "{\"ok\":false,\"error\":\"unknown api\"}", head_only);
}

static int handle_api_action(int cfd, int head_only)
{
    char action[32], id[64], cmd[160];
    if (!get_param(g_body, "action", action, sizeof(action)) || !valid_id(action))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid action\"}", head_only);
    if (!strcasecmp(action, "scan") || !strcasecmp(action, "update") ||
        (!strcasecmp(action, "reload") && !get_param(g_body, "id", id, sizeof(id)))) {
        snprintf(cmd, sizeof(cmd), "SCAN");
    } else {
        if (strcasecmp(action, "start") && strcasecmp(action, "stop") &&
            strcasecmp(action, "restart") && strcasecmp(action, "reload") &&
            strcasecmp(action, "enable") && strcasecmp(action, "disable") &&
            strcasecmp(action, "uninstall") && strcasecmp(action, "remove"))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"unknown action\"}", head_only);
        if (!get_param(g_body, "id", id, sizeof(id)) || !valid_id(id))
            return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
        snprintf(cmd, sizeof(cmd), "%s %s", action, id);
    }
    if (ctl_cmd(cmd, g_ctl, sizeof(g_ctl)) != 0)
        return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", head_only);
    return http_json(cfd, 200, g_ctl, head_only);
}

static int write_all_fd(int fd, const void *buf, size_t len)
{
    const char *p = (const char *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

/* Stream raw plugin config text (<= 8 KiB) then ask plugin-mgr to save it. */
static int handle_api_config_set(int cfd, size_t content_len, const char *pre, size_t prelen, const char *query)
{
    char id[64];
    if (!get_param(query, "id", id, sizeof(id)) || !valid_id(id))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", 0);
    if (content_len > CFG_WEB_MAX)
        return http_json(cfd, 413, "{\"ok\":false,\"error\":\"config must be <= 8192 bytes\"}", 0);
    mkdir(PKG_LOCAL_DIR, 0755);
    int ofd = open(PKG_CFG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ofd < 0)
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot create config temp file\"}", 0);
    size_t written = 0;
    int err = 0;
    size_t take = prelen > content_len ? content_len : prelen;
    if (take && write_all_fd(ofd, pre, take) != 0) err = 1;
    written = take;
    char buf[4096];
    while (!err && written < content_len) {
        size_t want = content_len - written;
        if (want > sizeof(buf)) want = sizeof(buf);
        ssize_t n = recv(cfd, buf, want, 0);
        if (n < 0) { if (errno == EINTR) continue; err = 1; break; }
        if (n == 0) { err = 1; break; }
        if (write_all_fd(ofd, buf, (size_t)n) != 0) { err = 1; break; }
        written += (size_t)n;
    }
    if (close(ofd) != 0) err = 1;
    if (err) {
        unlink(PKG_CFG_TMP);
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"config upload interrupted\"}", 0);
    }
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "SETCFG %s", id);
    int rc = ctl_cmd_timeout(cmd, g_ctl, sizeof(g_ctl), 5);
    unlink(PKG_CFG_TMP);
    if (rc != 0)
        return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", 0);
    if (strstr(g_ctl, "\"ok\":true"))
        return http_json(cfd, 200, g_ctl, 0);
    return http_json(cfd, 400, g_ctl, 0);
}

/* Stream a raw .xil upload to userdata then ask plugin-mgr to validate + install it. */
static int handle_api_upload(int cfd, size_t content_len, const char *pre, size_t prelen)
{
    if (content_len < 128 || content_len > MAX_UPLOAD)
        return http_json(cfd, 413, "{\"ok\":false,\"error\":\"package must be 128 bytes..2 MiB\"}", 0);
    mkdir(PKG_LOCAL_DIR, 0755); /* ignore EEXIST */
    int ofd = open(PKG_UPLOAD_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (ofd < 0)
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"cannot create upload file\"}", 0);
    size_t written = 0;
    int err = 0;
    size_t take = prelen > content_len ? content_len : prelen;
    if (take && write_all_fd(ofd, pre, take) != 0) err = 1;
    written = take;
    char buf[8192];
    while (!err && written < content_len) {
        size_t want = content_len - written;
        if (want > sizeof(buf)) want = sizeof(buf);
        ssize_t n = recv(cfd, buf, want, 0);
        if (n < 0) { if (errno == EINTR) continue; err = 1; break; }
        if (n == 0) { err = 1; break; }
        if (write_all_fd(ofd, buf, (size_t)n) != 0) { err = 1; break; }
        written += (size_t)n;
    }
    if (close(ofd) != 0) err = 1;
    if (err) {
        unlink(PKG_UPLOAD_TMP);
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"upload interrupted or write failed\"}", 0);
    }
    int mfd = open(PKG_UPLOAD_TMP, O_RDONLY);
    char magic[8];
    ssize_t mn = mfd >= 0 ? read(mfd, magic, 8) : -1;
    if (mfd >= 0) close(mfd);
    if (mn != 8 || memcmp(magic, PKG_MAGIC, 8) != 0) {
        unlink(PKG_UPLOAD_TMP);
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"not an XIL1869Y .xil package for R1869Y\"}", 0);
    }
    if (ctl_cmd_timeout("INSTALL", g_ctl, sizeof(g_ctl), 15) != 0) {
        unlink(PKG_UPLOAD_TMP);
        return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin-mgr unavailable\"}", 0);
    }
    if (strstr(g_ctl, "\"ok\":true"))
        return http_json(cfd, 200, g_ctl, 0);
    unlink(PKG_UPLOAD_TMP);
    return http_json(cfd, 400, g_ctl, 0);
}

/* ------------------------------------------------------------------ */
/* Generic plugin UI/API reverse proxy                                 */
/* Plugin <id> may run an HTTP server on /tmp/run/plugin-<id>.sock     */
/* (e.g. its own settings page + scan API).  The panel itself has no   */
/* plugin-specific knowledge: it loads <id>'s ui.html via this proxy   */
/* and proxies /api/plugin/<id>/... to the same socket.                */
/* ------------------------------------------------------------------ */
static int handle_api_plugin_proxy(int cfd, const char *path, const char *method,
                                   const char *query, const char *body, size_t bodylen,
                                   int head_only)
{
    const char *p = path + strlen("/api/plugin/");
    const char *slash = strchr(p, '/');
    size_t idlen = slash ? (size_t)(slash - p) : strlen(p);
    char id[32];
    if (idlen == 0 || idlen >= sizeof(id))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
    memcpy(id, p, idlen);
    id[idlen] = 0;
    if (!valid_id(id))
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"invalid plugin id\"}", head_only);
    const char *rest = slash ? slash : "/";
    char sockpath[128];
    snprintf(sockpath, sizeof(sockpath), "/tmp/run/plugin-%s.sock", id);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0)
        return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin UI unavailable\"}", head_only);
    struct timeval tv;
    tv.tv_sec = 4;
    tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sockpath);
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(s);
        return http_json(cfd, 503, "{\"ok\":false,\"error\":\"plugin UI service not running\"}", head_only);
    }
    char hdr[1800];
    int hn = snprintf(hdr, sizeof(hdr),
                      "%s %s%s%s HTTP/1.1\r\nHost: plugin-%s\r\nConnection: close\r\n"
                      "Content-Length: %zu\r\n\r\n",
                      method, rest, query[0] ? "?" : "", query, id, bodylen);
    if (hn < 0 || (size_t)hn >= sizeof(hdr)) {
        close(s);
        return http_json(cfd, 400, "{\"ok\":false,\"error\":\"plugin request too large\"}", head_only);
    }
    int bad = send_all(s, hdr, (size_t)hn) != 0;
    if (!bad && bodylen && send_all(s, body, bodylen) != 0) bad = 1;
    if (bad) {
        close(s);
        return http_json(cfd, 502, "{\"ok\":false,\"error\":\"plugin UI write failed\"}", head_only);
    }
    size_t cap = 8192, len = 0;
    char *resp = malloc(cap);
    if (!resp) {
        close(s);
        return http_json(cfd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
    }
    char buf[4096];
    while (len < 262144) {
        ssize_t n = recv(s, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        if (len + (size_t)n + 1 > cap) {
            size_t nc = cap;
            while (nc < len + (size_t)n + 1) nc *= 2;
            if (nc > 262144 + 4096) nc = 262144 + 4096;
            char *np = realloc(resp, nc);
            if (!np) break;
            resp = np;
            cap = nc;
        }
        memcpy(resp + len, buf, (size_t)n);
        len += (size_t)n;
    }
    close(s);
    if (!len) {
        free(resp);
        return http_json(cfd, 502, "{\"ok\":false,\"error\":\"plugin UI empty response\"}", head_only);
    }
    int rc = send_all(cfd, resp, len);
    free(resp);
    return rc;
}

static int handle_client(int cfd)
{
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));

    size_t total = 0;
    char *hend = NULL;
    while (total < MAX_REQ) {
        ssize_t n = recv(cfd, g_req + total, MAX_REQ - total, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) break;
        total += (size_t)n;
        g_req[total] = 0;
        hend = strstr(g_req, "\r\n\r\n");
        if (hend) break;
    }
    if (!hend) return http_text(cfd, 400, "Bad Request\n", 0);

    size_t hlen = (size_t)(hend - g_req) + 4;
    memcpy(g_hdrs, g_req, hlen);
    g_hdrs[hlen] = 0;

    /* request line */
    char *eol = strstr(g_hdrs, "\r\n");
    if (!eol) return http_text(cfd, 400, "Bad Request\n", 0);
    *eol = 0;
    char *sp1 = strchr(g_hdrs, ' ');
    if (!sp1) return http_text(cfd, 400, "Bad Request\n", 0);
    *sp1 = 0;
    char *target = sp1 + 1;
    char *sp2 = strchr(target, ' ');
    if (sp2) *sp2 = 0;
    const char *method = g_hdrs;
    if (strcmp(method, "GET") && strcmp(method, "HEAD") && strcmp(method, "POST"))
        return http_text(cfd, 405, "Method Not Allowed\n", 0);
    int head_only = !strcmp(method, "HEAD");
    int is_post = !strcmp(method, "POST");

    /* split path/query and percent-decode (before any body handling) */
    char *q = strchr(target, '?');
    if (q) { *q = 0; snprintf(g_query, sizeof(g_query), "%s", q + 1); }
    else g_query[0] = 0;
    char rawpath[MAX_PATH + 1];
    snprintf(rawpath, sizeof(rawpath), "%s", target);
    url_decode(rawpath, g_path, sizeof(g_path), 0);
    if (!g_path[0] || g_path[0] != '/' || strstr(g_path, "..") || strchr(g_path, '\\'))
        return http_text(cfd, 400, "Bad Request\n", head_only);
    for (const unsigned char *c = (const unsigned char *)g_path; *c; c++)
        if (*c < 0x20 || *c == 0x7f) return http_text(cfd, 400, "Bad Request\n", head_only);

    /* headers: Content-Length */
    size_t content_len = 0;
    char *p = eol + 1;
    while (p < g_hdrs + hlen) {
        char *nl = strstr(p, "\r\n");
        if (!nl) break;
        if (nl == p) break;
        *nl = 0;
        if (!strncasecmp(p, "Content-Length:", 15)) {
            char *v = p + 15;
            while (*v == ' ' || *v == '\t') v++;
            char *end = NULL;
            long long cl = strtoll(v, &end, 10);
            if (cl < 0 || cl > (long long)MAX_UPLOAD)
                return http_text(cfd, 413, "Payload Too Large\n", head_only);
            content_len = (size_t)cl;
        }
        p = nl + 2;
    }

    size_t body_got = total - hlen;
    if (body_got > content_len) body_got = content_len;

    if (is_post && !strcmp(g_path, "/api/upload"))
        return handle_api_upload(cfd, content_len, g_req + hlen, body_got);
    if (is_post && !strcmp(g_path, "/api/config"))
        return handle_api_config_set(cfd, content_len, g_req + hlen, body_got, g_query);
    if (is_post && !strcmp(g_path, "/api/file"))
        return handle_api_file_write(cfd, content_len, g_req + hlen, body_got, g_query);

    if (content_len > MAX_BODY) return http_text(cfd, 413, "Payload Too Large\n", head_only);
    if (content_len > 0) {
        memcpy(g_body, g_req + hlen, body_got);
        while (body_got < content_len) {
            ssize_t n = recv(cfd, g_body + body_got, content_len - body_got, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                return http_text(cfd, 400, "Bad Request\n", head_only);
            }
            if (n == 0) break;
            body_got += (size_t)n;
        }
        if (body_got != content_len) return http_text(cfd, 400, "Bad Request\n", head_only);
    }
    g_body[body_got] = 0;

    if (!strncmp(g_path, "/api/plugin/", 12))
        return handle_api_plugin_proxy(cfd, g_path, method, g_query, g_body, content_len, head_only);

    if (is_post) {
        if (!strcmp(g_path, "/api/files/op")) return handle_api_file_op(cfd, head_only);
        if (!strcmp(g_path, "/api/action")) return handle_api_action(cfd, head_only);
        return http_json(cfd, 404, "{\"ok\":false,\"error\":\"unknown api\"}", head_only);
    }
    if (!strncmp(g_path, "/api/", 5)) return handle_api_get(cfd, g_path, g_query, head_only);
    if (!strcmp(g_path, "/")) snprintf(g_path, sizeof(g_path), "/index.html");
    return serve_file(cfd, g_path, head_only);
}

int main(int argc, char **argv)
{
    int port = 80;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "-p") || !strcmp(argv[i], "--port")) {
            int v = atoi(argv[i + 1]);
            if (v > 0 && v <= 65535) port = v;
            i++;
        }
    }
    signal(SIGPIPE, SIG_IGN);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons((uint16_t)port);
    if (bind(sfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        fprintf(stderr, "webd: bind port %d failed: %s\n", port, strerror(errno));
        close(sfd);
        return 1;
    }
    if (listen(sfd, 16) != 0) {
        fprintf(stderr, "webd: listen failed: %s\n", strerror(errno));
        close(sfd);
        return 1;
    }
    fprintf(stderr, "webd: listening on 0.0.0.0:%d (root=%s fallback=%s ctl=%s)\n",
            port, WEB_PRIMARY, WEB_FALLBACK, CTL_SOCK);
    fflush(stderr);

    for (;;) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            fprintf(stderr, "webd: accept failed: %s\n", strerror(errno));
            usleep(100 * 1000);
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }
    return 0;
}
