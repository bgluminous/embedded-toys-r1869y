/* wifi-manage: local wifi.cfg reader + WiFi STA supervisor for r1869y
 *
 * Reads the local plugin config ($PLUGIN_CFG), validates it, persists valid
 * configs to userdata and keeps wpa_supplicant + udhcpc running on the STA
 * interface.  wpa_supplicant is also kept running without a configured
 * network (scan-only config) so the Web console can scan nearby SSIDs before
 * the first connection.
 *
 * IPv4 addressing: ip_mode=dhcp (default) runs udhcpc; ip_mode=static
 * configures ip/netmask/gateway/dns directly after association.  Before
 * applying the static address an ARP probe checks whether another host
 * already uses it; with conflict_fallback=1 (default) the supervisor then
 * switches to DHCP for this run instead, otherwise it still forces the
 * configured static IP.
 *
 * Modes:
 *   wifi-manage                 supervisor loop (default)
 *   wifi-manage --check <cfg>   parse <cfg>, print result, exit 0/1
 *   wifi-manage --print-conf <cfg>  print generated wpa_supplicant.conf
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* paths (overridable via env for testing on the vendor system)        */
/* ------------------------------------------------------------------ */
static const char *P_CFG = "/tmp/plugins/wifi/wifi.cfg";
static const char *P_WPACONF = "/tmp/wifi/wpa_supplicant.conf";
static const char *P_MACFILE = "/mnt/userdata/plugins/wifi.mac";
static const char *P_IFACE = "wlan0-vxd";
static const char *P_WIFI_DEV = "/dev/wifi_device";
static const char *P_LOG = "/tmp/log/plugin-wifi.log";
static const char *P_WPA = "/bin/wpa_supplicant";
static const char *P_UDHCPC = "/sbin/udhcpc";
static const char *P_UDHCPC_SH = "/etc/udhcpc.sh";
static const char *P_IFCONFIG = "/sbin/ifconfig";
static const char *P_ROUTE = "/sbin/route";
static const char *P_WPALOG = "/tmp/log/plugin-wifi.log";
static const char *P_DHCLOG = "/tmp/log/plugin-wifi.log";
static const char *P_RUN = "/tmp/run";
static const char *P_UI = "/tmp/plugins/wifi/ui.html";
static const char *P_UI_SOCK = "/tmp/run/plugin-wifi.sock";
static long POLL_MS = 1500;
#define GRATUITOUS_ARP_INTERVAL_MS 3000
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
#define IP_MODE_DHCP   0
#define IP_MODE_STATIC 1

struct wifi_cfg {
    char ssid[80];
    int ssid_len;
    char psk[96];
    int psk_len;
    int psk_hex;
    int hidden;
    char key_mgmt[40];
    char mac[18];            /* normalized custom STA MAC; empty = auto fixed */
    int ip_mode;             /* IP_MODE_DHCP (default) or IP_MODE_STATIC */
    char ip[16];
    char netmask[16];
    char gateway[16];
    char dns[160];           /* normalized space-separated IPv4 servers */
    int conflict_fallback;   /* static conflict -> fall back to DHCP (default 1) */
};

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parse strict XX:XX:XX:XX:XX:XX unicast MAC and normalize to upper case. */
static int parse_mac_text(const char *s, unsigned char mac[6], char *norm, size_t normsz)
{
    if (!s || strlen(s) != 17) return -1;
    int all_zero = 1;
    for (int i = 0; i < 6; i++) {
        int hi = hexval((unsigned char)s[i * 3]);
        int lo = hexval((unsigned char)s[i * 3 + 1]);
        if (hi < 0 || lo < 0) return -1;
        if (i < 5 && s[i * 3 + 2] != ':') return -1;
        mac[i] = (unsigned char)((hi << 4) | lo);
        if (mac[i]) all_zero = 0;
    }
    if ((mac[0] & 0x01) || all_zero) return -1; /* reject multicast/broadcast/zero */
    if (norm && normsz >= 18)
        snprintf(norm, normsz, "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return 0;
}

/* Parse a strict dotted-quad IPv4 address into host byte order. */
static int ipv4_aton(const char *s, uint32_t *out_host)
{
    struct in_addr a;
    if (!s || !*s || inet_pton(AF_INET, s, &a) != 1) return -1;
    if (out_host) *out_host = ntohl(a.s_addr);
    return 0;
}

/* Valid contiguous netmask (not 0.0.0.0); returns host byte order mask. */
static int ipv4_mask_host(const char *s, uint32_t *out_mask)
{
    uint32_t m;
    if (ipv4_aton(s, &m) != 0 || m == 0) return -1;
    uint32_t inv = ~m;
    if (inv & (inv + 1)) return -1;
    if (out_mask) *out_mask = m;
    return 0;
}

/* Reject 0.0.0.0/8, loopback and multicast/reserved (224.0.0.0 and up). */
static int ipv4_is_unicast(uint32_t ip)
{
    if ((ip >> 24) == 0 || (ip >> 24) == 127 || (ip >> 28) >= 0xE) return 0;
    return 1;
}

static int validate_static_cfg(struct wifi_cfg *cfg, char *err, size_t errsz)
{
    uint32_t ip = 0, mask = 0, net = 0, bcast = 0;
    if (!cfg->ip[0]) {
        snprintf(err, errsz, "ip_mode=static requires ip");
        return -1;
    }
    if (!cfg->netmask[0])
        snprintf(cfg->netmask, sizeof(cfg->netmask), "255.255.255.0");
    if (ipv4_aton(cfg->ip, &ip) != 0) {
        snprintf(err, errsz, "invalid static ip");
        return -1;
    }
    if (!ipv4_is_unicast(ip)) {
        snprintf(err, errsz, "static ip must be a unicast address");
        return -1;
    }
    if (ipv4_mask_host(cfg->netmask, &mask) != 0) {
        snprintf(err, errsz, "invalid netmask");
        return -1;
    }
    net = ip & mask;
    bcast = net | ~mask;
    if (mask != 0xFFFFFFFFu && (ip == net || ip == bcast)) {
        snprintf(err, errsz, "static ip is network/broadcast address");
        return -1;
    }
    if (cfg->gateway[0]) {
        uint32_t gw = 0;
        if (ipv4_aton(cfg->gateway, &gw) != 0) {
            snprintf(err, errsz, "invalid gateway");
            return -1;
        }
        if (!ipv4_is_unicast(gw)) {
            snprintf(err, errsz, "gateway must be a unicast address");
            return -1;
        }
        if (gw == ip) {
            snprintf(err, errsz, "gateway must differ from ip");
            return -1;
        }
        if ((gw & mask) != net) {
            snprintf(err, errsz, "gateway not in same subnet");
            return -1;
        }
    }
    if (cfg->dns[0]) {
        char tmp[sizeof(cfg->dns)];
        char norm[sizeof(cfg->dns)];
        size_t nlen = 0;
        int count = 0;
        snprintf(tmp, sizeof(tmp), "%s", cfg->dns);
        norm[0] = 0;
        char *save = NULL;
        for (char *tok = strtok_r(tmp, " ,\t", &save); tok;
             tok = strtok_r(NULL, " ,\t", &save)) {
            uint32_t d = 0;
            if (ipv4_aton(tok, &d) != 0 || !ipv4_is_unicast(d)) {
                snprintf(err, errsz, "invalid dns server");
                return -1;
            }
            if (++count > 8) {
                snprintf(err, errsz, "too many dns servers (max 8)");
                return -1;
            }
            size_t tl = strlen(tok);
            if (nlen + (nlen ? 1 : 0) + tl + 1 > sizeof(norm)) {
                snprintf(err, errsz, "dns list too long");
                return -1;
            }
            if (nlen) norm[nlen++] = ' ';
            memcpy(norm + nlen, tok, tl);
            nlen += tl;
            norm[nlen] = 0;
        }
        if (count == 0) {
            snprintf(err, errsz, "invalid dns server");
            return -1;
        }
        snprintf(cfg->dns, sizeof(cfg->dns), "%s", norm);
    }
    return 0;
}

/* returns 1 = valid configured, 0 = valid but unconfigured (no ssid),
 * -1 = invalid (err filled) */
static int parse_cfg(const unsigned char *data, size_t len, struct wifi_cfg *cfg,
                     char *err, size_t errsz)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->ip_mode = IP_MODE_DHCP;
    cfg->conflict_fallback = 1;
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
        } else if (strcmp(klow, "mac") == 0 || strcmp(klow, "mac_addr") == 0) {
            if (vl == 0 || strcasecmp(val, "auto") == 0) {
                cfg->mac[0] = 0;
            } else {
                unsigned char tmp[6];
                if (parse_mac_text(val, tmp, cfg->mac, sizeof(cfg->mac)) != 0) {
                    snprintf(err, errsz, "invalid mac (expected XX:XX:XX:XX:XX:XX unicast)");
                    return -1;
                }
            }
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
        } else if (strcmp(klow, "ip_mode") == 0) {
            if (strcasecmp(val, "dhcp") == 0 || strcasecmp(val, "auto") == 0)
                cfg->ip_mode = IP_MODE_DHCP;
            else if (strcasecmp(val, "static") == 0 || strcasecmp(val, "fixed") == 0)
                cfg->ip_mode = IP_MODE_STATIC;
            else { snprintf(err, errsz, "ip_mode must be dhcp or static"); return -1; }
        } else if (strcmp(klow, "ip") == 0 || strcmp(klow, "static_ip") == 0) {
            if (vl >= sizeof(cfg->ip)) { snprintf(err, errsz, "ip too long"); return -1; }
            memcpy(cfg->ip, val, vl + 1);
        } else if (strcmp(klow, "netmask") == 0 || strcmp(klow, "static_netmask") == 0) {
            if (vl >= sizeof(cfg->netmask)) { snprintf(err, errsz, "netmask too long"); return -1; }
            memcpy(cfg->netmask, val, vl + 1);
        } else if (strcmp(klow, "gateway") == 0 || strcmp(klow, "static_gateway") == 0) {
            if (vl >= sizeof(cfg->gateway)) { snprintf(err, errsz, "gateway too long"); return -1; }
            memcpy(cfg->gateway, val, vl + 1);
        } else if (strcmp(klow, "dns") == 0 || strcmp(klow, "static_dns") == 0) {
            if (vl >= sizeof(cfg->dns)) { snprintf(err, errsz, "dns too long"); return -1; }
            memcpy(cfg->dns, val, vl + 1);
        } else if (strcmp(klow, "conflict_fallback") == 0) {
            if (vl == 0 || strcmp(val, "0") == 0 || strcasecmp(val, "no") == 0 ||
                strcasecmp(val, "false") == 0 || strcasecmp(val, "off") == 0)
                cfg->conflict_fallback = 0;
            else if (strcmp(val, "1") == 0 || strcasecmp(val, "yes") == 0 ||
                     strcasecmp(val, "true") == 0 || strcasecmp(val, "on") == 0)
                cfg->conflict_fallback = 1;
            else { snprintf(err, errsz, "conflict_fallback must be 0 or 1"); return -1; }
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

    if (cfg->ip_mode == IP_MODE_STATIC) {
        if (validate_static_cfg(cfg, err, errsz) != 0) return -1;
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
           strcmp(a->key_mgmt, b->key_mgmt) == 0 &&
           strcmp(a->mac, b->mac) == 0 &&
           a->ip_mode == b->ip_mode &&
           strcmp(a->ip, b->ip) == 0 &&
           strcmp(a->netmask, b->netmask) == 0 &&
           strcmp(a->gateway, b->gateway) == 0 &&
           strcmp(a->dns, b->dns) == 0 &&
           a->conflict_fallback == b->conflict_fallback;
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
    if (!cfg) return; /* scan-only config: no network block */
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

/* Usage: cfg == NULL renders the header-only config used while unconfigured
 * (keeps wpa_supplicant alive so Web can scan nearby SSIDs). */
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
/* WiFi SSID scan + plugin settings UI (HTTP over UNIX socket)        */
/* The panel only reverse-proxies /api/plugin/wifi/... to P_UI_SOCK;   */
/* ui.html and the scan API live inside this plugin.                   */
/* ------------------------------------------------------------------ */
#define WIFI_CTRL_SOCK "/tmp/wifi/sock/wlan0-vxd"
#define WIFI_SCAN_MAX  64

struct wifi_ap {
    char ssid[33];
    char bssid[20];
    int freq;
    int signal;
    char key_mgmt[16];
    char security[16];
    long long seen_ms;
};

struct sbuf { char *p; size_t len, cap; int oom; };

static void sb_need(struct sbuf *j, size_t extra)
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

static void sb_puts(struct sbuf *j, const char *s)
{
    size_t n = strlen(s);
    sb_need(j, n);
    if (j->oom) return;
    memcpy(j->p + j->len, s, n);
    j->len += n;
    j->p[j->len] = 0;
}

static void sb_printf(struct sbuf *j, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) sb_puts(j, tmp);
}

static void sb_json_str(struct sbuf *j, const char *s)
{
    sb_puts(j, "\"");
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { char t[3] = {'\\', (char)c, 0}; sb_puts(j, t); }
        else if (c == '\n') sb_puts(j, "\\n");
        else if (c == '\r') sb_puts(j, "\\r");
        else if (c == '\t') sb_puts(j, "\\t");
        else if (c < 0x20 || c == 0x7f) sb_printf(j, "\\u%04x", c);
        else { char t[2] = {(char)c, 0}; sb_puts(j, t); }
    }
    sb_puts(j, "\"");
}

