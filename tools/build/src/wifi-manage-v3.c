/* wifi-manage: USB WIFI.TXT config reader + WiFi STA supervisor for r1869y
 *
 * Reads WIFI.TXT from the FAT filesystem image exposed on the USB mass-storage
 * LUN, validates it, persists valid configs to userdata and keeps
 * wpa_supplicant + udhcpc running on the STA interface.
 *
 * Modes:
 *   wifi-manage                 supervisor loop (default)
 *   wifi-manage --check <img>   parse WIFI.TXT in <img>, print result, exit 0/1
 *   wifi-manage --print-conf <img>  print generated wpa_supplicant.conf
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* paths (overridable via env for testing on the vendor system)        */
/* ------------------------------------------------------------------ */
static const char *P_CFG = "/tmp/plugins/wifi/wifi.cfg";
static const char *P_WPACONF = "/tmp/wifi/wpa_supplicant.conf";
static const char *P_IFACE = "wlan0-vxd";
static const char *P_WIFI_DEV = "/dev/wifi_device";
static const char *P_LOG = "/tmp/log/wifi-manage.log";
static const char *P_WPA = "/bin/wpa_supplicant";
static const char *P_UDHCPC = "/sbin/udhcpc";
static const char *P_UDHCPC_SH = "/etc/udhcpc.sh";
static const char *P_IFCONFIG = "/sbin/ifconfig";
static const char *P_ROUTE = "/sbin/route";
static const char *P_WPALOG = "/tmp/log/wpa.log";
static const char *P_DHCLOG = "/tmp/log/udhcpc.log";
static const char *P_RUN = "/tmp/run";
static long POLL_MS = 1500;
static int P_WPA_ARGS_EXTRA = 0; /* reserved */

static volatile sig_atomic_t stop_flag = 0;
static void on_stop(int s) { (void)s; stop_flag = 1; }

static void wlog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 3) n = sizeof(buf) - 3;
    buf[n++] = '\n';
    int fd = open(P_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)!write(fd, buf, (size_t)n);
        close(fd);
    }
}

static long long now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    return (long long)time(NULL) * 1000;
}

static void sleep_ms(long ms)
{
    struct timespec ts;
    if (ms <= 0) return;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (!stop_flag && nanosleep(&ts, &ts) < 0 && errno == EINTR) { }
}

static void mkdir_p(const char *path)
{
    char tmp[256];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void mkdir_parent(const char *file)
{
    char tmp[256];
    size_t len = strlen(file);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, file, len + 1);
    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) return;
    *slash = 0;
    mkdir_p(tmp);
}

static ssize_t read_file(const char *path, unsigned char *buf, size_t max, size_t *outlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    for (;;) {
        if (got >= max) break;
        ssize_t r = read(fd, buf + got, max - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    *outlen = got;
    return (ssize_t)got;
}

static int write_atomic(const char *path, const void *data, size_t len, mode_t mode)
{
    char tmp[280];
    mkdir_parent(path);
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    const unsigned char *p = data;
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, p + done, len - done);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        done += (size_t)w;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* FAT12/16/32 read-only single-file reader                           */
/* ------------------------------------------------------------------ */
static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static int pread_full(int fd, void *buf, size_t n, long long off)
{
    unsigned char *p = buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(fd, p + got, n - got, (off_t)(off + (long long)got));
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

struct fatfs {
    int fd;
    long long part_off;   /* byte offset of volume */
    unsigned bps, spc, nfats, rootent, fatsz, total;
    unsigned rootclus;
    int type;             /* 12, 16, 32 */
    long long first_fat, root_start, data_start;
    unsigned clusters;
};

static int fat_next(struct fatfs *fs, unsigned cluster, unsigned *next)
{
    if (fs->type == 12) {
        long long off = fs->part_off + (long long)fs->first_fat * fs->bps + cluster + cluster / 2;
        unsigned char b[2];
        if (pread_full(fs->fd, b, 2, off) < 0) return -1;
        unsigned v = rd16(b);
        v = (cluster & 1) ? (v >> 4) : (v & 0xFFF);
        if (v >= 0xFF8) { *next = 0xFFFFFFFFu; return 0; }
        *next = v;
        return 0;
    } else if (fs->type == 16) {
        long long off = fs->part_off + (long long)fs->first_fat * fs->bps + (long long)cluster * 2;
        unsigned char b[2];
        if (pread_full(fs->fd, b, 2, off) < 0) return -1;
        unsigned v = rd16(b);
        if (v >= 0xFFF8) { *next = 0xFFFFFFFFu; return 0; }
        *next = v;
        return 0;
    } else {
        long long off = fs->part_off + (long long)fs->first_fat * fs->bps + (long long)cluster * 4;
        unsigned char b[4];
        if (pread_full(fs->fd, b, 4, off) < 0) return -1;
        unsigned v = rd32(b) & 0x0FFFFFFFu;
        if (v >= 0x0FFFFFF8u) { *next = 0xFFFFFFFFu; return 0; }
        *next = v;
        return 0;
    }
}

static int bpb_parse(const unsigned char *b, struct fatfs *fs, long long part_off)
{
    if (b[0] != 0xEB && b[0] != 0xE9) return -1;
    unsigned bps = rd16(b + 11);
    unsigned spc = b[13];
    unsigned res = rd16(b + 14);
    unsigned nf = b[16];
    unsigned rootent = rd16(b + 17);
    unsigned tot = rd16(b + 19);
    if (tot == 0) tot = rd32(b + 32);
    unsigned fatsz = rd16(b + 22);
    if (fatsz == 0) fatsz = rd32(b + 36);
    if (bps != 512) return -1;
    if (spc == 0 || (spc & (spc - 1)) != 0 || spc > 128) return -1;
    if (nf < 1 || nf > 2) return -1;
    if (res == 0 || tot == 0 || fatsz == 0) return -1;
    unsigned rootdirsecs = (rootent * 32 + bps - 1) / bps;
    long long root_start = res + (long long)nf * fatsz;
    long long data_start = root_start + rootdirsecs;
    if (data_start >= tot) return -1;
    unsigned clusters = (unsigned)((tot - data_start) / spc);
    if (clusters == 0) return -1;
    int type;
    if (clusters < 4085) type = 12;
    else if (clusters < 65525) type = 16;
    else type = 32;
    if (type == 32 && rootent != 0) return -1;
    if (type != 32 && rootent == 0) return -1;
    memset(fs, 0, sizeof(*fs));
    fs->part_off = part_off;
    fs->bps = bps; fs->spc = spc; fs->nfats = nf; fs->rootent = rootent;
    fs->fatsz = fatsz; fs->total = tot; fs->rootclus = rd32(b + 44);
    fs->type = type; fs->first_fat = res; fs->root_start = root_start;
    fs->data_start = data_start; fs->clusters = clusters;
    return 0;
}

/* return codes: 0 ok, -1 I/O, -2 not FAT, -3 unsupported, -4 not found,
 * -5 malformed/truncated, -6 file too big */
static int fat_read_file(const char *img, const char *name11,
                         unsigned char *out, size_t maxout, size_t *outlen)
{
    struct fatfs fs;
    memset(&fs, 0, sizeof(fs));
    int fd = open(img, O_RDONLY);
    if (fd < 0) return -1;
    fs.fd = fd;
    unsigned char sec[512];
    if (pread_full(fd, sec, 512, 0) < 0) { close(fd); return -1; }
    if (sec[510] != 0x55 || sec[511] != 0xAA) { close(fd); return -2; }

    if (bpb_parse(sec, &fs, 0) != 0) {
        /* maybe MBR: look for a FAT partition */
        int found = 0;
        for (int i = 0; i < 4; i++) {
            const unsigned char *e = sec + 446 + i * 16;
            unsigned ptype = e[4];
            unsigned lba = rd32(e + 8);
            unsigned psize = rd32(e + 12);
            if (lba == 0 || psize == 0) continue;
            if (ptype == 0x01 || ptype == 0x04 || ptype == 0x06 ||
                ptype == 0x0B || ptype == 0x0C || ptype == 0x0E) {
                unsigned char vbr[512];
                if (pread_full(fd, vbr, 512, (long long)lba * 512) < 0) continue;
                if (vbr[510] != 0x55 || vbr[511] != 0xAA) continue;
                if (bpb_parse(vbr, &fs, 0) != 0) continue;
                fs.fd = fd;
                fs.part_off = (long long)lba * 512;
                found = 1;
                break;
            }
        }
        if (!found) { close(fd); return -3; }
    }
    fs.fd = fd;

    /* locate directory entry */
    unsigned char dirbuf[32768];
    size_t dirlen = 0;
    if (fs.type != 32) {
        dirlen = (size_t)fs.rootent * 32;
        if (dirlen > sizeof(dirbuf)) { close(fd); return -3; }
        long long off = fs.part_off + fs.root_start * fs.bps;
        if (pread_full(fd, dirbuf, dirlen, off) < 0) { close(fd); return -1; }
    } else {
        unsigned cl = fs.rootclus;
        while (cl >= 2 && dirlen + fs.spc * fs.bps <= sizeof(dirbuf)) {
            long long off = fs.part_off + (fs.data_start + (long long)(cl - 2) * fs.spc) * fs.bps;
            if (pread_full(fd, dirbuf + dirlen, fs.spc * fs.bps, off) < 0) { close(fd); return -1; }
            dirlen += fs.spc * fs.bps;
            unsigned n;
            if (fat_next(&fs, cl, &n) < 0) { close(fd); return -5; }
            if (n == 0xFFFFFFFFu) break;
            cl = n;
        }
    }

    unsigned char *ent = NULL;
    for (size_t i = 0; i + 32 <= dirlen; i += 32) {
        unsigned char *e = dirbuf + i;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) continue;
        unsigned attr = e[11];
        if (attr == 0x0F) continue;          /* LFN entry */
        if (attr & 0x08) continue;           /* volume label */
        if (attr & 0x10) continue;           /* directory */
        int match = 1;
        for (int k = 0; k < 11; k++) {
            if (toupper(e[k]) != toupper((unsigned char)name11[k])) { match = 0; break; }
        }
        if (match) { ent = e; break; }
    }
    if (!ent) { close(fd); return -4; }

    unsigned size = rd32(ent + 28);
    unsigned cl = rd16(ent + 26);
    if (fs.type == 32) cl |= rd32(ent + 20) << 16;
    if (size > maxout) { close(fd); return -6; }
    if (size == 0) { *outlen = 0; close(fd); return 0; }

    size_t got = 0;
    unsigned clbytes = fs.spc * fs.bps;
    int guard = 0;
    while (got < size) {
        if (cl < 2 || cl >= fs.clusters + 2) { close(fd); return -5; }
        long long off = fs.part_off + (fs.data_start + (long long)(cl - 2) * fs.spc) * fs.bps;
        size_t chunk = size - got;
        if (chunk > clbytes) chunk = clbytes;
        if (pread_full(fd, out + got, chunk, off) < 0) { close(fd); return -1; }
        got += chunk;
        if (got < size) {
            unsigned n;
            if (fat_next(&fs, cl, &n) < 0) { close(fd); return -5; }
            if (n == 0xFFFFFFFFu) { close(fd); return -5; }
            cl = n;
        }
        if (++guard > 100000) { close(fd); return -5; }
    }
    *outlen = got;
    close(fd);
    return 0;
}

/* ------------------------------------------------------------------ */
/* WIFI.TXT parser                                                    */
/* ------------------------------------------------------------------ */
struct wifi_cfg {
    char ssid[80];
    int ssid_len;
    char psk[96];
    int psk_len;
    int psk_hex;
    int hidden;
    char key_mgmt[40];
};

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* returns 1 = valid configured, 0 = valid but unconfigured (no ssid),
 * -1 = invalid (err filled) */
static int parse_cfg(const unsigned char *data, size_t len, struct wifi_cfg *cfg,
                     char *err, size_t errsz)
{
    memset(cfg, 0, sizeof(*cfg));
    char text[3072];
    size_t tlen = 0;
    const unsigned char *p = data;
    size_t n = len;
    if (errsz) err[0] = 0;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }
    int utf16 = 0, be = 0;
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { utf16 = 1; be = 0; p += 2; n -= 2; }
    else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { utf16 = 1; be = 1; p += 2; n -= 2; }
    if (utf16) {
        for (size_t i = 0; i + 1 < n; i += 2) {
            unsigned c = be ? (((unsigned)p[i] << 8) | p[i + 1]) : ((unsigned)p[i] | ((unsigned)p[i + 1] << 8));
            if (c == 0) break;
            if (c == '\r' || c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7F)) {
                if (tlen + 1 >= sizeof(text)) break;
                text[tlen++] = (char)c;
            } else {
                snprintf(err, errsz, "non-ASCII character in UTF-16 file");
                return -1;
            }
        }
    } else {
        if (n >= sizeof(text)) n = sizeof(text) - 1;
        for (size_t i = 0; i < n; i++) {
            if (p[i] == 0) break;
            text[tlen++] = (char)p[i];
        }
    }
    text[tlen] = 0;

    int has_ssid = 0, has_km = 0;
    int have_psk = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' ' || line[ll - 1] == '\t')) line[--ll] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == 0 || *s == '#' || *s == ';') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = s;
        size_t kl = strlen(key);
        while (kl > 0 && (key[kl - 1] == ' ' || key[kl - 1] == '\t')) key[--kl] = 0;
        char klow[40];
        if (kl >= sizeof(klow)) continue;
        for (size_t i = 0; i <= kl; i++) klow[i] = (char)tolower((unsigned char)key[i]);
        char *val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        size_t vl = strlen(val);
        if (vl >= 2 && val[0] == '"' && val[vl - 1] == '"') {
            val[vl - 1] = 0;
            val++;
            vl -= 2;
        }
        if (strcmp(klow, "ssid") == 0) {
            if (vl == 0) { cfg->ssid_len = 0; has_ssid = 0; continue; }
            if (vl > 32) { snprintf(err, errsz, "ssid must be 1..32 bytes"); return -1; }
            for (size_t i = 0; i < vl; i++) {
                unsigned char c = (unsigned char)val[i];
                if (c < 0x20 || c == 0x7F) { snprintf(err, errsz, "ssid has control character"); return -1; }
            }
            memcpy(cfg->ssid, val, vl);
            cfg->ssid_len = (int)vl;
            has_ssid = 1;
        } else if (strcmp(klow, "password") == 0 || strcmp(klow, "psk") == 0) {
            if (vl >= sizeof(cfg->psk)) { snprintf(err, errsz, "password too long"); return -1; }
            memcpy(cfg->psk, val, vl);
            cfg->psk_len = (int)vl;
            have_psk = 1;
        } else if (strcmp(klow, "hidden") == 0) {
            if (vl == 0 || strcmp(val, "0") == 0 || strcasecmp(val, "no") == 0 ||
                strcasecmp(val, "false") == 0 || strcasecmp(val, "off") == 0)
                cfg->hidden = 0;
            else if (strcmp(val, "1") == 0 || strcasecmp(val, "yes") == 0 ||
                     strcasecmp(val, "true") == 0 || strcasecmp(val, "on") == 0)
                cfg->hidden = 1;
            else { snprintf(err, errsz, "hidden must be 0 or 1"); return -1; }
        } else if (strcmp(klow, "key_mgmt") == 0) {
            if (vl >= sizeof(cfg->key_mgmt)) { snprintf(err, errsz, "key_mgmt too long"); return -1; }
            for (size_t i = 0; i < vl; i++) {
                char c = (char)toupper((unsigned char)val[i]);
                if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-')) {
                    snprintf(err, errsz, "bad key_mgmt value"); return -1;
                }
                cfg->key_mgmt[i] = c;
            }
            cfg->key_mgmt[vl] = 0;
            has_km = 1;
        }
    }

    if (!has_ssid || cfg->ssid_len == 0) {
        /* empty template or no ssid= line: valid but unconfigured */
        return 0;
    }

    /* validate psk */
    if (have_psk && cfg->psk_len > 0) {
        int is_hex = (cfg->psk_len == 64);
        if (is_hex) {
            for (int i = 0; i < 64; i++)
                if (hexval((unsigned char)cfg->psk[i]) < 0) { is_hex = 0; break; }
        }
        if (is_hex) {
            cfg->psk_hex = 1;
        } else {
            if (cfg->psk_len < 8 || cfg->psk_len > 63) {
                snprintf(err, errsz, "password must be 8..63 chars (or 64 hex)");
                return -1;
            }
            for (int i = 0; i < cfg->psk_len; i++) {
                unsigned char c = (unsigned char)cfg->psk[i];
                if (c < 0x20 || c > 0x7E) {
                    snprintf(err, errsz, "password must be printable ASCII");
                    return -1;
                }
            }
        }
    }

    if (has_km) {
        if (strcmp(cfg->key_mgmt, "NONE") == 0) {
            cfg->psk_len = 0; cfg->psk_hex = 0;
        } else if (strcmp(cfg->key_mgmt, "WPA-PSK") == 0 ||
                   strcmp(cfg->key_mgmt, "SAE") == 0 ||
                   strcmp(cfg->key_mgmt, "WPA-PSK SAE") == 0 ||
                   strcmp(cfg->key_mgmt, "SAE WPA-PSK") == 0) {
            if (cfg->psk_len == 0) {
                snprintf(err, errsz, "password required for %s", cfg->key_mgmt);
                return -1;
            }
        } else {
            snprintf(err, errsz, "unsupported key_mgmt");
            return -1;
        }
    } else {
        if (cfg->psk_len == 0)
            snprintf(cfg->key_mgmt, sizeof(cfg->key_mgmt), "NONE");
        else
            snprintf(cfg->key_mgmt, sizeof(cfg->key_mgmt), "WPA-PSK");
    }
    return 1;
}