static int ui_send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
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

static void ui_http_reply(int fd, int code, const char *ctype, const char *body,
                          size_t len, int head_only)
{
    const char *reason = "Error";
    if (code == 200) reason = "OK";
    else if (code == 204) reason = "No Content";
    else if (code == 400) reason = "Bad Request";
    else if (code == 404) reason = "Not Found";
    else if (code == 405) reason = "Method Not Allowed";
    else if (code == 500) reason = "Internal Server Error";
    else if (code == 502) reason = "Bad Gateway";
    else if (code == 503) reason = "Service Unavailable";
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                     "Connection: close\r\n\r\n",
                     code, reason, ctype, len);
    if (n < 0 || (size_t)n >= sizeof(hdr)) return;
    if (ui_send_all(fd, hdr, (size_t)n) != 0) return;
    if (!head_only && len && ui_send_all(fd, body, len) != 0) return;
}

static void ui_json_reply(int fd, int code, const char *json, int head_only)
{
    ui_http_reply(fd, code, "application/json; charset=utf-8", json, strlen(json), head_only);
}

/* Talk to wpa_supplicant's UNIX datagram control socket (wpa_cli protocol). */
static int wifi_ctrl_cmd(const char *cmd, char *out, size_t outsz)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un local, dest;
    memset(&local, 0, sizeof(local));
    local.sun_family = AF_UNIX;
    snprintf(local.sun_path, sizeof(local.sun_path), "/tmp/wifimanage_wpa_%d", (int)getpid());
    unlink(local.sun_path);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
        close(fd);
        return -1;
    }
    memset(&dest, 0, sizeof(dest));
    dest.sun_family = AF_UNIX;
    snprintf(dest.sun_path, sizeof(dest.sun_path), "%s", WIFI_CTRL_SOCK);
    struct timeval tv;
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    int rc = -1;
    if (connect(fd, (struct sockaddr *)&dest, sizeof(dest)) == 0) {
        size_t clen = strlen(cmd);
        if (send(fd, cmd, clen, 0) == (ssize_t)clen) {
            ssize_t n = recv(fd, out, outsz - 1, 0);
            if (n >= 0) {
                out[n] = 0;
                rc = 0;
            }
        }
    }
    close(fd);
    unlink(local.sun_path);
    return rc;
}

/* Scan-completion monitor ("ATTACH" on wpa_supplicant's ctrl interface).
 * SCAN_RESULTS starts receiving BSS entries while the scan is still running;
 * waiting for CTRL-EVENT-SCAN-RESULTS avoids showing partial AP lists.
 * A single active scan also occasionally misses an AP (driver/RF timing), so
 * each refresh performs WIFI_SCAN_PASSES scans and merges the results. */
#define WIFI_SCAN_PASSES 2
#define WIFI_SCAN_CACHE_MS 90000LL
static int scan_mon_fd = -1;
static int scan_pending = 0;
static long long scan_started_ms = 0;
static struct wifi_ap g_scan_aps[WIFI_SCAN_MAX];
static int g_scan_count = 0;
static int g_scan_pass = 0;
static void scan_collect_results(void);
static int g_have_cfg = 0;
static struct wifi_cfg g_status_cfg;
static char g_desired_mac[18];
static int g_mac_ready = 0;
static char g_arp_ip[16];
static long long g_arp_last_ms = 0;
static pid_t g_wpa_pid = 0;
static pid_t g_dhc_pid = 0;