static int cfg_equal(const struct wifi_cfg *a, const struct wifi_cfg *b)
{
    return a->ssid_len == b->ssid_len &&
           memcmp(a->ssid, b->ssid, (size_t)a->ssid_len) == 0 &&
           a->psk_len == b->psk_len &&
           memcmp(a->psk, b->psk, (size_t)a->psk_len) == 0 &&
           a->psk_hex == b->psk_hex &&
           a->hidden == b->hidden &&
           strcmp(a->key_mgmt, b->key_mgmt) == 0;
}

static void put_escaped(FILE *f, const char *s, size_t n)
{
    fputc('"', f);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') fputc('\\', f);
        fputc(c, f);
    }
    fputc('"', f);
}

static void render_wpa_conf(FILE *f, const struct wifi_cfg *cfg)
{
    fprintf(f, "# generated by wifi-manage - do not edit\n");
    fprintf(f, "ctrl_interface=/tmp/wifi/sock\n");
    fprintf(f, "ctrl_interface_group=0\n");
    fprintf(f, "update_config=0\n");
    fprintf(f, "country=CN\n");
    fprintf(f, "ap_scan=1\n");
    fprintf(f, "\nnetwork={\n");
    fprintf(f, "    ssid=");
    put_escaped(f, cfg->ssid, (size_t)cfg->ssid_len);
    fprintf(f, "\n");
    fprintf(f, "    key_mgmt=%s\n", cfg->key_mgmt);
    if (strcmp(cfg->key_mgmt, "NONE") == 0) {
        /* open network: no psk line */
    } else if (cfg->psk_hex) {
        fprintf(f, "    psk=%.*s\n", cfg->psk_len, cfg->psk);
    } else {
        fprintf(f, "    psk=");
        put_escaped(f, cfg->psk, (size_t)cfg->psk_len);
        fprintf(f, "\n");
    }
    fprintf(f, "    scan_ssid=%d\n", cfg->hidden ? 1 : 0);
    if (strcmp(cfg->key_mgmt, "SAE") == 0 || strstr(cfg->key_mgmt, "SAE"))
        fprintf(f, "    ieee80211w=2\n");
    fprintf(f, "}\n");
}

static int render_wpa_conf_buf(const struct wifi_cfg *cfg, char *buf, size_t bufsz)
{
    FILE *f = fmemopen(buf, bufsz - 1, "w");
    if (!f) return -1;
    render_wpa_conf(f, cfg);
    long pos = ftell(f);
    fclose(f);
    if (pos < 0) return -1;
    buf[pos] = 0;
    return (int)pos;
}

/* ------------------------------------------------------------------ */
/* supervisor                                                         */
/* ------------------------------------------------------------------ */
struct child {
    const char *name;
    pid_t pid;
    long long next_start_ms;
};

static pid_t spawn_proc(const char *name, const char *path, char *const argv[],
                        const char *logpath)
{
    pid_t pid = fork();
    if (pid < 0) {
        wlog("fork failed for %s: %s", name, strerror(errno));
        return -1;
    }
    if (pid == 0) {
        /* If wifi-manage dies (even SIGKILL), take the daemons down with it so
         * the restarted instance does not fight orphaned wpa_supplicant/udhcpc. */
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1) _exit(1);
        if (logpath) {
            mkdir_parent(logpath);
            int lf = open(logpath, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (lf >= 0) {
                dup2(lf, 1);
                dup2(lf, 2);
                if (lf > 2) close(lf);
            }
        }
        int nfd = open("/dev/null", O_RDONLY);
        if (nfd >= 0) {
            dup2(nfd, 0);
            if (nfd > 2) close(nfd);
        }
        setsid();
        execv(path, argv);
        fprintf(stderr, "exec %s failed: %s\n", path, strerror(errno));
        _exit(127);
    }
    wlog("started %s pid=%d", name, (int)pid);
    return pid;
}