/* static IPv4 runtime state (single supervisor loop, read by status API) */
#define STATIC_ST_WAIT             0
#define STATIC_ST_APPLIED          1
#define STATIC_ST_DHCP_FALLBACK    2
#define STATIC_ST_APPLIED_CONFLICT 3
static int g_static_state = STATIC_ST_WAIT;
static int g_static_conflict = 0;

static void scan_mon_close(void)
{
    if (scan_mon_fd >= 0) {
        close(scan_mon_fd);
        scan_mon_fd = -1;
    }
    char path[64];
    snprintf(path, sizeof(path), "/tmp/wifimanage_wpa_mon_%d", (int)getpid());
    unlink(path);
}

static int scan_mon_attach(void)
{
    scan_mon_close();
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un local, dest;
    memset(&local, 0, sizeof(local));
    local.sun_family = AF_UNIX;
    snprintf(local.sun_path, sizeof(local.sun_path), "/tmp/wifimanage_wpa_mon_%d", (int)getpid());
    unlink(local.sun_path);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
        close(fd);
        return -1;
    }
    memset(&dest, 0, sizeof(dest));
    dest.sun_family = AF_UNIX;
    snprintf(dest.sun_path, sizeof(dest.sun_path), "%s", WIFI_CTRL_SOCK);
    struct timeval tv;
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&dest, sizeof(dest)) != 0) goto fail;
    if (send(fd, "ATTACH", 6, 0) != 6) goto fail;
    char resp[256];
    ssize_t n;
    do { n = recv(fd, resp, sizeof(resp) - 1, 0); } while (n < 0 && errno == EINTR);
    if (n <= 0) goto fail;
    resp[n] = 0;
    if (strncmp(resp, "OK", 2) != 0) goto fail;
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    scan_mon_fd = fd;
    return 0;
fail:
    close(fd);
    unlink(local.sun_path);
    return -1;
}

static void scan_mon_drain(void)
{
    if (scan_mon_fd < 0) return;
    for (;;) {
        char ev[1024];
        ssize_t n = recv(scan_mon_fd, ev, sizeof(ev) - 1, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == ECONNREFUSED || errno == ENOTCONN) {
                wlog("wpa monitor lost: %s", strerror(errno));
                scan_pending = 0;
            }
            break;
        }
        if (n == 0) break;
        ev[n] = 0;
        if (scan_pending && strstr(ev, "CTRL-EVENT-SCAN-RESULTS"))
            scan_collect_results();
    }
}

/* Map wpa_supplicant scan flags (e.g. "[WPA2-PSK+SAE-CCMP][ESS]") to the
 * key_mgmt values accepted by wifi.cfg / wifi-manage. */
static void wifi_classify_flags(const char *flags, char *km, size_t kmsz, char *sec, size_t secsz)
{
    int psk = 0, sae = 0, eap = 0, wep = 0, owe = 0;
    const char *p = flags;
    while ((p = strchr(p, '[')) != NULL) {
        const char *e = strchr(p + 1, ']');
        if (!e) break;
        size_t len = (size_t)(e - p - 1);
        char tok[96];
        if (len >= sizeof(tok)) len = sizeof(tok) - 1;
        memcpy(tok, p + 1, len);
        tok[len] = 0;
        if (!strcmp(tok, "ESS") || !strcmp(tok, "UTF-8") || !strcmp(tok, "WPS") ||
            !strcmp(tok, "P2P") || !strcmp(tok, "IBSS") || !strcmp(tok, "MESH") ||
            !strcmp(tok, "DMG") || !strcmp(tok, "SAE-H2E") || !strcmp(tok, "SAE-PK")) {
            /* capability markers only */
        } else if (!strcmp(tok, "WEP")) {
            wep = 1;
        } else if (!strncmp(tok, "OWE", 3)) {
            owe = 1;
        } else if (strstr(tok, "PSK")) {
            psk = 1;
        } else if (strstr(tok, "SAE")) {
            sae = 1;
        } else if (strstr(tok, "EAP") || strstr(tok, "IEEE8021X") || strstr(tok, "OSEN")) {
            eap = 1;
        }
        p = e + 1;
    }
    if (psk && sae) {
        snprintf(km, kmsz, "WPA-PSK SAE");
        snprintf(sec, secsz, "mixed");
    } else if (sae) {
        snprintf(km, kmsz, "SAE");
        snprintf(sec, secsz, "sae");
    } else if (psk) {
        snprintf(km, kmsz, "WPA-PSK");
        snprintf(sec, secsz, "psk");
    } else if (eap) {
        km[0] = 0;
        snprintf(sec, secsz, "enterprise");
    } else if (wep) {
        km[0] = 0;
        snprintf(sec, secsz, "wep");
    } else if (owe) {
        km[0] = 0;
        snprintf(sec, secsz, "owe");
    } else {
        snprintf(km, kmsz, "NONE");
        snprintf(sec, secsz, "open");
    }
}

static int wifi_parse_scan_line(char *line, struct wifi_ap *ap)
{
    char *t1 = strchr(line, '\t');
    if (!t1) return -1;
    *t1++ = 0;
    char *t2 = strchr(t1, '\t');
    if (!t2) return -1;
    *t2++ = 0;
    char *t3 = strchr(t2, '\t');
    if (!t3) return -1;
    *t3++ = 0;
    char *t4 = strchr(t3, '\t');
    if (!t4) return -1;
    *t4++ = 0;
    size_t sl = strlen(t4);
    while (sl > 0 && (t4[sl - 1] == '\n' || t4[sl - 1] == '\r')) t4[--sl] = 0;
    if (sl == 0) return -1; /* hidden SSID: leave manual entry */
    if (sl > 32) sl = 32;   /* 802.11 SSID limit */
    memset(ap, 0, sizeof(*ap));
    snprintf(ap->bssid, sizeof(ap->bssid), "%s", line);
    ap->freq = atoi(t1);
    ap->signal = atoi(t2);
    wifi_classify_flags(t3, ap->key_mgmt, sizeof(ap->key_mgmt), ap->security, sizeof(ap->security));
    memcpy(ap->ssid, t4, sl);
    ap->ssid[sl] = 0;
    return 0;
}

static int wifi_ap_cmp(const void *a, const void *b)
{
    const struct wifi_ap *x = (const struct wifi_ap *)a;
    const struct wifi_ap *y = (const struct wifi_ap *)b;
    if (x->signal != y->signal) return y->signal - x->signal;
    return strcmp(x->ssid, y->ssid);
}

/* Called when wpa_supplicant reports CTRL-EVENT-SCAN-RESULTS: merge the
 * just-finished pass into g_scan_aps and trigger the next pass, or finish. */
static void scan_collect_results(void)
{
    const size_t cap = 32768;
    long long now = now_ms();
    char *resp = malloc(cap);
    if (resp && wifi_ctrl_cmd("SCAN_RESULTS", resp, cap) == 0 &&
        strncmp(resp, "FAIL", 4) != 0) {
        char *save = NULL;
        for (char *line = strtok_r(resp, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            struct wifi_ap ap;
            if (wifi_parse_scan_line(line, &ap) != 0) continue;
            ap.seen_ms = now;
            int found = 0;
            for (int i = 0; i < g_scan_count; i++) {
                if (!strcmp(g_scan_aps[i].ssid, ap.ssid)) {
                    g_scan_aps[i] = ap;
                    found = 1;
                    break;
                }
            }
            if (!found && g_scan_count < WIFI_SCAN_MAX) g_scan_aps[g_scan_count++] = ap;
        }
    }
    free(resp);
    if (g_scan_pass < WIFI_SCAN_PASSES) {
        g_scan_pass++;
        char resp2[256];
        if (wifi_ctrl_cmd("SCAN", resp2, sizeof(resp2)) == 0 &&
            (strncmp(resp2, "OK", 2) == 0 || strncmp(resp2, "FAIL-BUSY", 9) == 0))
            return; /* wait for the next CTRL-EVENT-SCAN-RESULTS */
        wlog("next scan pass failed");
    }
    /* Keep recently seen APs that this scan(s) missed (driver/RF timing can
     * miss an AP on one scan); drop entries not seen for WIFI_SCAN_CACHE_MS. */
    int keep = 0;
    for (int i = 0; i < g_scan_count; i++) {
        if (g_scan_aps[i].seen_ms && now - g_scan_aps[i].seen_ms <= WIFI_SCAN_CACHE_MS)
            g_scan_aps[keep++] = g_scan_aps[i];
    }
    g_scan_count = keep;
    qsort(g_scan_aps, (size_t)g_scan_count, sizeof(*g_scan_aps), wifi_ap_cmp);
    scan_pending = 0;
}

static int ui_query_param(const char *query, const char *key, char *out, size_t outsz)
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
                size_t vlen = plen - nlen - 1;
                if (vlen >= outsz) vlen = outsz - 1;
                memcpy(out, eq + 1, vlen);
                out[vlen] = 0;
                return 1;
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static const char WIFI_NOT_READY_JSON[] =
    "{\"ok\":false,\"error\":\"WiFi 未就绪：请确认 WiFi 插件已启用并运行，且无线网卡已初始化\"}";

static void ui_handle_scan(int fd, const char *query, int head_only)
{
    char action[16];
    if (!ui_query_param(query, "action", action, sizeof(action))) {
        ui_json_reply(fd, 400, "{\"ok\":false,\"error\":\"missing scan action\"}", head_only);
        return;
    }
    if (!strcasecmp(action, "start")) {
        char resp[512];
        scan_pending = 0;
        if (scan_mon_attach() != 0) {
            ui_json_reply(fd, 503, WIFI_NOT_READY_JSON, head_only);
            return;
        }
        scan_mon_drain(); /* drop stale events before starting our scan */
        long long now = now_ms();
        int keep = 0;
        for (int i = 0; i < g_scan_count; i++) {
            if (g_scan_aps[i].seen_ms && now - g_scan_aps[i].seen_ms <= WIFI_SCAN_CACHE_MS)
                g_scan_aps[keep++] = g_scan_aps[i];
        }
        g_scan_count = keep;
        g_scan_pass = 1;
        scan_pending = 1;
        scan_started_ms = now;
        if (wifi_ctrl_cmd("BSS_FLUSH 0", resp, sizeof(resp)) != 0 ||
            wifi_ctrl_cmd("SCAN", resp, sizeof(resp)) != 0) {
            scan_pending = 0;
            scan_mon_close();
            ui_json_reply(fd, 503, WIFI_NOT_READY_JSON, head_only);
            return;
        }
        if (strncmp(resp, "OK", 2) != 0 && strncmp(resp, "FAIL-BUSY", 9) != 0) {
            scan_pending = 0;
            scan_mon_close();
            ui_json_reply(fd, 502, "{\"ok\":false,\"error\":\"启动 WiFi 扫描失败\"}", head_only);
            return;
        }
        ui_json_reply(fd, 200, "{\"ok\":true}", head_only);
        return;
    }
    if (!strcasecmp(action, "results")) {
        scan_mon_drain();
        if (scan_pending && now_ms() - scan_started_ms > 6000) {
            scan_pending = 0;
            long long now = now_ms();
            int keep = 0;
            for (int i = 0; i < g_scan_count; i++) {
                if (g_scan_aps[i].seen_ms && now - g_scan_aps[i].seen_ms <= WIFI_SCAN_CACHE_MS)
                    g_scan_aps[keep++] = g_scan_aps[i];
            }
            g_scan_count = keep;
            qsort(g_scan_aps, (size_t)g_scan_count, sizeof(*g_scan_aps), wifi_ap_cmp);
        }
        struct sbuf b;
        memset(&b, 0, sizeof(b));
        sb_puts(&b, scan_pending ? "{\"ok\":true,\"scanning\":true,\"results\":["
                                 : "{\"ok\":true,\"scanning\":false,\"results\":[");
        for (int i = 0; i < g_scan_count; i++) {
            if (i) sb_puts(&b, ",");
            sb_puts(&b, "{\"ssid\":");
            sb_json_str(&b, g_scan_aps[i].ssid);
            sb_puts(&b, ",\"bssid\":");
            sb_json_str(&b, g_scan_aps[i].bssid);
            sb_printf(&b, ",\"freq\":%d,\"signal\":%d,\"security\":", g_scan_aps[i].freq, g_scan_aps[i].signal);
            sb_json_str(&b, g_scan_aps[i].security);
            sb_puts(&b, ",\"key_mgmt\":");
            sb_json_str(&b, g_scan_aps[i].key_mgmt);
            sb_puts(&b, "}");
        }
        sb_puts(&b, "]}");
        if (b.oom) ui_json_reply(fd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
        else ui_json_reply(fd, 200, b.p, head_only);
        free(b.p);
        return;
    }
    ui_json_reply(fd, 400, "{\"ok\":false,\"error\":\"invalid scan action\"}", head_only);
}

/* ------------------------------------------------------------------ */
/* WiFi connection status API (/api/status)                            */
/* ------------------------------------------------------------------ */
static int status_kv(const char *line, const char *key, char *out, size_t outsz)
{
    size_t kl = strlen(key);
    if (strncasecmp(line, key, kl) != 0 || line[kl] != '=') return 0;
    const char *v = line + kl + 1;
    size_t vl = strlen(v);
    while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r')) vl--;
    if (vl >= outsz) vl = outsz - 1;
    memcpy(out, v, vl);
    out[vl] = 0;
    return 1;
}

static int status_iface_present(void)
{
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/net/%s", P_IFACE);
    return access(path, F_OK) == 0;
}

static void status_iface_ipv4(char *ip, size_t ipsz, char *mask, size_t masksz, int *up)
{
    if (ipsz) ip[0] = 0;
    if (masksz) mask[0] = 0;
    if (up) *up = 0;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", P_IFACE);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0 && up)
        *up = (ifr.ifr_flags & IFF_UP) ? 1 : 0;
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        inet_ntop(AF_INET, &sin->sin_addr, ip, (socklen_t)ipsz);
    }
    if (ioctl(fd, SIOCGIFNETMASK, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_netmask;
        inet_ntop(AF_INET, &sin->sin_addr, mask, (socklen_t)masksz);
    }
    close(fd);
}

static void status_iface_mac(char *mac, size_t macsz)
{
    if (macsz) mac[0] = 0;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", P_IFACE);
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) == 0) {
        const unsigned char *h = (const unsigned char *)ifr.ifr_hwaddr.sa_data;
        snprintf(mac, macsz, "%02X:%02X:%02X:%02X:%02X:%02X",
                 h[0], h[1], h[2], h[3], h[4], h[5]);
    }
    close(fd);
}

static void status_iface_gateway(char *gw, size_t gwsz)
{
    if (gwsz) gw[0] = 0;
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return;
    char line[256];
    if (fgets(line, sizeof(line), f)) {
        while (fgets(line, sizeof(line), f)) {
            char iface[32];
            unsigned long dest = 0, gwaddr = 0, flags = 0, mask = 0;
            unsigned long refcnt = 0, use = 0, metric = 0, mtu = 0, window = 0, irtt = 0;
            int n = sscanf(line, "%31s %lx %lx %lx %lu %lu %lu %lx %lu %lu %lu",
                           iface, &dest, &gwaddr, &flags, &refcnt, &use, &metric,
                           &mask, &mtu, &window, &irtt);
            if (n < 8) continue;
            if (strcmp(iface, P_IFACE) != 0 || dest != 0 || !(flags & 0x2)) continue;
            struct in_addr a;
            a.s_addr = (in_addr_t)gwaddr;
            inet_ntop(AF_INET, &a, gw, (socklen_t)gwsz);
            break;
        }
    }
    fclose(f);
}

/* Interface traffic counters from /proc/net/dev (cumulative bytes/packets). */
static void status_iface_netdev(unsigned long long *rx_bytes, unsigned long long *tx_bytes,
                                unsigned long long *rx_packets, unsigned long long *tx_packets)
{
    *rx_bytes = *tx_bytes = *rx_packets = *tx_packets = 0;
    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char *name = line;
        while (*name == ' ' || *name == '\t') name++;
        char *end = colon;
        while (end > name && (end[-1] == ' ' || end[-1] == '\t')) end--;
        *end = 0;
        if (strcmp(name, P_IFACE) != 0) continue;
        unsigned long long rb = 0, rp = 0, tb = 0, tp = 0;
        int n = sscanf(colon + 1, "%llu %llu %*u %*u %*u %*u %*u %*u %llu %llu",
                       &rb, &rp, &tb, &tp);
        if (n == 4) {
            *rx_bytes = rb;
            *rx_packets = rp;
            *tx_bytes = tb;
            *tx_packets = tp;
        }
        break;
    }
    fclose(f);
}