static int cmdline_has(pid_t pid, const char *needle)
{
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    for (ssize_t i = 0; i < n; i++) if (buf[i] == 0) buf[i] = ' ';
    buf[n] = 0;
    return strstr(buf, needle) != NULL;
}

/* Kill wpa_supplicant/udhcpc instances left over from a previous wifi-manage
 * (e.g. after it was killed hard).  Identified by our own config/hook paths. */
static void kill_stale(void)
{
    DIR *d = opendir("/proc");
    if (!d) return;
    pid_t self = getpid();
    pid_t found[16];
    int nfound = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        pid_t pid = (pid_t)atoi(de->d_name);
        if (pid <= 1 || pid == self) continue;
        if (cmdline_has(pid, P_WPACONF) || cmdline_has(pid, P_UDHCPC_SH)) {
            wlog("killing stale process pid=%d", (int)pid);
            kill(pid, SIGTERM);
            if (nfound < 16) found[nfound++] = pid;
        }
    }
    closedir(d);
    if (nfound) {
        usleep(300000);
        for (int i = 0; i < nfound; i++) kill(found[i], SIGKILL);
    }
}

static void kill_proc(struct child *c)
{
    if (c->pid > 0) {
        wlog("stopping %s pid=%d", c->name, (int)c->pid);
        kill(c->pid, SIGTERM);
        for (int i = 0; i < 20; i++) {
            int st;
            pid_t r = waitpid(c->pid, &st, WNOHANG);
            if (r == c->pid) { c->pid = 0; return; }
            if (r < 0) { c->pid = 0; return; }
            usleep(50000);
        }
        kill(c->pid, SIGKILL);
        waitpid(c->pid, NULL, 0);
        c->pid = 0;
    }
}