static void ui_handle_status(int fd, int head_only)
{
    char wpa_state[40] = "", ssid[80] = "", bssid[40] = "", keymgmt[40] = "";
    char wpa_ip[40] = "", buf[2048];
    int freq = 0, signal = 0, has_signal = 0, ifup = 0;
    if (wifi_ctrl_cmd("STATUS", buf, sizeof(buf)) == 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            status_kv(line, "wpa_state", wpa_state, sizeof(wpa_state));
            status_kv(line, "ssid", ssid, sizeof(ssid));
            status_kv(line, "bssid", bssid, sizeof(bssid));
            status_kv(line, "key_mgmt", keymgmt, sizeof(keymgmt));
            status_kv(line, "ip_address", wpa_ip, sizeof(wpa_ip));
            char tmp[32];
            if (status_kv(line, "freq", tmp, sizeof(tmp))) freq = atoi(tmp);
        }
    }
    if (wifi_ctrl_cmd("SIGNAL_POLL", buf, sizeof(buf)) == 0 && strncmp(buf, "FAIL", 4) != 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            char tmp[32];
            if (status_kv(line, "RSSI", tmp, sizeof(tmp))) { signal = atoi(tmp); has_signal = 1; }
            if (!freq && status_kv(line, "FREQUENCY", tmp, sizeof(tmp))) freq = atoi(tmp);
        }
    }
    char ifip[40] = "", ifmask[40] = "", gw[40] = "", ip[40] = "", ifmac[24] = "";
    status_iface_ipv4(ifip, sizeof(ifip), ifmask, sizeof(ifmask), &ifup);
    if (ifip[0]) snprintf(ip, sizeof(ip), "%s", ifip);
    else if (wpa_ip[0]) snprintf(ip, sizeof(ip), "%s", wpa_ip);
    status_iface_gateway(gw, sizeof(gw));
    status_iface_mac(ifmac, sizeof(ifmac));
    unsigned long long rx_bytes = 0, tx_bytes = 0, rx_packets = 0, tx_packets = 0;
    status_iface_netdev(&rx_bytes, &tx_bytes, &rx_packets, &tx_packets);
    int iface_ok = status_iface_present();
    int wpa_ok = g_wpa_pid > 0 && kill(g_wpa_pid, 0) == 0;
    int dhc_ok = g_dhc_pid > 0 && kill(g_dhc_pid, 0) == 0;

    struct sbuf b;
    memset(&b, 0, sizeof(b));
    sb_puts(&b, "{\"ok\":true,\"configured\":");
    sb_puts(&b, g_have_cfg ? "true" : "false");
    sb_puts(&b, ",\"config_ssid\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.ssid : "");
    sb_puts(&b, ",\"config_key_mgmt\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.key_mgmt : "");
    sb_printf(&b, ",\"config_hidden\":%s", (g_have_cfg && g_status_cfg.hidden) ? "true" : "false");
    const char *ip_src = "";
    if (g_have_cfg) {
        if (g_status_cfg.ip_mode == IP_MODE_STATIC)
            ip_src = (g_static_state == STATIC_ST_DHCP_FALLBACK) ? "dhcp-fallback" : "static";
        else
            ip_src = "dhcp";
    }
    sb_puts(&b, ",\"ip_mode\":");
    sb_json_str(&b, (g_have_cfg && g_status_cfg.ip_mode == IP_MODE_STATIC) ? "static" : "dhcp");
    sb_puts(&b, ",\"ip_source\":");
    sb_json_str(&b, ip_src);
    sb_puts(&b, ",\"static_ip\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.ip : "");
    sb_puts(&b, ",\"static_netmask\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.netmask : "");
    sb_puts(&b, ",\"static_gateway\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.gateway : "");
    sb_puts(&b, ",\"static_dns\":");
    sb_json_str(&b, g_have_cfg ? g_status_cfg.dns : "");
    sb_printf(&b, ",\"conflict_fallback\":%s",
              (g_have_cfg && g_status_cfg.conflict_fallback) ? "true" : "false");
    sb_printf(&b, ",\"static_conflict\":%s,\"static_fallback_active\":%s",
              g_static_conflict ? "true" : "false",
              (g_static_state == STATIC_ST_DHCP_FALLBACK) ? "true" : "false");
    sb_puts(&b, ",\"iface\":");
    sb_json_str(&b, P_IFACE);
    sb_printf(&b, ",\"iface_exists\":%s,\"iface_up\":%s", iface_ok ? "true" : "false", ifup ? "true" : "false");
    sb_puts(&b, ",\"mac\":");
    sb_json_str(&b, ifmac);
    sb_printf(&b, ",\"wpa_running\":%s,\"udhcpc_running\":%s", wpa_ok ? "true" : "false", dhc_ok ? "true" : "false");
    sb_puts(&b, ",\"wpa_state\":");
    sb_json_str(&b, wpa_state);
    sb_puts(&b, ",\"ssid\":");
    sb_json_str(&b, ssid);
    sb_puts(&b, ",\"bssid\":");
    sb_json_str(&b, bssid);
    sb_printf(&b, ",\"freq\":%d", freq);
    sb_puts(&b, ",\"wpa_key_mgmt\":");
    sb_json_str(&b, keymgmt);
    if (has_signal) sb_printf(&b, ",\"signal\":%d", signal);
    else sb_puts(&b, ",\"signal\":null");
    sb_puts(&b, ",\"ip\":");
    sb_json_str(&b, ip);
    sb_puts(&b, ",\"netmask\":");
    sb_json_str(&b, ifmask);
    sb_puts(&b, ",\"gateway\":");
    sb_json_str(&b, gw);
    sb_printf(&b, ",\"rx_bytes\":%llu,\"tx_bytes\":%llu,\"rx_packets\":%llu,\"tx_packets\":%llu",
              rx_bytes, tx_bytes, rx_packets, tx_packets);
    sb_puts(&b, "}");
    if (b.oom) ui_json_reply(fd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
    else ui_json_reply(fd, 200, b.p, head_only);
    free(b.p);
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
    const char *query = "";
    if (q) {
        *q = 0;
        query = q + 1;
    }
    if (!strcmp(target, "/") || !strcmp(target, "/ui.html") || !strcmp(target, "/index.html")) {
        size_t cap = 131072;
        unsigned char *buf = malloc(cap);
        if (!buf) {
            ui_json_reply(fd, 500, "{\"ok\":false,\"error\":\"out of memory\"}", head_only);
            return;
        }
        size_t got = 0;
        if (read_file(P_UI, buf, cap, &got) < 0) {
            free(buf);
            const char *nf = "ui.html not found\n";
            ui_http_reply(fd, 404, "text/plain; charset=utf-8", nf, strlen(nf), head_only);
            return;
        }
        ui_http_reply(fd, 200, "text/html; charset=utf-8", (const char *)buf, got, head_only);
        free(buf);
        return;
    }
    if (!strcmp(target, "/api/scan")) {
        ui_handle_scan(fd, query, head_only);
        return;
    }
    if (!strcmp(target, "/api/status")) {
        ui_handle_status(fd, head_only);
        return;
    }
    if (!strcmp(target, "/api/health")) {
        ui_json_reply(fd, 200, "{\"ok\":true,\"service\":\"wifi-ui\"}", head_only);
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
    mkdir_parent(P_UI_SOCK);
    unlink(P_UI_SOCK);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        wlog("ui socket failed: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", P_UI_SOCK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        wlog("ui bind %s failed: %s", P_UI_SOCK, strerror(errno));
        close(fd);
        return -1;
    }
    chmod(P_UI_SOCK, 0600);
    if (listen(fd, 8) != 0) {
        wlog("ui listen %s failed: %s", P_UI_SOCK, strerror(errno));
        close(fd);
        unlink(P_UI_SOCK);
        return -1;
    }
    return fd;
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

/* ------------------------------------------------------------------ */
/* static IPv4 configuration + ARP conflict probe                     */
/* ------------------------------------------------------------------ */
static int iface_mac_get(unsigned char mac[6])
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", P_IFACE);
    int rc = ioctl(fd, SIOCGIFHWADDR, &ifr);
    int e = errno;
    close(fd);
    if (rc != 0) { errno = e; return -1; }
    memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
    return 0;
}

static int iface_mac_set(const unsigned char mac[6])
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", P_IFACE);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    short old_flags = ifr.ifr_flags;
    int was_up = (old_flags & IFF_UP) ? 1 : 0;
    if (was_up) {
        ifr.ifr_flags = (short)(old_flags & ~IFF_UP);
        if (ioctl(fd, SIOCSIFFLAGS, &ifr) != 0) {
            int e = errno;
            close(fd);
            errno = e;
            return -1;
        }
    }
    struct ifreq hw;
    memset(&hw, 0, sizeof(hw));
    snprintf(hw.ifr_name, sizeof(hw.ifr_name), "%s", P_IFACE);
    hw.ifr_hwaddr.sa_family = ARPHRD_ETHER;
    memcpy(hw.ifr_hwaddr.sa_data, mac, 6);
    int rc = ioctl(fd, SIOCSIFHWADDR, &hw);
    int e = errno;
    if (was_up) {
        memset(&ifr, 0, sizeof(ifr));
        snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", P_IFACE);
        ifr.ifr_flags = old_flags;
        if (ioctl(fd, SIOCSIFFLAGS, &ifr) != 0 && rc == 0) {
            rc = -1;
            e = errno;
        }
    }
    close(fd);
    if (rc != 0) { errno = e; return -1; }
    return 0;
}

static void iface_mac_format(const unsigned char mac[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* Apply the configured fixed MAC once per interface creation, before
 * wpa_supplicant starts.  Retries are left to interface re-creation so an
 * active association is never disturbed by an already-running wpa_supplicant. */
static void ensure_iface_mac(void)
{
    if (g_mac_ready || !g_desired_mac[0]) return;
    g_mac_ready = 1;
    unsigned char want[6], cur[6];
    char norm[18], old[18] = "未知", nowmac[18] = "未知";
    if (parse_mac_text(g_desired_mac, want, norm, sizeof(norm)) != 0) {
        wlog("invalid fixed WiFi MAC '%s'; keeping driver address", g_desired_mac);
        return;
    }
    if (iface_mac_get(cur) == 0) iface_mac_format(cur, old);
    if (iface_mac_get(cur) == 0 && memcmp(cur, want, 6) == 0) {
        wlog("WiFi MAC %s already active", g_desired_mac);
        return;
    }
    if (iface_mac_set(want) != 0) {
        wlog("failed to set WiFi MAC %s: %s (keeping driver address %s)",
             g_desired_mac, strerror(errno), old);
        return;
    }
    if (iface_mac_get(cur) != 0 || memcmp(cur, want, 6) != 0) {
        if (iface_mac_get(cur) == 0) iface_mac_format(cur, nowmac);
        wlog("WiFi MAC readback mismatch: wanted %s, got %s", g_desired_mac, nowmac);
        return;
    }
    wlog("WiFi MAC fixed: %s -> %s", old, g_desired_mac);
}

/* True when wpa_supplicant reports the STA link as fully associated. */
static int wpa_state_is_completed(void)
{
    char buf[512];
    if (wifi_ctrl_cmd("STATUS", buf, sizeof(buf)) != 0) return 0;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char st[40];
        if (status_kv(line, "wpa_state", st, sizeof(st)) && strcmp(st, "COMPLETED") == 0)
            return 1;
    }
    return 0;
}

struct arp_probe_pkt {
    uint16_t htype;
    uint16_t ptype;
    uint8_t hlen;
    uint8_t plen;
    uint16_t oper;
    uint8_t sha[6];
    uint8_t spa[4];
    uint8_t tha[6];
    uint8_t tpa[4];
} __attribute__((packed));

/* RFC 5227-style ARP probe: send requests for target_ip from 0.0.0.0 and
 * listen for any other host that claims the address (reply/announcement or
 * another host probing the same address).  Returns 1 conflict, 0 free,
 * -1 probe unavailable (caller may apply the static IP anyway). */
static int arp_probe_conflict(const char *target_str)
{
    struct in_addr target;
    if (!target_str || inet_pton(AF_INET, target_str, &target) != 1) return -1;
    unsigned char mac[6];
    if (iface_mac_get(mac) != 0) {
        wlog("ARP probe: cannot read %s MAC: %s", P_IFACE, strerror(errno));
        return -1;
    }
    unsigned int ifidx = if_nametoindex(P_IFACE);
    if (!ifidx) {
        wlog("ARP probe: if_nametoindex(%s) failed: %s", P_IFACE, strerror(errno));
        return -1;
    }
    int fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ARP));
    if (fd < 0) {
        wlog("ARP probe: socket(AF_PACKET) failed: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_ll sa;
    memset(&sa, 0, sizeof(sa));
    sa.sll_family = AF_PACKET;
    sa.sll_protocol = htons(ETH_P_ARP);
    sa.sll_ifindex = (int)ifidx;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        wlog("ARP probe: bind(%s) failed: %s", P_IFACE, strerror(errno));
        close(fd);
        return -1;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    unsigned char frame[14 + sizeof(struct arp_probe_pkt)];
    memset(frame, 0, sizeof(frame));
    memset(frame, 0xFF, 6);
    memcpy(frame + 6, mac, 6);
    frame[12] = 0x08;
    frame[13] = 0x06;
    struct arp_probe_pkt *ap = (struct arp_probe_pkt *)(frame + 14);
    ap->htype = htons(ARPHRD_ETHER);
    ap->ptype = htons(ETH_P_IP);
    ap->hlen = 6;
    ap->plen = 4;
    ap->oper = htons(ARPOP_REQUEST);
    memcpy(ap->sha, mac, 6);
    /* spa stays 0.0.0.0 for an ARP probe */
    memcpy(ap->tpa, &target.s_addr, 4);

    struct sockaddr_ll tx;
    memset(&tx, 0, sizeof(tx));
    tx.sll_family = AF_PACKET;
    tx.sll_protocol = htons(ETH_P_ARP);
    tx.sll_ifindex = (int)ifidx;
    tx.sll_halen = 6;
    memset(tx.sll_addr, 0xFF, 6);

    long long start = now_ms();
    long long end = start + 1200;
    long long next_send = start;
    int sent = 0, conflict = 0;
    while (!conflict) {
        long long now = now_ms();
        if (now >= end) break;
        if (sent < 3 && now >= next_send) {
            ssize_t w = sendto(fd, frame, sizeof(frame), 0,
                               (struct sockaddr *)&tx, sizeof(tx));
            if (w < 0) {
                wlog("ARP probe send on %s failed: %s", P_IFACE, strerror(errno));
                close(fd);
                return -1;
            }
            sent++;
            next_send = now + 300;
            continue;
        }
        long long wake = end;
        if (sent < 3 && next_send < wake) wake = next_send;
        int timeout = (int)(wake - now);
        if (timeout < 0) timeout = 0;
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, timeout);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;
        for (;;) {
            unsigned char rb[2048];
            struct sockaddr_ll from;
            socklen_t flen = sizeof(from);
            memset(&from, 0, sizeof(from));
            ssize_t n = recvfrom(fd, rb, sizeof(rb), 0,
                                 (struct sockaddr *)&from, &flen);
            if (n < 0) break;
            if (from.sll_pkttype == PACKET_OUTGOING) continue;
            if (n < 42 || rb[12] != 0x08 || rb[13] != 0x06) continue;
            const struct arp_probe_pkt *rp = (const struct arp_probe_pkt *)(rb + 14);
            if (ntohs(rp->htype) != ARPHRD_ETHER || ntohs(rp->ptype) != ETH_P_IP ||
                rp->hlen != 6 || rp->plen != 4)
                continue;
            if (memcmp(rp->sha, mac, 6) == 0) continue;
            unsigned short oper = ntohs(rp->oper);
            if (oper != ARPOP_REQUEST && oper != ARPOP_REPLY) continue;
            static const unsigned char zero4[4] = { 0, 0, 0, 0 };
            int claims = memcmp(rp->spa, &target.s_addr, 4) == 0;
            int other_probe = oper == ARPOP_REQUEST &&
                              memcmp(rp->spa, zero4, 4) == 0 &&
                              memcmp(rp->tpa, &target.s_addr, 4) == 0;
            if (claims || other_probe) {
                conflict = 1;
                char ipbuf[32];
                inet_ntop(AF_INET, &target, ipbuf, sizeof(ipbuf));
                wlog("ARP conflict: %s is already claimed on LAN by %02x:%02x:%02x:%02x:%02x:%02x",
                     ipbuf, rp->sha[0], rp->sha[1], rp->sha[2], rp->sha[3], rp->sha[4], rp->sha[5]);
                break;
            }
        }
    }
    close(fd);
    return conflict ? 1 : 0;
}

static void resolv_write_servers(const struct wifi_cfg *cfg)
{
    char dns[sizeof(cfg->dns)];
    if (cfg->dns[0]) snprintf(dns, sizeof(dns), "%s", cfg->dns);
    else if (cfg->gateway[0]) snprintf(dns, sizeof(dns), "%s", cfg->gateway);
    else dns[0] = 0;
    char out[512];
    size_t off = 0;
    out[0] = 0;
    char *save = NULL;
    for (char *tok = strtok_r(dns, " ,\t", &save); tok; tok = strtok_r(NULL, " ,\t", &save)) {
        int n = snprintf(out + off, sizeof(out) - off, "nameserver %s\n", tok);
        if (n < 0 || (size_t)n >= sizeof(out) - off) break;
        off += (size_t)n;
    }
    if (write_atomic("/tmp/resolv.conf", out, off, 0644) != 0)
        wlog("failed to write /tmp/resolv.conf: %s", strerror(errno));
}

static void apply_static_ip(const struct wifi_cfg *cfg)
{
    uint32_t ip_h = 0, mask_h = 0;
    if (ipv4_aton(cfg->ip, &ip_h) != 0 || ipv4_mask_host(cfg->netmask, &mask_h) != 0) {
        wlog("apply static ip: invalid ip/netmask %s/%s", cfg->ip, cfg->netmask);
        return;
    }
    if (mask_h == 0xFFFFFFFFu) {
        char *a1[] = { (char *)"ifconfig", (char *)P_IFACE, (char *)cfg->ip,
                       (char *)"netmask", (char *)cfg->netmask, (char *)"up", NULL };
        run_helper(P_IFCONFIG, a1);
    } else {
        uint32_t bcast_h = (ip_h & mask_h) | ~mask_h;
        struct in_addr ba;
        ba.s_addr = htonl(bcast_h);
        char bcast[32];
        inet_ntop(AF_INET, &ba, bcast, sizeof(bcast));
        char *a1[] = { (char *)"ifconfig", (char *)P_IFACE, (char *)cfg->ip,
                       (char *)"netmask", (char *)cfg->netmask,
                       (char *)"broadcast", bcast, (char *)"up", NULL };
        run_helper(P_IFCONFIG, a1);
    }
    char *a2[] = { (char *)"route", (char *)"del", (char *)"default", NULL };
    run_helper(P_ROUTE, a2);
    if (cfg->gateway[0]) {
        char *a3[] = { (char *)"route", (char *)"add", (char *)"default",
                       (char *)"gw", (char *)cfg->gateway,
                       (char *)"dev", (char *)P_IFACE, NULL };
        run_helper(P_ROUTE, a3);
    }
    resolv_write_servers(cfg);
    wlog("applied static IPv4 %s netmask %s gateway %s dns '%s'",
         cfg->ip, cfg->netmask, cfg->gateway[0] ? cfg->gateway : "-",
         cfg->dns[0] ? cfg->dns : (cfg->gateway[0] ? cfg->gateway : "-"));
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
    wlog("applied config (%s): ssid='%.*s' key_mgmt=%s psk=%s%s hidden=%d ip_mode=%s%s%s",
         why, cfg->ssid_len, cfg->ssid, cfg->key_mgmt,
         strcmp(cfg->key_mgmt, "NONE") == 0 ? "none" : (cfg->psk_hex ? "hex" : "passphrase"),
         "", cfg->hidden, cfg->ip_mode == IP_MODE_STATIC ? "static" : "dhcp",
         cfg->ip_mode == IP_MODE_STATIC ? " ip=" : "", cfg->ip_mode == IP_MODE_STATIC ? cfg->ip : "");
    return 0;
}

/* Header-only wpa_supplicant.conf (no network block) for unconfigured /
 * rejected cfg: wpa_supplicant still runs so Web can scan nearby SSIDs. */
static int apply_scan_only(void)
{
    char buf[512];
    int n = render_wpa_conf_buf(NULL, buf, sizeof(buf));
    if (n < 0) return -1;
    if (write_atomic(P_WPACONF, buf, (size_t)n, 0600) != 0) {
        wlog("failed to write %s: %s", P_WPACONF, strerror(errno));
        return -1;
    }
    return 0;
}

static int generate_local_mac(char out[18])
{
    unsigned char b[6];
    int ok = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        size_t got = 0;
        while (got < sizeof(b)) {
            ssize_t r = read(fd, b + got, sizeof(b) - got);
            if (r > 0) got += (size_t)r;
            else if (r < 0 && errno == EINTR) continue;
            else break;
        }
        if (got == sizeof(b)) ok = 1;
        close(fd);
    }
    if (!ok) {
        uint64_t x = (uint64_t)now_ms() ^ ((uint64_t)getpid() << 32) ^ (uint64_t)time(NULL);
        for (size_t i = 0; i < sizeof(b); i++) {
            x = x * 6364136223846793005ULL + 1442695040888963407ULL;
            b[i] = (unsigned char)(x >> 56);
        }
    }
    b[0] = (unsigned char)((b[0] & 0xFC) | 0x02); /* locally administered unicast */
    iface_mac_format(b, out);
    return 0;
}

/* Fixed default MAC persisted in userdata; a custom mac= in wifi.cfg overrides it. */
static int load_or_create_auto_mac(char *out, size_t outsz)
{
    unsigned char raw[64];
    size_t len = 0;
    if (read_file(P_MACFILE, raw, sizeof(raw) - 1, &len) >= 0) {
        raw[len] = 0;
        char *s = (char *)raw;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        size_t l = strlen(s);
        while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '\r' || s[l - 1] == '\n'))
            s[--l] = 0;
        unsigned char tmp[6];
        char norm[18];
        if (parse_mac_text(s, tmp, norm, sizeof(norm)) == 0) {
            snprintf(out, outsz, "%s", norm);
            return 0;
        }
        wlog("ignoring invalid fixed MAC file %s", P_MACFILE);
    }
    char mac[18];
    generate_local_mac(mac);
    snprintf(out, outsz, "%s", mac);
    char line[20];
    int n = snprintf(line, sizeof(line), "%s\n", mac);
    if (write_atomic(P_MACFILE, line, (size_t)n, 0644) != 0) {
        wlog("WARN: cannot persist auto fixed WiFi MAC %s to %s: %s",
             mac, P_MACFILE, strerror(errno));
    } else {
        wlog("generated auto fixed WiFi MAC %s saved to %s", mac, P_MACFILE);
    }
    return 0;
}

static int send_gratuitous_arp(const char *ip_str, unsigned short oper)
{
    struct in_addr ip;
    if (!ip_str || inet_pton(AF_INET, ip_str, &ip) != 1 || ip.s_addr == 0) return -1;
    unsigned char mac[6];
    if (iface_mac_get(mac) != 0) return -1;
    unsigned int ifidx = if_nametoindex(P_IFACE);
    if (!ifidx) { errno = ENODEV; return -1; }
    int fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ARP));
    if (fd < 0) return -1;
    unsigned char frame[14 + sizeof(struct arp_probe_pkt)];
    memset(frame, 0, sizeof(frame));
    memset(frame, 0xFF, 6);
    memcpy(frame + 6, mac, 6);
    frame[12] = 0x08;
    frame[13] = 0x06;
    struct arp_probe_pkt *ap = (struct arp_probe_pkt *)(frame + 14);
    ap->htype = htons(ARPHRD_ETHER);
    ap->ptype = htons(ETH_P_IP);
    ap->hlen = 6;
    ap->plen = 4;
    ap->oper = htons(oper);
    memcpy(ap->sha, mac, 6);
    memcpy(ap->spa, &ip.s_addr, 4);
    if (oper == ARPOP_REPLY) memset(ap->tha, 0xFF, 6);
    memcpy(ap->tpa, &ip.s_addr, 4);
    struct sockaddr_ll tx;
    memset(&tx, 0, sizeof(tx));
    tx.sll_family = AF_PACKET;
    tx.sll_protocol = htons(ETH_P_ARP);
    tx.sll_ifindex = (int)ifidx;
    tx.sll_halen = 6;
    memset(tx.sll_addr, 0xFF, 6);
    ssize_t w = sendto(fd, frame, sizeof(frame), 0, (struct sockaddr *)&tx, sizeof(tx));
    int e = errno;
    close(fd);
    if (w < 0) { errno = e; return -1; }
    return 0;
}