static void check_child(struct child *c, long long now)
{
    if (c->pid > 0) {
        int st;
        pid_t r = waitpid(c->pid, &st, WNOHANG);
        if (r == c->pid) {
            if (WIFEXITED(st))
                wlog("%s pid=%d exited code=%d", c->name, (int)r, WEXITSTATUS(st));
            else if (WIFSIGNALED(st))
                wlog("%s pid=%d killed signal=%d", c->name, (int)r, WTERMSIG(st));
            c->pid = 0;
            c->next_start_ms = now + 3000;
        }
    }
}

static void start_wpa(struct child *c, long long now)
{
    if (c->pid > 0 || now < c->next_start_ms) return;
    char *argv[] = {
        (char *)"wpa_supplicant",
        (char *)"-i", (char *)P_IFACE,
        (char *)"-Dnl80211",
        (char *)"-c", (char *)P_WPACONF,
        NULL
    };
    pid_t p = spawn_proc("wpa_supplicant", P_WPA, argv, P_WPALOG);
    if (p > 0) c->pid = p;
    else c->next_start_ms = now + 5000;
}

static void start_udhcpc(struct child *c, long long now)
{
    if (c->pid > 0 || now < c->next_start_ms) return;
    static char pidfile[256];
    snprintf(pidfile, sizeof(pidfile), "%s/udhcpc.pid", P_RUN);
    char *argv[] = {
        (char *)"udhcpc",
        (char *)"-f",
        (char *)"-i", (char *)P_IFACE,
        (char *)"-s", (char *)P_UDHCPC_SH,
        (char *)"-p", pidfile,
        (char *)"-t", (char *)"4",
        (char *)"-T", (char *)"2",
        (char *)"-A", (char *)"4",
        NULL
    };
    pid_t p = spawn_proc("udhcpc", P_UDHCPC, argv, P_DHCLOG);
    if (p > 0) c->pid = p;
    else c->next_start_ms = now + 5000;
}

/* Run a short-lived helper synchronously (e.g. ifconfig/route); output discarded. */
static void run_helper(const char *path, char *const argv[])
{
    pid_t p = fork();
    if (p < 0) return;
    if (p == 0) {
        int nfd = open("/dev/null", O_RDWR);
        if (nfd >= 0) {
            dup2(nfd, 0);
            dup2(nfd, 1);
            dup2(nfd, 2);
            if (nfd > 2) close(nfd);
        }
        execv(path, argv);
        _exit(127);
    }
    int st;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) { }
}

/* Drop stale address / default route of the STA interface before switching networks. */
static void iface_reset(void)
{
    char *a1[] = { (char *)"ifconfig", (char *)P_IFACE, (char *)"0.0.0.0", NULL };
    char *a2[] = { (char *)"route", (char *)"del", (char *)"default", NULL };
    char *a3[] = { (char *)"ifconfig", (char *)P_IFACE, (char *)"up", NULL };
    run_helper(P_IFCONFIG, a1);
    run_helper(P_ROUTE, a2);
    run_helper(P_IFCONFIG, a3);
    wlog("reset interface %s", P_IFACE);
}

static int iface_exists(void)
{
    char path[160];
    snprintf(path, sizeof(path), "/sys/class/net/%s", P_IFACE);
    return access(path, F_OK) == 0;
}

/* The built-in aic8818_fdrv only registers wlan0 / wlan0-vxd after the
 * platform wifi_device ioctl(1) (same sequence stock zte_ufi wlan_drv_init
 * uses when the STA interface is absent). */
static int wifi_hw_init(int force)
{
    static long long next_try;
    if (iface_exists()) return 0;
    long long now = now_ms();
    if (!force && now < next_try) return -1;
    next_try = now + 5000;
    wlog("initializing WiFi hardware via %s ioctl(1) (iface %s missing)", P_WIFI_DEV, P_IFACE);
    int fd = open(P_WIFI_DEV, O_RDWR);
    if (fd < 0) {
        wlog("open %s failed: %s", P_WIFI_DEV, strerror(errno));
        return -1;
    }
    errno = 0;
    int rc = ioctl(fd, 1UL, 0);
    int e = errno;
    close(fd);
    wlog("wifi_device ioctl(1) = %d errno=%d", rc, e);
    for (int i = 0; i < 50; i++) {
        if (iface_exists()) {
            wlog("WiFi interface %s ready", P_IFACE);
            return 0;
        }
        usleep(100000);
    }
    wlog("WiFi interface %s did not appear after ioctl(1) (rc=%d errno=%d)", P_IFACE, rc, e);
    return -1;
}

static int apply_cfg(const struct wifi_cfg *cfg, const char *why)
{
    char buf[4096];
    int n = render_wpa_conf_buf(cfg, buf, sizeof(buf));
    if (n < 0) return -1;
    if (write_atomic(P_WPACONF, buf, (size_t)n, 0600) != 0) {
        wlog("failed to write %s: %s", P_WPACONF, strerror(errno));
        return -1;
    }
    wlog("applied config (%s): ssid='%.*s' key_mgmt=%s psk=%s%s hidden=%d",
         why, cfg->ssid_len, cfg->ssid, cfg->key_mgmt,
         strcmp(cfg->key_mgmt, "NONE") == 0 ? "none" : (cfg->psk_hex ? "hex" : "passphrase"),
         "", cfg->hidden);
    return 0;
}

static int cmd_check(const char *path)
{
    unsigned char raw[4096];
    size_t rlen = 0;
    if (read_file(path, raw, sizeof(raw) - 1, &rlen) < 0) {
        printf("config read error: %s\n", strerror(errno));
        return 3;
    }
    raw[rlen] = 0;
    struct wifi_cfg cfg;
    char err[128];
    int pr = parse_cfg(raw, rlen, &cfg, err, sizeof(err));
    if (pr < 0) {
        printf("INVALID: %s\n", err);
        return 1;
    }
    if (pr == 0) {
        printf("UNCONFIGURED (%zu bytes)\n", rlen);
        return 2;
    }
    printf("VALID: ssid='%.*s' key_mgmt=%s psk=%s%s hidden=%d\n",
           cfg.ssid_len, cfg.ssid, cfg.key_mgmt,
           strcmp(cfg.key_mgmt, "NONE") == 0 ? "none" : (cfg.psk_hex ? "hex" : "passphrase"),
           "", cfg.hidden);
    return 0;
}