/* Some AIC8800 firmware builds drop incoming broadcast ARP while the station
 * is in power save, so LAN clients cannot resolve the device until it speaks
 * first.  Announce the current IPv4 address periodically (and immediately
 * after DHCP/static setup) so clients pick up our MAC and can reach webd. */
static void maybe_send_gratuitous_arp(long long now)
{
    char ip[40] = "", mask[40] = "";
    int up = 0;
    status_iface_ipv4(ip, sizeof(ip), mask, sizeof(mask), &up);
    if (!up || !ip[0] || strcmp(ip, "0.0.0.0") == 0) {
        g_arp_ip[0] = 0;
        g_arp_last_ms = 0;
        return;
    }
    if (!wpa_state_is_completed()) return;
    int changed = strcmp(ip, g_arp_ip) != 0;
    if (!changed && g_arp_last_ms && now - g_arp_last_ms < GRATUITOUS_ARP_INTERVAL_MS)
        return;
    int sent = send_gratuitous_arp(ip, ARPOP_REQUEST);
    if (sent != 0) sent = send_gratuitous_arp(ip, ARPOP_REPLY);
    if (sent == 0) {
        if (changed)
            wlog("WiFi IPv4 %s ready; announcing ARP on %s", ip, P_IFACE);
    } else if (changed) {
        wlog("failed to send gratuitous ARP for %s: %s", ip, strerror(errno));
    }
    snprintf(g_arp_ip, sizeof(g_arp_ip), "%s", ip);
    g_arp_last_ms = now;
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
    printf("VALID: ssid='%.*s' key_mgmt=%s psk=%s%s hidden=%d mac=%s ip_mode=%s",
           cfg.ssid_len, cfg.ssid, cfg.key_mgmt,
           strcmp(cfg.key_mgmt, "NONE") == 0 ? "none" : (cfg.psk_hex ? "hex" : "passphrase"),
           "", cfg.hidden, cfg.mac[0] ? cfg.mac : "auto",
           cfg.ip_mode == IP_MODE_STATIC ? "static" : "dhcp");
    if (cfg.ip_mode == IP_MODE_STATIC)
        printf(" ip=%s netmask=%s gateway=%s dns='%s' conflict_fallback=%d",
               cfg.ip, cfg.netmask, cfg.gateway, cfg.dns, cfg.conflict_fallback);
    printf("\n");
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
    env_set("WM_MACFILE", &P_MACFILE);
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
    env_set("WM_UI", &P_UI);
    env_set("WM_UI_SOCK", &P_UI_SOCK);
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
    g_have_cfg = 0;
    memset(&g_status_cfg, 0, sizeof(g_status_cfg));
    if (read_file(P_CFG, raw, sizeof(raw) - 1, &rlen) >= 0) {
        raw[rlen] = 0;
        struct wifi_cfg cfg;
        char err[128];
        int pr = parse_cfg(raw, rlen, &cfg, err, sizeof(err));
        if (pr == 1) {
            cur_cfg = cfg;
            have_cfg = 1;
            g_have_cfg = 1;
            g_status_cfg = cfg;
            wlog("loaded config %s: ssid='%.*s' key_mgmt=%s", P_CFG, cfg.ssid_len, cfg.ssid, cfg.key_mgmt);
            apply_cfg(&cur_cfg, P_CFG);
            iface_reset();
        } else if (pr == 0) {
            wlog("config %s unconfigured (no ssid); wpa_supplicant kept for WiFi scan", P_CFG);
            apply_scan_only();
        } else {
            wlog("config %s rejected: %s; wpa_supplicant kept for WiFi scan", P_CFG, err);
            apply_scan_only();
        }
    } else {
        wlog("cannot read config %s: %s; wpa_supplicant kept for WiFi scan", P_CFG, strerror(errno));
        apply_scan_only();
    }

    if (have_cfg && cur_cfg.mac[0]) {
        snprintf(g_desired_mac, sizeof(g_desired_mac), "%s", cur_cfg.mac);
        wlog("WiFi MAC source: custom %s", g_desired_mac);
    } else if (load_or_create_auto_mac(g_desired_mac, sizeof(g_desired_mac)) == 0) {
        wlog("WiFi MAC source: auto fixed %s", g_desired_mac);
    }

    int ui_fd = ui_listen();
    if (ui_fd >= 0) wlog("ui listening on %s (ui=%s)", P_UI_SOCK, P_UI);

    g_static_state = STATIC_ST_WAIT;
    g_static_conflict = 0;
    struct child wpa = { "wpa_supplicant", 0, 0 };
    struct child dhc = { "udhcpc", 0, 0 };
    while (!stop_flag) {
        long long now = now_ms();
        check_child(&wpa, now);
        check_child(&dhc, now);
        if (!stop_flag) {
            if (!iface_exists()) {
                g_mac_ready = 0;
                g_arp_ip[0] = 0;
                g_arp_last_ms = 0;
                wifi_hw_init(0);
            }
            if (iface_exists()) {
                ensure_iface_mac();
                /* Always keep wpa_supplicant alive (even unconfigured) so the
                 * Web UI can scan nearby SSIDs before the first connection. */
                start_wpa(&wpa, now);
                if (have_cfg) {
                    int is_static = cur_cfg.ip_mode == IP_MODE_STATIC;
                    int dhcp_needed = !is_static;
                    if (is_static && g_static_state == STATIC_ST_WAIT && wpa_state_is_completed()) {
                        int conflict = arp_probe_conflict(cur_cfg.ip);
                        g_static_conflict = (conflict == 1);
                        if (conflict == 1) {
                            if (cur_cfg.conflict_fallback) {
                                wlog("static IP %s conflict: falling back to DHCP for this run", cur_cfg.ip);
                                g_static_state = STATIC_ST_DHCP_FALLBACK;
                                iface_reset();
                                dhcp_needed = 1;
                            } else {
                                wlog("static IP %s conflict: conflict_fallback=0, forcing static IP", cur_cfg.ip);
                                g_static_state = STATIC_ST_APPLIED_CONFLICT;
                                iface_reset();
                                apply_static_ip(&cur_cfg);
                            }
                        } else {
                            if (conflict < 0)
                                wlog("static IP %s conflict probe unavailable; applying without check", cur_cfg.ip);
                            else
                                wlog("static IP %s conflict probe: address is free", cur_cfg.ip);
                            g_static_state = STATIC_ST_APPLIED;
                            apply_static_ip(&cur_cfg);
                        }
                    } else if (is_static && g_static_state == STATIC_ST_DHCP_FALLBACK) {
                        dhcp_needed = 1;
                    }
                    if (dhcp_needed) start_udhcpc(&dhc, now);
                }
                maybe_send_gratuitous_arp(now);
            }
        }
        g_wpa_pid = wpa.pid;
        g_dhc_pid = dhc.pid;
        if (ui_fd >= 0) {
            struct pollfd pfds[2];
            pfds[0].fd = ui_fd;
            pfds[0].events = POLLIN;
            pfds[0].revents = 0;
            int nfds = 1;
            if (scan_mon_fd >= 0) {
                pfds[1].fd = scan_mon_fd;
                pfds[1].events = POLLIN;
                pfds[1].revents = 0;
                nfds = 2;
            }
            int pr = poll(pfds, (nfds_t)nfds, (int)POLL_MS);
            if (pr > 0) {
                if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLERR | POLLHUP)))
                    scan_mon_drain();
                if (pfds[0].revents & POLLIN) {
                    int cfd = accept(ui_fd, NULL, NULL);
                    if (cfd >= 0) {
                        ui_handle_client(cfd);
                        close(cfd);
                    }
                }
            }
        } else {
            sleep_ms(POLL_MS);
        }
    }

    scan_mon_close();
    if (ui_fd >= 0) {
        close(ui_fd);
        unlink(P_UI_SOCK);
    }
    wlog("stopping (signal)");
    kill_proc(&dhc);
    kill_proc(&wpa);
    wlog("wifi-manage exited");
    return 0;
}