static int cmd_print_conf(const char *path)
{
    unsigned char raw[4096];
    size_t rlen = 0;
    if (read_file(path, raw, sizeof(raw) - 1, &rlen) < 0) {
        fprintf(stderr, "config read error: %s\n", strerror(errno));
        return 3;
    }
    raw[rlen] = 0;
    struct wifi_cfg cfg;
    char err[128];
    int pr = parse_cfg(raw, rlen, &cfg, err, sizeof(err));
    if (pr != 1) {
        fprintf(stderr, "not configured: %s\n", pr < 0 ? err : "empty");
        return 1;
    }
    render_wpa_conf(stdout, &cfg);
    return 0;
}

static void env_set(const char *name, const char **dst)
{
    const char *v = getenv(name);
    if (v && *v) *dst = v;
}

static void load_env(void)
{
    const char *pc = getenv("PLUGIN_CFG");
    if (pc && *pc) P_CFG = pc;
    env_set("WM_CFG", &P_CFG);
    env_set("WM_WPACONF", &P_WPACONF);
    env_set("WM_IFACE", &P_IFACE);
    env_set("WM_WIFI_DEV", &P_WIFI_DEV);
    env_set("WM_LOG", &P_LOG);
    env_set("WM_WPA", &P_WPA);
    env_set("WM_UDHCPC", &P_UDHCPC);
    env_set("WM_UDHCPC_SH", &P_UDHCPC_SH);
    env_set("WM_IFCONFIG", &P_IFCONFIG);
    env_set("WM_ROUTE", &P_ROUTE);
    env_set("WM_WPALOG", &P_WPALOG);
    env_set("WM_DHCLOG", &P_DHCLOG);
    env_set("WM_RUN", &P_RUN);
    const char *pm = getenv("WM_POLL_MS");
    if (pm && atol(pm) >= 100) POLL_MS = atol(pm);
    const char *extra = getenv("WM_WPA_EXTRA");
    if (extra && *extra) P_WPA_ARGS_EXTRA = 1;
}

int main(int argc, char **argv)
{
    load_env();
    if (argc >= 3 && strcmp(argv[1], "--check") == 0)
        return cmd_check(argv[2]);
    if (argc >= 3 && strcmp(argv[1], "--print-conf") == 0)
        return cmd_print_conf(argv[2]);
    if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        printf("usage: wifi-manage [--check CFG | --print-conf CFG]\n");
        return 0;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    mkdir_parent(P_LOG);
    mkdir_parent(P_WPACONF);
    mkdir_parent(P_RUN);
    mkdir_parent(P_WPALOG);
    mkdir_parent(P_DHCLOG);
    mkdir_p(P_RUN);
    wlog("wifi-manage started (cfg=%s iface=%s poll=%ldms)", P_CFG, P_IFACE, POLL_MS);
    kill_stale();
    wifi_hw_init(1);

    unsigned char raw[4096];
    size_t rlen = 0;
    int have_cfg = 0;
    struct wifi_cfg cur_cfg;
    memset(&cur_cfg, 0, sizeof(cur_cfg));
    if (read_file(P_CFG, raw, sizeof(raw) - 1, &rlen) >= 0) {
        raw[rlen] = 0;
        struct wifi_cfg cfg;
        char err[128];
        int pr = parse_cfg(raw, rlen, &cfg, err, sizeof(err));
        if (pr == 1) {
            cur_cfg = cfg;
            have_cfg = 1;
            wlog("loaded config %s: ssid='%.*s' key_mgmt=%s", P_CFG, cfg.ssid_len, cfg.ssid, cfg.key_mgmt);
            apply_cfg(&cur_cfg, P_CFG);
            iface_reset();
        } else if (pr == 0) {
            wlog("config %s unconfigured (no ssid)", P_CFG);
        } else {
            wlog("config %s rejected: %s", P_CFG, err);
        }
    } else {
        wlog("cannot read config %s: %s", P_CFG, strerror(errno));
    }

    struct child wpa = { "wpa_supplicant", 0, 0 };
    struct child dhc = { "udhcpc", 0, 0 };
    while (!stop_flag) {
        long long now = now_ms();
        check_child(&wpa, now);
        check_child(&dhc, now);
        if (have_cfg && !stop_flag) {
            if (!iface_exists()) wifi_hw_init(0);
            if (iface_exists()) {
                start_wpa(&wpa, now);
                start_udhcpc(&dhc, now);
            }
        }
        sleep_ms(POLL_MS);
    }

    wlog("stopping (signal)");
    kill_proc(&dhc);
    kill_proc(&wpa);
    wlog("wifi-manage exited");
    return 0;
}
