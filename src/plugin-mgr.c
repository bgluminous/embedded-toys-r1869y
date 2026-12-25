/* plugin-mgr: R1869Y plugin manager.
 *
 * Scans local .xil packages (/mnt/userdata/plugins) and stages each
 * /tmp/plugins/<name>/ (tmpfs), supervises it, and reloads/rolls back when
 * requested. Legacy directory plugins and U-disk package scanning are removed.
 * Each plugin gets a cache/temp dir /mnt/userdata/cache/<id> (TMPDIR,
 * PLUGIN_CACHE, PLUGIN_TMPDIR) with a 128 KiB quota enforced by pruning
 * oldest files; plugins may also use RAM depending on their design.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include <unistd.h>

/* Mark Adler's public-domain-style zlib-licensed puff.c (raw DEFLATE decoder). */
#include "puff.h"
#include "puff.c"

#define IMG_PATH       "/mnt/userdata/usbdisk.img"
#define PKG_LOCAL_DIR  "/mnt/userdata/plugins"
#define PKG_INBOX      "/mnt/userdata/plugins/.incoming.tmp"
#define PKG_CFG_TMP    "/mnt/userdata/plugins/.cfg.incoming.tmp"
#define WEB_CFG_MAX    8192
#define STATE_PATH     "/mnt/userdata/srv/plugin-mgr.state"
#define CTL_SOCK       "/tmp/run/plugin-mgr.sock"
#define PLUG_DIR       "/tmp/plugins"
#define OLD_DIR        "/tmp/plugins/.old"
#define CACHE_ROOT     "/mnt/userdata/cache"
#define PLUGIN_CACHE_MAX (128 * 1024)
#define LOG_PATH       "/tmp/log/plugin-mgr.log"
#define PKG_MAGIC      "XIL1869Y"
#define PKG_VERSION    1
#define PKG_SYSTEM     "R1869Y"
#define PKG_SUFFIX     ".xil"
#define PKG_HDR_SIZE   128
#define PKG_MAX_SIZE   (2 * 1024 * 1024)
#define PKG_MAX_MANIFEST 16384
#define PKG_CACHE_N    16
#define CFG_MAX_SIZE   (128 * 1024)
#define MAX_PLUGINS    16
#define MAX_HASHES     40
#define MAX_FILES      64
#define MAX_CFG        (16 * 1024)
#define MAX_STATE      32
#define POLL_MS        2000
#define CTL_TICK_MS    200

static volatile sig_atomic_t g_stop = 0;
static void on_stop(int s) { (void)s; g_stop = 1; }

/* ------------------------------------------------------------------ */
/* logging / time helpers                                              */
/* ------------------------------------------------------------------ */
static void sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {
        if (g_stop) break;
    }
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void logmsg(const char *fmt, ...)
{
    char buf[600];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 3) n = sizeof(buf) - 3;
    buf[n++] = '\n';
    int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)!write(fd, buf, (size_t)n);
        close(fd);
    }
}

/* ------------------------------------------------------------------ */
/* filesystem helpers                                                  */
/* ------------------------------------------------------------------ */
static void mkdir_p(const char *path, mode_t mode)
{
    char tmp[400];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len && tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    mkdir(tmp, mode);
}

static int dir_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int rm_rf(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                char child[400];
                snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
    return 0;
}

static void plugin_cache_path(const char *id, char *path, size_t psz)
{
    snprintf(path, psz, CACHE_ROOT "/%s", id);
}

static void plugin_cache_prepare(const char *id)
{
    if (!id || !*id) return;
    mkdir_p(CACHE_ROOT, 0755);
    char path[160];
    plugin_cache_path(id, path, sizeof(path));
    mkdir_p(path, 0755);
}

static void plugin_cache_remove(const char *id)
{
    if (!id || !*id) return;
    char path[160];
    plugin_cache_path(id, path, sizeof(path));
    rm_rf(path);
}

struct cache_ent {
    char path[420];
    unsigned long long size;
    time_t mtime;
};

static void cache_collect(const char *dir, int depth, struct cache_ent *arr, int *n,
                          int max, unsigned long long *total)
{
    if (depth > 8) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[400];
        int k = snprintf(child, sizeof(child), "%s/%s", dir, de->d_name);
        if (k < 0 || (size_t)k >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            cache_collect(child, depth + 1, arr, n, max, total);
        } else if (S_ISREG(st.st_mode)) {
            *total += (unsigned long long)st.st_size;
            if (*n < max) {
                snprintf(arr[*n].path, sizeof(arr[*n].path), "%s", child);
                arr[*n].size = (unsigned long long)st.st_size;
                arr[*n].mtime = st.st_mtime;
                (*n)++;
            }
        }
    }
    closedir(d);
}

static int cache_ent_cmp(const void *pa, const void *pb)
{
    const struct cache_ent *a = (const struct cache_ent *)pa;
    const struct cache_ent *b = (const struct cache_ent *)pb;
    if (a->mtime < b->mtime) return -1;
    if (a->mtime > b->mtime) return 1;
    return strcmp(a->path, b->path);
}

static void plugin_cache_enforce(const char *id)
{
    char path[160];
    plugin_cache_path(id, path, sizeof(path));
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    struct cache_ent *ents = calloc(256, sizeof(*ents));
    if (!ents) return;
    int n = 0;
    unsigned long long total = 0;
    cache_collect(path, 0, ents, &n, 256, &total);
    if (total <= PLUGIN_CACHE_MAX) { free(ents); return; }
    if (n > 1) qsort(ents, (size_t)n, sizeof(*ents), cache_ent_cmp);
    unsigned long long before = total;
    int removed = 0;
    for (int i = 0; i < n && total > PLUGIN_CACHE_MAX; i++) {
        if (unlink(ents[i].path) == 0) {
            total = total > ents[i].size ? total - ents[i].size : 0;
            removed++;
        }
    }
    logmsg("plugin %s: cache quota %d KiB exceeded (%llu B), removed %d oldest file(s), now %llu B",
           id, PLUGIN_CACHE_MAX / 1024, before, removed, total);
    free(ents);
}

/* ------------------------------------------------------------------ */
/* SHA-256                                                             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t buf[64];
    size_t blen;
} sha256_ctx;

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
#define ROR32(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR32(w[i-15],7) ^ ROR32(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = ROR32(w[i-2],17) ^ ROR32(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=c->h[0], b=c->h[1], cc=c->h[2], d=c->h[3], e=c->h[4], f=c->h[5], g=c->h[6], h=c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROR32(e,6) ^ ROR32(e,11) ^ ROR32(e,25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ROR32(a,2) ^ ROR32(a,13) ^ ROR32(a,22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=cc; cc=b; b=a; a=t1+t2;
    }
    c->h[0]+=a; c->h[1]+=b; c->h[2]+=cc; c->h[3]+=d; c->h[4]+=e; c->h[5]+=f; c->h[6]+=g; c->h[7]+=h;
}

static void sha256_init(sha256_ctx *c)
{
    c->h[0]=0x6a09e667; c->h[1]=0xbb67ae85; c->h[2]=0x3c6ef372; c->h[3]=0xa54ff53a;
    c->h[4]=0x510e527f; c->h[5]=0x9b05688c; c->h[6]=0x1f83d9ab; c->h[7]=0x5be0cd19;
    c->total = 0; c->blen = 0;
}

static void sha256_block_raw(sha256_ctx *c, const uint8_t *p)
{
    c->total += 64;
    sha256_block(c, p);
}

static void sha256_update(sha256_ctx *c, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len) {
        if (c->blen == 0 && len >= 64) {
            sha256_block_raw(c, p);
            p += 64; len -= 64;
            continue;
        }
        size_t n = 64 - c->blen;
        if (n > len) n = len;
        memcpy(c->buf + c->blen, p, n);
        c->blen += n; p += n; len -= n;
        c->total += n;
        if (c->blen == 64) { sha256_block(c, c->buf); c->blen = 0; }
    }
}

static void sha256_final(sha256_ctx *c, char out_hex[65])
{
    uint64_t bits = c->total * 8;
    uint8_t pad[72];
    size_t padlen = (c->blen < 56) ? (56 - c->blen) : (120 - c->blen);
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (int i = 0; i < 8; i++) pad[padlen + i] = (uint8_t)(bits >> (56 - i * 8));
    sha256_update(c, pad, padlen + 8);
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        uint32_t v = c->h[i];
        for (int j = 0; j < 4; j++) {
            uint8_t b = (uint8_t)(v >> (24 - j * 8));
            out_hex[i*8 + j*2] = hx[b >> 4];
            out_hex[i*8 + j*2 + 1] = hx[b & 15];
        }
    }
    out_hex[64] = 0;
}

/* ------------------------------------------------------------------ */
/* FAT12/16/32 read-only filesystem                                    */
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
    long long part_off;
    unsigned bps, spc, nfats, rootent, fatsz, total;
    unsigned rootclus;
    int type;
    long long first_fat, root_start, data_start;
    unsigned clusters;
    unsigned hint;           /* next-free cluster hint for FAT writer */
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
        *next = v; return 0;
    } else if (fs->type == 16) {
        long long off = fs->part_off + (long long)fs->first_fat * fs->bps + (long long)cluster * 2;
        unsigned char b[2];
        if (pread_full(fs->fd, b, 2, off) < 0) return -1;
        unsigned v = rd16(b);
        if (v >= 0xFFF8) { *next = 0xFFFFFFFFu; return 0; }
        *next = v; return 0;
    }
    long long off = fs->part_off + (long long)fs->first_fat * fs->bps + (long long)cluster * 4;
    unsigned char b[4];
    if (pread_full(fs->fd, b, 4, off) < 0) return -1;
    unsigned v = rd32(b) & 0x0FFFFFFFu;
    if (v >= 0x0FFFFFF8u) { *next = 0xFFFFFFFFu; return 0; }
    *next = v; return 0;
}

static int bpb_parse(const unsigned char *b, struct fatfs *fs, long long part_off)
{
    if (b[0] != 0xEB && b[0] != 0xE9) return -1;
    unsigned bps = rd16(b + 11), spc = b[13], res = rd16(b + 14), nf = b[16];
    unsigned rootent = rd16(b + 17), tot = rd16(b + 19), fatsz = rd16(b + 22);
    if (tot == 0) tot = rd32(b + 32);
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

static int fat_mount(int fd, struct fatfs *fs)
{
    unsigned char sec[512];
    if (pread_full(fd, sec, 512, 0) < 0) return -1;
    if (sec[510] != 0x55 || sec[511] != 0xAA) return -1;
    if (bpb_parse(sec, fs, 0) == 0) { fs->fd = fd; return 0; }
    for (int i = 0; i < 4; i++) {
        const unsigned char *e = sec + 446 + i * 16;
        unsigned ptype = e[4], lba = rd32(e + 8), psize = rd32(e + 12);
        if (!lba || !psize) continue;
        if (ptype == 0x01 || ptype == 0x04 || ptype == 0x06 || ptype == 0x0B || ptype == 0x0C || ptype == 0x0E) {
            unsigned char vbr[512];
            if (pread_full(fd, vbr, 512, (long long)lba * 512) < 0) continue;
            if (vbr[510] != 0x55 || vbr[511] != 0xAA) continue;
            if (bpb_parse(vbr, fs, (long long)lba * 512) != 0) continue;
            fs->fd = fd;
            return 0;
        }
    }
    return -1;
}

struct dent {
    char name[64];
    unsigned char attr;
    unsigned size;
    unsigned clus;
    unsigned short mdate, mtime;
};

static int fat_dir_bytes(struct fatfs *fs, unsigned dirclus, unsigned char *buf, size_t maxlen, size_t *outlen)
{
    size_t len = 0;
    unsigned cl = dirclus;
    if (dirclus == 0 && fs->type != 32) {
        size_t n = (size_t)fs->rootent * 32;
        if (n > maxlen) n = maxlen;
        if (pread_full(fs->fd, buf, n, fs->part_off + fs->root_start * fs->bps) < 0) return -1;
        *outlen = n;
        return 0;
    }
    if (cl == 0 && fs->type == 32) cl = fs->rootclus;
    size_t clbytes = (size_t)fs->spc * fs->bps;
    int guard = 0;
    while (cl >= 2 && cl < fs->clusters + 2 && len < maxlen) {
        size_t n = clbytes;
        if (len + n > maxlen) n = maxlen - len;
        long long off = fs->part_off + (fs->data_start + (long long)(cl - 2) * fs->spc) * fs->bps;
        if (pread_full(fs->fd, buf + len, n, off) < 0) return -1;
        len += n;
        unsigned nxt;
        if (fat_next(fs, cl, &nxt) < 0) break;
        if (nxt == 0xFFFFFFFFu) break;
        cl = nxt;
        if (++guard > 2000) break;
    }
    *outlen = len;
    return 0;
}

static int fat_list_dir(struct fatfs *fs, unsigned dirclus, struct dent *out, int maxout)
{
    unsigned char *buf = malloc(65536);
    if (!buf) return 0;
    size_t len = 0;
    if (fat_dir_bytes(fs, dirclus, buf, 65536, &len) != 0) { free(buf); return 0; }
    int count = 0, lfn_max = 0, lfn_ok = 0;
    static unsigned short chunks[20][13];
    for (size_t off = 0; off + 32 <= len; off += 32) {
        unsigned char *e = buf + off;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) { lfn_ok = 0; lfn_max = 0; continue; }
        unsigned attr = e[11];
        if (attr == 0x0F) {
            int seq = e[0] & 0x1F;
            if (seq >= 1 && seq <= 20) {
                if (e[0] & 0x40) lfn_max = seq;
                int k = 0;
                for (int q = 0; q < 5; q++) chunks[seq-1][k++] = (unsigned short)rd16(e + 1 + q*2);
                for (int q = 0; q < 6; q++) chunks[seq-1][k++] = (unsigned short)rd16(e + 14 + q*2);
                for (int q = 0; q < 2; q++) chunks[seq-1][k++] = (unsigned short)rd16(e + 28 + q*2);
                lfn_ok = 1;
            }
            continue;
        }
        if (attr & 0x08) { lfn_ok = 0; lfn_max = 0; continue; }
        char nm[64];
        nm[0] = 0;
        if (lfn_ok && lfn_max > 0) {
            int k = 0;
            for (int s = 0; s < lfn_max && k < (int)sizeof(nm) - 1; s++) {
                for (int q = 0; q < 13 && k < (int)sizeof(nm) - 1; q++) {
                    unsigned short c = chunks[s][q];
                    if (c == 0 || c == 0xFFFF) goto lfn_done;
                    if (c == '/' || c == '\\') c = '_';
                    nm[k++] = (c >= 32 && c < 127) ? (char)c : '_';
                }
            }
lfn_done:
            nm[k] = 0;
        }
        if (!nm[0]) {
            int k = 0;
            int lowbase = (e[12] & 0x08) != 0, lowext = (e[12] & 0x10) != 0;
            for (int i = 0; i < 8; i++) {
                if (e[i] == ' ') continue;
                char c = (e[i] == 0x05) ? (char)0xE5 : (char)e[i];
                if (lowbase && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                nm[k++] = c;
            }
            int extlen = 0;
            for (int i = 8; i < 11; i++) if (e[i] != ' ') extlen++;
            if (extlen) {
                nm[k++] = '.';
                for (int i = 8; i < 11; i++) {
                    if (e[i] == ' ') continue;
                    char c = (char)e[i];
                    if (lowext && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                    nm[k++] = c;
                }
            }
            nm[k] = 0;
        }
        lfn_ok = 0; lfn_max = 0;
        if (!strcmp(nm, ".") || !strcmp(nm, "..")) continue;
        if (count < maxout) {
            struct dent *d = &out[count++];
            memset(d, 0, sizeof(*d));
            snprintf(d->name, sizeof(d->name), "%s", nm);
            d->attr = attr;
            d->size = rd32(e + 28);
            d->mtime = (unsigned short)rd16(e + 22);
            d->mdate = (unsigned short)rd16(e + 24);
            unsigned cl = rd16(e + 26);
            if (fs->type == 32) cl |= (rd32(e + 20) & 0xFFFFu) << 16;
            d->clus = cl;
        }
    }
    free(buf);
    return count;
}

static int fat_read_alloc(struct fatfs *fs, const struct dent *d, unsigned char *out, size_t maxout, size_t *outlen)
{
    unsigned size = d->size;
    if (size > maxout) return -1;
    if (size == 0) { *outlen = 0; return 0; }
    size_t got = 0, clbytes = (size_t)fs->spc * fs->bps;
    unsigned cl = d->clus;
    int guard = 0;
    while (got < size) {
        if (cl < 2 || cl >= fs->clusters + 2) return -1;
        long long off = fs->part_off + (fs->data_start + (long long)(cl - 2) * fs->spc) * fs->bps;
        size_t chunk = size - got;
        if (chunk > clbytes) chunk = clbytes;
        if (pread_full(fs->fd, out + got, chunk, off) < 0) return -1;
        got += chunk;
        if (got < size) {
            unsigned n;
            if (fat_next(fs, cl, &n) < 0 || n == 0xFFFFFFFFu) return -1;
            cl = n;
        }
        if (++guard > 200000) return -1;
    }
    *outlen = got;
    return 0;
}

/* ------------------------------------------------------------------ */
/* minimal FAT12/16/32 writer for plugin data sync and U-disk cfg init */
/* ------------------------------------------------------------------ */
static int write_all_buf(int fd, const unsigned char *buf, size_t len);

struct fatw_loc {
    int found;
    size_t lfn_start;
    size_t short_idx;
    unsigned char attr;
    unsigned cluster;
    unsigned size;
    char name[64];
};

static int fatw_name_ok(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n > 63) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7e) return 0;
        if (strchr("\"/\\:*?<>|", c)) return 0;
    }
    return 1;
}

static int pwrite_full(int fd, const void *buf, size_t n, long long off)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t done = 0;
    while (done < n) {
        ssize_t w = pwrite(fd, p + done, n - done, (off_t)(off + done));
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        if (w == 0) return -1;
        done += (size_t)w;
    }
    return 0;
}

static unsigned fatw_get(struct fatfs *fs, unsigned cl)
{
    if (cl < 2 || cl >= fs->clusters + 2) return 0;
    long long base = fs->part_off + (long long)fs->first_fat * fs->bps;
    if (fs->type == 12) {
        unsigned char b[2];
        long long off = base + cl + cl / 2;
        if (pread_full(fs->fd, b, 2, off) < 0) return 0;
        unsigned v = rd16(b);
        return (cl & 1) ? (v >> 4) : (v & 0xFFF);
    } else if (fs->type == 16) {
        unsigned char b[2];
        if (pread_full(fs->fd, b, 2, base + (long long)cl * 2) < 0) return 0;
        return rd16(b);
    } else {
        unsigned char b[4];
        if (pread_full(fs->fd, b, 4, base + (long long)cl * 4) < 0) return 0;
        return rd32(b) & 0x0FFFFFFFu;
    }
}

static int fatw_set(struct fatfs *fs, unsigned cl, unsigned val)
{
    if (cl < 2 || cl >= fs->clusters + 2) return -1;
    for (unsigned copy = 0; copy < fs->nfats; copy++) {
        long long base = fs->part_off + (long long)(fs->first_fat + copy * fs->fatsz) * fs->bps;
        if (fs->type == 12) {
            long long off = base + cl + cl / 2;
            unsigned char b[2];
            if (pread_full(fs->fd, b, 2, off) < 0) return -1;
            unsigned v = rd16(b);
            if (cl & 1) v = (v & 0x000F) | ((val & 0x0FFF) << 4);
            else v = (v & 0xF000) | (val & 0x0FFF);
            b[0] = (unsigned char)(v & 0xFF);
            b[1] = (unsigned char)(v >> 8);
            if (pwrite_full(fs->fd, b, 2, off) < 0) return -1;
        } else if (fs->type == 16) {
            unsigned char b[2] = { (unsigned char)(val & 0xFF), (unsigned char)((val >> 8) & 0xFF) };
            if (pwrite_full(fs->fd, b, 2, base + (long long)cl * 2) < 0) return -1;
        } else {
            long long off = base + (long long)cl * 4;
            unsigned char b[4];
            if (pread_full(fs->fd, b, 4, off) < 0) return -1;
            unsigned old = rd32(b);
            unsigned nv = (old & 0xF0000000u) | (val & 0x0FFFFFFFu);
            b[0] = (unsigned char)(nv & 0xFF);
            b[1] = (unsigned char)((nv >> 8) & 0xFF);
            b[2] = (unsigned char)((nv >> 16) & 0xFF);
            b[3] = (unsigned char)((nv >> 24) & 0xFF);
            if (pwrite_full(fs->fd, b, 4, off) < 0) return -1;
        }
    }
    return 0;
}

static unsigned fatw_eoc(struct fatfs *fs)
{
    return fs->type == 12 ? 0xFFFu : (fs->type == 16 ? 0xFFFFu : 0x0FFFFFFFu);
}

static unsigned fatw_alloc(struct fatfs *fs)
{
    if (fs->hint < 2 || fs->hint >= fs->clusters + 2) fs->hint = 2;
    unsigned start = fs->hint;
    for (unsigned n = 0; n < fs->clusters; n++) {
        unsigned cl = start + n;
        if (cl >= fs->clusters + 2) cl -= fs->clusters;
        if (fatw_get(fs, cl) == 0) {
            if (fatw_set(fs, cl, fatw_eoc(fs)) != 0) return 0;
            fs->hint = cl + 1;
            if (fs->hint >= fs->clusters + 2) fs->hint = 2;
            return cl;
        }
    }
    return 0;
}

static void fatw_free_chain(struct fatfs *fs, unsigned cl)
{
    int guard = 0;
    while (cl >= 2 && cl < fs->clusters + 2 && guard++ < 100000) {
        unsigned next = fatw_get(fs, cl);
        fatw_set(fs, cl, 0);
        if (next >= 0x0FFFFFF8u || next == 0) break;
        cl = next;
    }
}

static long long fatw_cluster_off(struct fatfs *fs, unsigned cl)
{
    return fs->part_off + (fs->data_start + (long long)(cl - 2) * fs->spc) * fs->bps;
}

static size_t fatw_clbytes(struct fatfs *fs)
{
    return (size_t)fs->spc * fs->bps;
}

static int fatw_zero_cluster(struct fatfs *fs, unsigned cl)
{
    size_t n = fatw_clbytes(fs);
    unsigned char *z = calloc(1, n);
    if (!z) return -1;
    int rc = pwrite_full(fs->fd, z, n, fatw_cluster_off(fs, cl));
    free(z);
    return rc;
}

static unsigned fatw_write_data(struct fatfs *fs, const unsigned char *data, size_t len)
{
    if (len == 0) return 0;
    size_t clbytes = fatw_clbytes(fs);
    unsigned char *clbuf = malloc(clbytes);
    if (!clbuf) return 0;
    unsigned first = 0, prev = 0;
    size_t off = 0;
    while (off < len) {
        unsigned cl = fatw_alloc(fs);
        if (!cl) {
            free(clbuf);
            if (first) fatw_free_chain(fs, first);
            return 0;
        }
        if (!first) first = cl;
        if (prev) fatw_set(fs, prev, cl);
        size_t chunk = len - off;
        if (chunk > clbytes) chunk = clbytes;
        memset(clbuf, 0, clbytes);
        memcpy(clbuf, data + off, chunk);
        if (pwrite_full(fs->fd, clbuf, clbytes, fatw_cluster_off(fs, cl)) != 0) {
            free(clbuf);
            fatw_free_chain(fs, first);
            return 0;
        }
        off += chunk;
        prev = cl;
    }
    free(clbuf);
    return first;
}

static unsigned fatw_dir_cluster(struct fatfs *fs, unsigned dclus)
{
    if (dclus == 0 && fs->type == 32) return fs->rootclus;
    return dclus;
}

static int fatw_dir_load(struct fatfs *fs, unsigned dclus, unsigned char **out, size_t *outlen)
{
    size_t clbytes = fatw_clbytes(fs);
    if (fs->type != 32 && dclus == 0) {
        size_t len = (size_t)fs->rootent * 32;
        unsigned char *buf = malloc(len ? len : 32);
        if (!buf) return -1;
        if (pread_full(fs->fd, buf, len, fs->part_off + fs->root_start * fs->bps) < 0) {
            free(buf);
            return -1;
        }
        *out = buf;
        *outlen = len;
        return 0;
    }
    unsigned cl = fatw_dir_cluster(fs, dclus);
    size_t cap = clbytes * 4, len = 0;
    unsigned char *buf = malloc(cap);
    if (!buf) return -1;
    int guard = 0;
    while (cl >= 2 && cl < fs->clusters + 2 && guard++ < 256) {
        if (len + clbytes > cap) {
            size_t ncap = cap * 2;
            unsigned char *nb = realloc(buf, ncap);
            if (!nb) { free(buf); return -1; }
            buf = nb;
            cap = ncap;
        }
        if (pread_full(fs->fd, buf + len, clbytes, fatw_cluster_off(fs, cl)) < 0) {
            free(buf);
            return -1;
        }
        len += clbytes;
        unsigned next = fatw_get(fs, cl);
        if (next >= 0x0FFFFFF8u || next == 0) break;
        cl = next;
    }
    *out = buf;
    *outlen = len;
    return 0;
}

static int fatw_dir_store(struct fatfs *fs, unsigned dclus, const unsigned char *buf, size_t len)
{
    size_t clbytes = fatw_clbytes(fs);
    if (fs->type != 32 && dclus == 0) {
        size_t max = (size_t)fs->rootent * 32;
        if (len > max) len = max;
        return pwrite_full(fs->fd, buf, len, fs->part_off + fs->root_start * fs->bps);
    }
    unsigned cl = fatw_dir_cluster(fs, dclus);
    size_t off = 0;
    int guard = 0;
    while (off < len && cl >= 2 && cl < fs->clusters + 2 && guard++ < 256) {
        size_t chunk = len - off;
        if (chunk > clbytes) chunk = clbytes;
        if (pwrite_full(fs->fd, buf + off, chunk, fatw_cluster_off(fs, cl)) != 0) return -1;
        off += chunk;
        if (off < len) {
            unsigned next = fatw_get(fs, cl);
            if (next >= 0x0FFFFFF8u || next == 0) return -1;
            cl = next;
        }
    }
    return off >= len ? 0 : -1;
}

static int fatw_dir_extend(struct fatfs *fs, unsigned dclus, unsigned char **buf, size_t *len)
{
    size_t clbytes = fatw_clbytes(fs);
    if (fs->type != 32 && dclus == 0) return -1;
    unsigned cl = fatw_dir_cluster(fs, dclus), last = cl;
    int guard = 0;
    while (last >= 2 && last < fs->clusters + 2 && guard++ < 256) {
        unsigned next = fatw_get(fs, last);
        if (next >= 0x0FFFFFF8u || next == 0) break;
        last = next;
    }
    unsigned ncl = fatw_alloc(fs);
    if (!ncl) return -1;
    if (fatw_zero_cluster(fs, ncl) != 0) { fatw_free_chain(fs, ncl); return -1; }
    if (fatw_set(fs, last, ncl) != 0) { fatw_free_chain(fs, ncl); return -1; }
    unsigned char *nb = realloc(*buf, *len + clbytes);
    if (!nb) return -1;
    memset(nb + *len, 0, clbytes);
    *buf = nb;
    *len += clbytes;
    return 0;
}

static int fatw_dir_find_slots(struct fatfs *fs, unsigned dclus, unsigned char **buf, size_t *len,
                               int need, size_t *slot_out)
{
    for (;;) {
        int run = 0;
        size_t start = 0;
        for (size_t i = 0; i + 32 <= *len; i += 32) {
            unsigned char c = (*buf)[i];
            if (c == 0x00 || c == 0xE5) {
                if (run == 0) start = i;
                run++;
                if (run >= need) { *slot_out = start; return 0; }
            } else {
                run = 0;
            }
        }
        if (fatw_dir_extend(fs, dclus, buf, len) != 0) return -1;
    }
}

/* Parse directory buffer; if want != NULL, find matching entry. */
static int fatw_dir_scan(const unsigned char *buf, size_t len, const char *want,
                         struct fatw_loc *loc, unsigned char *short_out)
{
    static unsigned short chunks[20][13];
    int lfn_max = 0, lfn_ok = 0;
    size_t run = 0;
    int found = 0;
    for (size_t idx = 0, off = 0; off + 32 <= len; off += 32, idx++) {
        const unsigned char *e = buf + off;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) { lfn_ok = 0; lfn_max = 0; run = 0; continue; }
        unsigned attr = e[11];
        if (attr == 0x0F) {
            if (run == 0) run = idx;
            int seq = e[0] & 0x1F;
            if (seq >= 1 && seq <= 20) {
                if (e[0] & 0x40) lfn_max = seq;
                int k = 0;
                for (int q = 0; q < 5; q++) chunks[seq - 1][k++] = (unsigned short)rd16(e + 1 + q * 2);
                for (int q = 0; q < 6; q++) chunks[seq - 1][k++] = (unsigned short)rd16(e + 14 + q * 2);
                for (int q = 0; q < 2; q++) chunks[seq - 1][k++] = (unsigned short)rd16(e + 28 + q * 2);
                lfn_ok = 1;
            }
            continue;
        }
        if (attr & 0x08) { lfn_ok = 0; lfn_max = 0; run = 0; continue; }
        char nm[64];
        nm[0] = 0;
        if (lfn_ok && lfn_max > 0) {
            int k = 0;
            int stop = 0;
            for (int s = 0; s < lfn_max && !stop; s++) {
                for (int q = 0; q < 13; q++) {
                    unsigned short c = chunks[s][q];
                    if (c == 0 || c == 0xFFFF) { stop = 1; break; }
                    if (k < (int)sizeof(nm) - 1) nm[k++] = (c >= 32 && c < 127) ? (char)c : '_';
                }
            }
            nm[k] = 0;
        }
        if (!nm[0]) {
            int k = 0;
            int lowbase = (e[12] & 0x08) != 0, lowext = (e[12] & 0x10) != 0;
            for (int i = 0; i < 8; i++) {
                if (e[i] == ' ') continue;
                char c = (e[i] == 0x05) ? (char)0xE5 : (char)e[i];
                if (lowbase && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                if (k < (int)sizeof(nm) - 1) nm[k++] = c;
            }
            int extlen = 0;
            for (int i = 8; i < 11; i++) if (e[i] != ' ') extlen++;
            if (extlen) {
                if (k < (int)sizeof(nm) - 1) nm[k++] = '.';
                for (int i = 8; i < 11; i++) {
                    if (e[i] == ' ') continue;
                    char c = (char)e[i];
                    if (lowext && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                    if (k < (int)sizeof(nm) - 1) nm[k++] = c;
                }
            }
            nm[k] = 0;
        }
        if (want && loc) {
            if (strcasecmp(nm, want) == 0) {
                memset(loc, 0, sizeof(*loc));
                loc->found = 1;
                loc->lfn_start = run ? run : idx;
                loc->short_idx = idx;
                loc->attr = (unsigned char)attr;
                loc->cluster = rd16(e + 26);
                if (rd16(e + 20)) loc->cluster |= (unsigned)rd16(e + 20) << 16;
                loc->size = rd32(e + 28);
                snprintf(loc->name, sizeof(loc->name), "%s", nm);
                found = 1;
            }
        }
        if (short_out) memcpy(short_out, e, 11);
        lfn_ok = 0; lfn_max = 0; run = 0;
        if (want && found) return 1;
    }
    return found;
}

static int fatw_short_used(const unsigned char *buf, size_t len, const unsigned char short11[11])
{
    for (size_t off = 0; off + 32 <= len; off += 32) {
        const unsigned char *e = buf + off;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5) continue;
        if (e[11] == 0x0F || (e[11] & 0x08)) continue;
        if (memcmp(e, short11, 11) == 0) return 1;
    }
    return 0;
}

static void fatw_short11(const char *name, const unsigned char *buf, size_t len, unsigned char out[11])
{
    char base[16], ext[16];
    int bi = 0, ei = 0;
    const char *dot = strrchr(name, '.');
    size_t blen = dot ? (size_t)(dot - name) : strlen(name);
    const char *ep = dot ? dot + 1 : "";
    int lossy = 0;
    for (size_t i = 0; i < blen; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
        if (!(isalnum(c) || strchr("$%'-_@~`!(){}^#&", c))) { lossy = 1; continue; }
        if (bi < 8) base[bi++] = (char)c; else lossy = 1;
    }
    for (const char *p = ep; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
        if (!(isalnum(c) || strchr("$%'-_@~`!(){}^#&", c))) { lossy = 1; continue; }
        if (ei < 3) ext[ei++] = (char)c; else lossy = 1;
    }
    if (bi == 0) { lossy = 1; base[bi++] = 'F'; base[bi++] = 'I'; base[bi++] = 'L'; base[bi++] = 'E'; }
    memset(out, ' ', 11);
    for (int i = 0; i < bi; i++) out[i] = (unsigned char)base[i];
    for (int i = 0; i < ei; i++) out[8 + i] = (unsigned char)ext[i];
    if (!lossy && !fatw_short_used(buf, len, out)) return;
    for (int n = 1; n < 100; n++) {
        memset(out, ' ', 11);
        int k = 0;
        for (int i = 0; i < bi && k < 6; i++) out[k++] = (unsigned char)base[i];
        out[k++] = '~';
        char num[4];
        snprintf(num, sizeof(num), "%d", n);
        for (int i = 0; num[i] && k < 8; i++) out[k++] = (unsigned char)num[i];
        for (int i = 0; i < ei; i++) out[8 + i] = (unsigned char)ext[i];
        if (!fatw_short_used(buf, len, out)) return;
    }
}

static unsigned char fatw_lfn_csum(const unsigned char s11[11])
{
    unsigned char sum = 0;
    for (int i = 0; i < 11; i++) sum = (unsigned char)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + s11[i]);
    return sum;
}

static int fatw_dir_add(struct fatfs *fs, unsigned dclus, const char *name,
                        unsigned attr, unsigned cluster, unsigned size)
{
    if (!fatw_name_ok(name)) return -1;
    unsigned char *buf = NULL;
    size_t len = 0;
    if (fatw_dir_load(fs, dclus, &buf, &len) != 0) return -1;
    struct fatw_loc loc;
    if (fatw_dir_scan(buf, len, name, &loc, NULL)) { free(buf); return -1; }
    unsigned char s11[11];
    fatw_short11(name, buf, len, s11);
    int nlen = (int)strlen(name);
    int chunks = (nlen + 12) / 13;
    if (chunks < 1) chunks = 1;
    if (chunks > 20) { free(buf); return -1; }
    size_t slot = 0;
    if (fatw_dir_find_slots(fs, dclus, &buf, &len, chunks + 1, &slot) != 0) { free(buf); return -1; }
    unsigned char csum = fatw_lfn_csum(s11);
    for (int s = chunks; s >= 1; s--) {
        unsigned char *e = buf + slot + (size_t)(chunks - s) * 32;
        memset(e, 0, 32);
        e[0] = (unsigned char)(s | (s == chunks ? 0x40 : 0));
        e[11] = 0x0F;
        e[12] = 0;
        e[13] = csum;
        for (int k = 0; k < 13; k++) {
            int idx = (s - 1) * 13 + k;
            unsigned short v;
            if (idx < nlen) v = (unsigned char)name[idx];
            else if (idx == nlen) v = 0;
            else v = 0xFFFF;
            int o = (k < 5) ? (1 + k * 2) : ((k < 11) ? (14 + (k - 5) * 2) : (28 + (k - 11) * 2));
            e[o] = (unsigned char)(v & 0xFF);
            e[o + 1] = (unsigned char)(v >> 8);
        }
    }
    unsigned char *se = buf + slot + (size_t)chunks * 32;
    memset(se, 0, 32);
    memcpy(se, s11, 11);
    se[11] = (unsigned char)attr;
    se[12] = 0;
    se[20] = (unsigned char)((cluster >> 16) & 0xFF);
    se[21] = (unsigned char)((cluster >> 24) & 0xFF);
    se[26] = (unsigned char)(cluster & 0xFF);
    se[27] = (unsigned char)((cluster >> 8) & 0xFF);
    se[28] = (unsigned char)(size & 0xFF);
    se[29] = (unsigned char)((size >> 8) & 0xFF);
    se[30] = (unsigned char)((size >> 16) & 0xFF);
    se[31] = (unsigned char)((size >> 24) & 0xFF);
    int rc = fatw_dir_store(fs, dclus, buf, len);
    free(buf);
    return rc;
}

static int fatw_dir_update(struct fatfs *fs, unsigned dclus, const char *name,
                           unsigned cluster, unsigned size)
{
    unsigned char *buf = NULL;
    size_t len = 0;
    if (fatw_dir_load(fs, dclus, &buf, &len) != 0) return -1;
    struct fatw_loc loc;
    if (!fatw_dir_scan(buf, len, name, &loc, NULL)) { free(buf); return -1; }
    unsigned char *se = buf + loc.short_idx * 32;
    se[20] = (unsigned char)((cluster >> 16) & 0xFF);
    se[21] = (unsigned char)((cluster >> 24) & 0xFF);
    se[26] = (unsigned char)(cluster & 0xFF);
    se[27] = (unsigned char)((cluster >> 8) & 0xFF);
    se[28] = (unsigned char)(size & 0xFF);
    se[29] = (unsigned char)((size >> 8) & 0xFF);
    se[30] = (unsigned char)((size >> 16) & 0xFF);
    se[31] = (unsigned char)((size >> 24) & 0xFF);
    int rc = fatw_dir_store(fs, dclus, buf, len);
    free(buf);
    return rc;
}

static unsigned char *fatw_read_local(const char *path, size_t maxlen, size_t *outlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > maxlen) {
        close(fd);
        return NULL;
    }
    size_t sz = (size_t)st.st_size;
    unsigned char *buf = malloc(sz ? sz : 1);
    if (!buf) { close(fd); return NULL; }
    size_t got = 0;
    while (got < sz) {
        ssize_t n = read(fd, buf + got, sz - got);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != sz) { free(buf); return NULL; }
    *outlen = sz;
    return buf;
}

/* Open a FAT image read-write and mount it. */
static int fatw_open_rw_img(const char *img, struct fatfs *fs, int *out_fd)
{
    int fd = open(img, O_RDWR);
    if (fd < 0) return -1;
    if (fat_mount(fd, fs) != 0) { close(fd); return -1; }
    *out_fd = fd;
    return 0;
}

/* Write (create or replace) a file in a FAT image root, e.g. default <name>.cfg. */
static int fatw_root_write_file_img(const char *img, const char *name, const unsigned char *data, size_t len)
{
    struct fatfs fs;
    int fd = -1;
    if (fatw_open_rw_img(img, &fs, &fd) != 0) return -1;
    unsigned char *buf = NULL;
    size_t blen = 0;
    struct fatw_loc loc;
    int found = 0;
    if (fatw_dir_load(&fs, 0, &buf, &blen) == 0) {
        found = fatw_dir_scan(buf, blen, name, &loc, NULL);
        free(buf);
    }
    int rc = -1;
    unsigned newcl = len ? fatw_write_data(&fs, data, len) : 0;
    if (!len || newcl) {
        if (found) {
            if (loc.attr & 0x10) rc = -1;
            else if (fatw_dir_update(&fs, 0, name, newcl, (unsigned)len) == 0) {
                if (loc.cluster >= 2) fatw_free_chain(&fs, loc.cluster);
                rc = 0;
            } else if (newcl) fatw_free_chain(&fs, newcl);
        } else {
            if (fatw_dir_add(&fs, 0, name, 0x20, newcl, (unsigned)len) == 0) rc = 0;
            else if (newcl) fatw_free_chain(&fs, newcl);
        }
    }
    if (rc == 0) fsync(fd);
    close(fd);
    return rc;
}

static int fatw_root_write_file(const char *name, const unsigned char *data, size_t len)
{
    return fatw_root_write_file_img(IMG_PATH, name, data, len);
}

/* ------------------------------------------------------------------ */
/* plugin structs and state                                            */
/* ------------------------------------------------------------------ */
struct hash_ent { char path[64]; char hex[65]; };
struct file_ent { char path[64]; char hex[65]; };
struct plugin_file_ent { char path[64]; unsigned size; unsigned mode; };

struct plugin {
    char id[24];
    char name[24];
    char version[32];
    char entry[64];
    int autostart;
    int loaded;
    uint64_t sig;
    int has_failed_sig;
    uint64_t failed_sig;
    pid_t pid;
    long long started;
    int fails;
    long long next_start;
    int has_old;
    char old_entry[64];
    int old_autostart;
    uint64_t old_sig;
    char old_version[32];
    int trial;
    long long trial_start;
    int enabled;
    int manual_stop;
    int source;              /* 0 = U disk FAT, 1 = local /mnt/userdata/srv */
    int health_port;         /* 0 = process-alive check only, >0 = TCP connect 127.0.0.1:port */
    int packaged;            /* 1 = staged from .xil package, 0 = legacy directory */
    char pkg_name[64];       /* package file display name when packaged */
    int cfg;                 /* 1 = active stage snapshots a config file */
    char cfg_base[64];       /* snapshot config file name inside stage */
    char cfg_disk[400];      /* local disk config path (for info / reload) */
    int has_update;          /* disk package/cfg differs from loaded version */
    uint64_t disk_sig;       /* signature of pending disk candidate */
    int old_source;
    int old_health_port;
    int old_packaged;
    char old_pkg_name[64];
    int old_cfg;
    char old_cfg_base[64];
    char old_cfg_disk[400];
    unsigned long long pkg_size;   /* .xil file size (compressed size on disk) */
    unsigned long long old_pkg_size;
    int nfiles;                    /* extracted stage file list for details */
    struct plugin_file_ent files[MAX_FILES];
    char stage[80];
    char old_stage[96];
};

static struct plugin g_plugins[MAX_PLUGINS];
static int g_nplugins = 0;
static void plugin_capture_files(struct plugin *p);
static char g_reload_id[24];      /* ctl RELOAD target during scan_and_apply() */
static int g_reload_result;       /* 0 = not found, 1 = applied, -1 = failed */

struct cfg {
    char name[24];
    char version[32];
    char entry[64];
    int autostart;
    int health_port;
    struct hash_ent hashes[MAX_HASHES];
    int nhashes;
};

static uint64_t fnv1a(uint64_t h, const void *data, size_t len)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static int parse_cfg(char *text, struct cfg *c)
{
    memset(c, 0, sizeof(*c));
    c->autostart = 1;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        line = trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = trim(line), *val = trim(eq + 1);
        if (!strcasecmp(key, "name")) snprintf(c->name, sizeof(c->name), "%s", val);
        else if (!strcasecmp(key, "version")) snprintf(c->version, sizeof(c->version), "%s", val);
        else if (!strcasecmp(key, "entry")) snprintf(c->entry, sizeof(c->entry), "%s", val);
        else if (!strcasecmp(key, "autostart")) {
            c->autostart = !(strcmp(val, "0") == 0 || !strcasecmp(val, "false") || !strcasecmp(val, "no") || !strcasecmp(val, "off"));
        } else if (!strcasecmp(key, "health_port")) {
            int v = atoi(val);
            if (v > 0 && v <= 65535) c->health_port = v;
        } else if (!strcasecmp(key, "sha256")) {
            char *sep = strchr(val, ':');
            if (!sep) sep = strchr(val, '=');
            if (!sep) continue;
            *sep = 0;
            char *path = trim(val), *hex = trim(sep + 1);
            if (strlen(hex) != 64 || strlen(path) >= sizeof(c->hashes[0].path) || c->nhashes >= MAX_HASHES) continue;
            for (char *p = path; *p; p++) if (*p == '\\') *p = '/';
            snprintf(c->hashes[c->nhashes].path, sizeof(c->hashes[0].path), "%s", path);
            for (int i = 0; i < 64; i++) c->hashes[c->nhashes].hex[i] = (char)tolower((unsigned char)hex[i]);
            c->hashes[c->nhashes].hex[64] = 0;
            c->nhashes++;
        }
    }
    if (!c->entry[0]) return -1;
    if (strstr(c->entry, "..") || c->entry[0] == '/') return -1;
    if (!c->name[0]) snprintf(c->name, sizeof(c->name), "plugin");
    if (!c->version[0]) snprintf(c->version, sizeof(c->version), "0");
    return 0;
}

/* ------------------------------------------------------------------ */
/* persistent enable/disable + autostart override state (in userdata)  */
/* Format: id=ENABLED or id=ENABLED:AUTOSTART_OVERRIDE (0/1).           */
/* Missing override means use the package manifest autostart value.    */
/* ------------------------------------------------------------------ */
struct state_ent { char id[24]; int enabled; int autostart; };
static struct state_ent g_state[MAX_STATE];
static int g_nstate = 0;

static struct state_ent *state_find(const char *id)
{
    for (int i = 0; i < g_nstate; i++)
        if (!strcasecmp(g_state[i].id, id)) return &g_state[i];
    return NULL;
}

static struct state_ent *state_ensure(const char *id)
{
    struct state_ent *e = state_find(id);
    if (e) return e;
    if (g_nstate >= MAX_STATE) return NULL;
    e = &g_state[g_nstate++];
    memset(e, 0, sizeof(*e));
    snprintf(e->id, sizeof(e->id), "%s", id);
    e->enabled = 1;
    e->autostart = -1; /* no override: use manifest value */
    return e;
}

static int state_enabled(const char *id)
{
    struct state_ent *e = state_find(id);
    return e ? e->enabled : 1;
}

static int state_autostart(const char *id)
{
    struct state_ent *e = state_find(id);
    return e ? e->autostart : -1;
}

static void state_set(const char *id, int en)
{
    struct state_ent *e = state_ensure(id);
    if (!e) return;
    e->enabled = en ? 1 : 0;
}

static void state_set_autostart(const char *id, int au)
{
    struct state_ent *e = state_ensure(id);
    if (!e) return;
    e->autostart = (au < 0) ? -1 : (au ? 1 : 0);
}

static void state_load(void)
{
    FILE *f = fopen(STATE_PATH, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *id = trim(line);
        char *val = trim(eq + 1);
        if (!id[0] || strlen(id) >= 24) continue;
        int en = atoi(val) ? 1 : 0;
        int au = -1;
        char *colon = strchr(val, ':');
        if (colon) {
            *colon = 0;
            char *av = trim(colon + 1);
            if (!strcmp(av, "0")) au = 0;
            else if (!strcmp(av, "1")) au = 1;
        }
        /* A disabled plugin cannot auto-start; normalize legacy disabled
         * records (id=0 with no autostart override) to autostart off. */
        if (!en) au = 0;
        struct state_ent *e = state_ensure(id);
        if (!e) continue;
        e->enabled = en;
        e->autostart = au;
    }
    fclose(f);
}

static void state_save(void)
{
    mkdir_p("/mnt/userdata/srv", 0755);
    char tmp[sizeof(STATE_PATH) + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", STATE_PATH);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < g_nstate; i++) {
        if (g_state[i].autostart >= 0)
            fprintf(f, "%s=%d:%d\n", g_state[i].id, g_state[i].enabled, g_state[i].autostart);
        else
            fprintf(f, "%s=%d\n", g_state[i].id, g_state[i].enabled);
    }
    if (fclose(f) != 0) { unlink(tmp); return; }
    if (rename(tmp, STATE_PATH) != 0) unlink(tmp);
}

static int valid_plugin_id(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n > 20) return 0;
    for (const char *q = id; *q; q++)
        if (!isalnum((unsigned char)*q) && *q != '_' && *q != '-') return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* copying / hashing / signatures                                      */
/* ------------------------------------------------------------------ */
struct copy_ctx {
    struct fatfs *fs;
    struct file_ent *files;
    int nfiles;
    int err;
    int depth;
    const char *stage;
};

static int copy_one_file(struct fatfs *fs, const struct dent *d, const char *dst, char hex[65])
{
    int ofd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (ofd < 0) return -1;
    sha256_ctx ctx;
    sha256_init(&ctx);
    size_t clbytes = (size_t)fs->spc * fs->bps;
    unsigned cl = d->clus;
    unsigned remain = d->size;
    unsigned char *buf = malloc(clbytes ? clbytes : 1);
    if (!buf) { close(ofd); unlink(dst); return -1; }
    int rc = 0, guard = 0;
    while (remain > 0) {
        if (cl < 2 || cl >= fs->clusters + 2) { rc = -1; break; }
        size_t chunk = remain > clbytes ? clbytes : remain;
        long long off = fs->part_off + (fs->data_start + (long long)(cl - 2) * fs->spc) * fs->bps;
        if (pread_full(fs->fd, buf, chunk, off) < 0) { rc = -1; break; }
        if (write(ofd, buf, chunk) != (ssize_t)chunk) { rc = -1; break; }
        sha256_update(&ctx, buf, chunk);
        remain -= (unsigned)chunk;
        if (remain > 0) {
            unsigned n;
            if (fat_next(fs, cl, &n) < 0 || n == 0xFFFFFFFFu) { rc = -1; break; }
            cl = n;
        }
        if (++guard > 200000) { rc = -1; break; }
    }
    free(buf);
    if (close(ofd) != 0) rc = -1;
    if (rc != 0) { unlink(dst); return -1; }
    sha256_final(&ctx, hex);
    chmod(dst, 0700 | 0755);
    return 0;
}

static void copy_tree(struct copy_ctx *cc, unsigned dirclus, const char *rel)
{
    if (cc->err) return;
    if (cc->depth > 4) { cc->err = 1; return; }
    struct dent *ents = malloc(sizeof(struct dent) * 64);
    if (!ents) { cc->err = 1; return; }
    int n = fat_list_dir(cc->fs, dirclus, ents, 64);
    for (int i = 0; i < n && !cc->err; i++) {
        struct dent *d = &ents[i];
        if (!strcmp(d->name, ".") || !strcmp(d->name, "..")) continue;
        if (strstr(d->name, "..") || strchr(d->name, '/')) continue;
        char relchild[80];
        if (rel[0]) snprintf(relchild, sizeof(relchild), "%s/%s", rel, d->name);
        else snprintf(relchild, sizeof(relchild), "%s", d->name);
        char dst[400];
        snprintf(dst, sizeof(dst), "%s/%s", cc->stage, relchild);
        if (d->attr & 0x10) {
            if (strlen(relchild) >= 40) { cc->err = 1; break; }
            if (mkdir(dst, 0755) != 0 && errno != EEXIST) { cc->err = 1; break; }
            cc->depth++;
            copy_tree(cc, d->clus, relchild);
            cc->depth--;
        } else {
            if (strlen(relchild) >= sizeof(cc->files[0].path) || cc->nfiles >= MAX_FILES) { cc->err = 1; break; }
            char hex[65];
            if (copy_one_file(cc->fs, d, dst, hex) != 0) { cc->err = 1; break; }
            snprintf(cc->files[cc->nfiles].path, sizeof(cc->files[0].path), "%s", relchild);
            snprintf(cc->files[cc->nfiles].hex, sizeof(cc->files[0].hex), "%s", hex);
            cc->nfiles++;
        }
    }
    free(ents);
}

/* local (userdata filesystem) plugin source helpers */
struct lcopy_ctx {
    struct file_ent *files;
    int nfiles;
    int err;
    int depth;
    const char *stage;
};

static int copy_one_local_file(const char *src, const char *dst, char hex[65])
{
    int ifd = open(src, O_RDONLY);
    if (ifd < 0) return -1;
    int ofd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (ofd < 0) { close(ifd); return -1; }
    sha256_ctx ctx;
    sha256_init(&ctx);
    unsigned char buf[4096];
    int rc = 0;
    for (;;) {
        ssize_t n = read(ifd, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; rc = -1; break; }
        if (n == 0) break;
        if (write(ofd, buf, (size_t)n) != n) { rc = -1; break; }
        sha256_update(&ctx, buf, (size_t)n);
    }
    close(ifd);
    if (close(ofd) != 0) rc = -1;
    if (rc != 0) { unlink(dst); return -1; }
    sha256_final(&ctx, hex);
    chmod(dst, 0755);
    return 0;
}

static void copy_local_tree(struct lcopy_ctx *cc, const char *src, const char *rel)
{
    if (cc->err) return;
    if (cc->depth > 4) { cc->err = 1; return; }
    DIR *d = opendir(src);
    if (!d) { cc->err = 1; return; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && !cc->err) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (strstr(de->d_name, "..") || strchr(de->d_name, '/')) continue;
        char sp[400], relchild[80], dst[400];
        snprintf(sp, sizeof(sp), "%s/%s", src, de->d_name);
        if (rel[0]) snprintf(relchild, sizeof(relchild), "%s/%s", rel, de->d_name);
        else snprintf(relchild, sizeof(relchild), "%s", de->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", cc->stage, relchild);
        struct stat st;
        if (lstat(sp, &st) != 0) { cc->err = 1; break; }
        if (S_ISDIR(st.st_mode)) {
            if (strlen(relchild) >= 40) { cc->err = 1; break; }
            if (mkdir(dst, 0755) != 0 && errno != EEXIST) { cc->err = 1; break; }
            cc->depth++;
            copy_local_tree(cc, sp, relchild);
            cc->depth--;
        } else if (S_ISREG(st.st_mode)) {
            if (strlen(relchild) >= sizeof(cc->files[0].path) || cc->nfiles >= MAX_FILES) { cc->err = 1; break; }
            char hex[65];
            if (copy_one_local_file(sp, dst, hex) != 0) { cc->err = 1; break; }
            snprintf(cc->files[cc->nfiles].path, sizeof(cc->files[0].path), "%s", relchild);
            snprintf(cc->files[cc->nfiles].hex, sizeof(cc->files[0].hex), "%s", hex);
            cc->nfiles++;
        }
    }
    closedir(d);
}

static void local_tree_sig(const char *dir, const char *rel, uint64_t *sig, int depth)
{
    if (depth > 4) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char p[400], relchild[80];
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        if (rel[0]) snprintf(relchild, sizeof(relchild), "%s/%s", rel, de->d_name);
        else snprintf(relchild, sizeof(relchild), "%s", de->d_name);
        struct stat st;
        if (lstat(p, &st) != 0) continue;
        uint64_t eh = 1469598103934665603ULL;
        eh = fnv1a(eh, relchild, strlen(relchild));
        eh = fnv1a(eh, &st.st_size, sizeof(st.st_size));
        long long mt = (long long)st.st_mtime;
        eh = fnv1a(eh, &mt, sizeof(mt));
        unsigned long ino = (unsigned long)st.st_ino;
        eh = fnv1a(eh, &ino, sizeof(ino));
        unsigned md = (unsigned)st.st_mode;
        eh = fnv1a(eh, &md, sizeof(md));
        *sig ^= eh;
        if (S_ISDIR(st.st_mode) && strlen(relchild) < 40) local_tree_sig(p, relchild, sig, depth + 1);
    }
    closedir(d);
}

static int read_small_file(const char *path, unsigned char *buf, size_t maxlen, size_t *outlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < maxlen) {
        ssize_t n = read(fd, buf + got, maxlen - got);
        if (n < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    *outlen = got;
    return 0;
}

/* ------------------------------------------------------------------ */
/* .xil plugin packages for system R1869Y: XIL1869Y v1                 */
/*   128-byte header | UTF-8 manifest | payload (files in manifest)    */
/* ------------------------------------------------------------------ */
struct pkg_file_ent {
    char path[64];
    unsigned mode;
    unsigned size;
    unsigned long long off;
    char hex[65];
};

static int path_eq(const char *a, const char *b);

struct pkg_info {
    char id[24];
    char name[24];
    char version[32];
    char entry[64];
    int autostart;
    int health_port;
    int cfg;                 /* manifest cfg=1: plugin uses <base>.cfg */
    char cfg_default[64];    /* optional in-package default config template */
    unsigned flags;          /* header flags: bit0 = raw DEFLATE payload */
    unsigned long long stored_size; /* bytes stored in file payload (compressed size) */
    unsigned long long package_size; /* total .xil file size */
    int nfiles;
    struct pkg_file_ent files[MAX_FILES];
    unsigned long long payload_size;
    char manifest_sha[65];
    char payload_sha[65];
};

struct pkg_ref {
    char id[24];
    char name[64];           /* package filename for logs/detail */
    int is_fat;
    const char *path;        /* local package path when !is_fat */
    struct fatfs *fs;        /* FAT fs when is_fat */
    struct dent dent;        /* FAT dent when is_fat */
    char cfg_base[64];       /* snapshot cfg filename inside stage, e.g. SSH.cfg */
    char cfg_disk[400];      /* local disk cfg path ("" for FAT source) */
    int cfg_file_present;    /* same-name cfg exists on disk/FAT */
    struct dent cfg_dent;    /* FAT cfg dent when is_fat && cfg_file_present */
    unsigned long long package_size; /* .xil package file size */
};

struct pkg_reader {
    int is_fat;
    int fd;
    struct fatfs *fs;
    unsigned clus;
    unsigned long long clus_off;
    unsigned long long size;
    unsigned long long pos;
    size_t clbytes;
};

struct pkg_cache_ent {
    char key[420];
    uint64_t sig;
    int state;               /* 0 empty, 1 invalid, 2 valid */
    struct pkg_info *info;
};

static struct pkg_cache_ent g_pkg_cache[PKG_CACHE_N];
static int g_pkg_cache_rr;

static int perr(char *err, size_t errsz, const char *fmt, ...)
{
    if (err && errsz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, errsz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static unsigned long long pkg_rd64(const unsigned char *p)
{
    return (unsigned long long)rd32(p) | ((unsigned long long)rd32(p + 4) << 32);
}

static void pkg_bytes_hex(const unsigned char *b, char out[65])
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hx[b[i] >> 4];
        out[i * 2 + 1] = hx[b[i] & 15];
    }
    out[64] = 0;
}

static int pkg_hex_norm(const char *s, char out[65])
{
    if (strlen(s) != 64) return 0;
    for (int i = 0; i < 64; i++) {
        int c = (unsigned char)s[i];
        if (c >= '0' && c <= '9') out[i] = (char)c;
        else if (c >= 'a' && c <= 'f') out[i] = (char)c;
        else if (c >= 'A' && c <= 'F') out[i] = (char)(c - 'A' + 'a');
        else return 0;
    }
    out[64] = 0;
    return 1;
}

static void pkg_sha256_bytes(const void *data, size_t len, char out[65])
{
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, data, len);
    sha256_final(&c, out);
}

/* Read a regular file up to maxlen bytes; returns 0 on success. */
static int pkg_read_file_limited(const char *path, unsigned char *buf, size_t maxlen, size_t *outlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > maxlen) {
        close(fd);
        return -1;
    }
    size_t want = (size_t)st.st_size, got = 0;
    while (got < want) {
        ssize_t n = read(fd, buf + got, want - got);
        if (n < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != want) return -1;
    *outlen = got;
    return 0;
}

/* SHA-256 of a config file: 1 = hashed, 0 = missing, -1 = invalid/too large. */
static int pkg_sha256_file(const char *path, char out[65])
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > CFG_MAX_SIZE) {
        close(fd);
        return -1;
    }
    unsigned char buf[2048];
    sha256_ctx c;
    sha256_init(&c);
    size_t total = 0;
    int rc = 1;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; rc = -1; break; }
        if (n == 0) break;
        total += (size_t)n;
        if (total > CFG_MAX_SIZE) { rc = -1; break; }
        sha256_update(&c, buf, (size_t)n);
    }
    close(fd);
    if (rc == 1) sha256_final(&c, out);
    return rc;
}

static size_t pkg_default_cfg_text(const char *id, char *buf, size_t max)
{
    int n = snprintf(buf, max, "# R1869Y plugin %s default configuration\n", id);
    return n > 0 ? (size_t)n : 0;
}

/* Predicted SHA-256 of the default config initialized when <base>.cfg is missing. */
static int pkg_default_cfg_sha(const struct pkg_info *pi, char out[65])
{
    if (pi->cfg_default[0]) {
        for (int i = 0; i < pi->nfiles; i++) {
            if (path_eq(pi->files[i].path, pi->cfg_default)) {
                memcpy(out, pi->files[i].hex, 65);
                return 0;
            }
        }
        return -1;
    }
    char buf[128];
    size_t n = pkg_default_cfg_text(pi->id, buf, sizeof(buf));
    pkg_sha256_bytes(buf, n, out);
    return 0;
}

static int pkg_has_ext_xil(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, PKG_SUFFIX);
}

/* "<base>.xil" -> "<base>.cfg"; returns 0 on success. */
static int pkg_cfg_base_from_name(const char *pkgname, char out[64])
{
    size_t n = strlen(pkgname);
    if (n <= 4 || n > 59 || strcasecmp(pkgname + n - 4, PKG_SUFFIX) != 0) return -1;
    int m = snprintf(out, 64, "%.*s.cfg", (int)(n - 4), pkgname);
    return (m > 0 && m < 64) ? 0 : -1;
}

static int pkg_reader_open_path(const char *path, struct pkg_reader *r)
{
    memset(r, 0, sizeof(*r));
    r->fd = -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < PKG_HDR_SIZE || st.st_size > PKG_MAX_SIZE) {
        close(fd);
        return -1;
    }
    r->fd = fd;
    r->size = (unsigned long long)st.st_size;
    return 0;
}

static int pkg_reader_open_fat(struct fatfs *fs, const struct dent *d, struct pkg_reader *r)
{
    memset(r, 0, sizeof(*r));
    r->fd = -1;
    if (!d || d->size < PKG_HDR_SIZE || d->size > PKG_MAX_SIZE) return -1;
    r->is_fat = 1;
    r->fs = fs;
    r->clus = d->clus;
    r->size = d->size;
    r->clbytes = (size_t)fs->spc * fs->bps;
    return 0;
}

static void pkg_reader_close(struct pkg_reader *r)
{
    if (!r->is_fat && r->fd >= 0) close(r->fd);
    r->fd = -1;
}

static int pkg_read(struct pkg_reader *r, void *buf, size_t len)
{
    unsigned char *out = (unsigned char *)buf;
    if (r->pos + len < r->pos || r->pos + len > r->size) return -1;
    if (!r->is_fat) {
        size_t got = 0;
        while (got < len) {
            ssize_t n = pread(r->fd, out + got, len - got, (off_t)(r->pos + got));
            if (n < 0) { if (errno == EINTR) continue; return -1; }
            if (n == 0) return -1;
            got += (size_t)n;
        }
        r->pos += len;
        return 0;
    }
    size_t got = 0;
    while (got < len) {
        if (r->clus < 2 || r->clus >= r->fs->clusters + 2) return -1;
        while (r->pos - r->clus_off >= r->clbytes) {
            unsigned nxt;
            if (fat_next(r->fs, r->clus, &nxt) < 0 || nxt == 0xFFFFFFFFu) return -1;
            r->clus = nxt;
            r->clus_off += r->clbytes;
            if (r->clus < 2 || r->clus >= r->fs->clusters + 2) return -1;
        }
        size_t in_cl = (size_t)(r->pos - r->clus_off);
        size_t chunk = r->clbytes - in_cl;
        if (chunk > len - got) chunk = len - got;
        long long off = r->fs->part_off + (r->fs->data_start +
                        (long long)(r->clus - 2) * r->fs->spc) * r->fs->bps + (long long)in_cl;
        if (pread_full(r->fs->fd, out + got, chunk, off) < 0) return -1;
        got += chunk;
        r->pos += chunk;
    }
    return 0;
}

static int pkg_path_ok(const char *path)
{
    if (!path || !path[0]) return 0;
    size_t n = strlen(path);
    if (n > 63 || path[0] == '/' || path[n - 1] == '/' || strchr(path, '\\') || strchr(path, ','))
        return 0;
    if (!strcasecmp(path, "PLUGIN.CFG")) return 0;
    int parts = 0;
    const char *p = path;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t plen = slash ? (size_t)(slash - p) : strlen(p);
        if (plen == 0) return 0;
        if (plen == 1 && p[0] == '.') return 0;
        if (plen == 2 && p[0] == '.' && p[1] == '.') return 0;
        for (size_t i = 0; i < plen; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c < 32 || c == 127) return 0;
        }
        parts++;
        if (!slash) break;
        p = slash + 1;
    }
    return parts <= 4;
}

static int pkg_manifest_parse(char *text, unsigned expected_files, unsigned long long expected_payload,
                              struct pkg_info *pi, char *err, size_t errsz)
{
    int seen_format = 0, seen_system = 0;
    unsigned long long off = 0;
    pi->autostart = 1;
    pi->health_port = 0;
    pi->nfiles = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        line = trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) return perr(err, errsz, "manifest line without '='");
        *eq = 0;
        char *key = trim(line), *val = trim(eq + 1);
        if (!strcasecmp(key, "format")) {
            if (strcmp(val, "1") != 0) return perr(err, errsz, "unsupported manifest format");
            seen_format = 1;
        } else if (!strcasecmp(key, "system")) {
            if (strcmp(val, PKG_SYSTEM) != 0) return perr(err, errsz, "package is not for system " PKG_SYSTEM);
            seen_system = 1;
        } else if (!strcasecmp(key, "id")) {
            if (!valid_plugin_id(val)) return perr(err, errsz, "invalid plugin id");
            snprintf(pi->id, sizeof(pi->id), "%s", val);
        } else if (!strcasecmp(key, "name")) {
            if (!val[0] || strlen(val) >= sizeof(pi->name)) return perr(err, errsz, "invalid name");
            snprintf(pi->name, sizeof(pi->name), "%s", val);
        } else if (!strcasecmp(key, "version")) {
            if (!val[0] || strlen(val) >= sizeof(pi->version)) return perr(err, errsz, "invalid version");
            snprintf(pi->version, sizeof(pi->version), "%s", val);
        } else if (!strcasecmp(key, "entry")) {
            if (!pkg_path_ok(val)) return perr(err, errsz, "invalid entry path");
            snprintf(pi->entry, sizeof(pi->entry), "%s", val);
        } else if (!strcasecmp(key, "autostart")) {
            pi->autostart = !(strcmp(val, "0") == 0 || !strcasecmp(val, "false") ||
                              !strcasecmp(val, "no") || !strcasecmp(val, "off"));
        } else if (!strcasecmp(key, "health_port")) {
            char *end = NULL;
            long v = val[0] ? strtol(val, &end, 10) : -1;
            if (!val[0] || !end || *end || v < 0 || v > 65535)
                return perr(err, errsz, "invalid health_port");
            pi->health_port = (int)v;
        } else if (!strcasecmp(key, "cfg")) {
            pi->cfg = !(strcmp(val, "0") == 0 || !strcasecmp(val, "false") ||
                        !strcasecmp(val, "no") || !strcasecmp(val, "off"));
        } else if (!strcasecmp(key, "cfg_default")) {
            if (!pkg_path_ok(val)) return perr(err, errsz, "invalid cfg_default path");
            snprintf(pi->cfg_default, sizeof(pi->cfg_default), "%s", val);
        } else if (!strcasecmp(key, "file")) {
            if (pi->nfiles >= MAX_FILES) return perr(err, errsz, "too many files");
            char *c1 = strchr(val, ',');
            char *c2 = c1 ? strchr(c1 + 1, ',') : NULL;
            char *c3 = c2 ? strchr(c2 + 1, ',') : NULL;
            if (!c1 || !c2 || !c3 || strchr(c3 + 1, ','))
                return perr(err, errsz, "bad file= entry");
            *c1 = *c2 = *c3 = 0;
            char *path = trim(val), *mode_s = trim(c1 + 1), *size_s = trim(c2 + 1), *hex_s = trim(c3 + 1);
            if (!pkg_path_ok(path)) return perr(err, errsz, "invalid file path");
            for (int i = 0; i < pi->nfiles; i++)
                if (!strcasecmp(pi->files[i].path, path)) return perr(err, errsz, "duplicate file path");
            char *end = NULL;
            unsigned long mode = mode_s[0] ? strtoul(mode_s, &end, 8) : 0;
            if (!mode_s[0] || !end || *end || (mode != 0644 && mode != 0755))
                return perr(err, errsz, "bad file mode");
            end = NULL;
            errno = 0;
            unsigned long long sz = size_s[0] ? strtoull(size_s, &end, 10) : 0;
            if (!size_s[0] || !end || *end || errno || sz > PKG_MAX_SIZE)
                return perr(err, errsz, "bad file size");
            char hex[65];
            if (!pkg_hex_norm(hex_s, hex)) return perr(err, errsz, "bad file sha256");
            if (off + sz < off || off + sz > PKG_MAX_SIZE)
                return perr(err, errsz, "payload too large");
            struct pkg_file_ent *f = &pi->files[pi->nfiles++];
            memset(f, 0, sizeof(*f));
            snprintf(f->path, sizeof(f->path), "%s", path);
            f->mode = (unsigned)mode;
            f->size = (unsigned)sz;
            f->off = off;
            memcpy(f->hex, hex, 65);
            off += sz;
        }
        /* unknown keys are ignored for forward compatibility */
    }
    if (!seen_format) return perr(err, errsz, "missing format=1");
    if (!seen_system) return perr(err, errsz, "missing system=" PKG_SYSTEM " (not an R1869Y package)");
    if (!pi->id[0]) return perr(err, errsz, "missing id");
    if (!pi->nfiles) return perr(err, errsz, "no file entries");
    if ((unsigned)pi->nfiles != expected_files) return perr(err, errsz, "file count mismatch");
    if (off != expected_payload) return perr(err, errsz, "payload size mismatch");
    if (!pi->entry[0]) return perr(err, errsz, "missing entry");
    if (!pi->name[0]) snprintf(pi->name, sizeof(pi->name), "%s", pi->id);
    if (!pi->version[0]) snprintf(pi->version, sizeof(pi->version), "0");
    if (pi->cfg_default[0]) {
        if (!pi->cfg) return perr(err, errsz, "cfg_default requires cfg=1");
        int have_tpl = 0;
        for (int i = 0; i < pi->nfiles; i++) {
            if (!path_eq(pi->files[i].path, pi->cfg_default)) continue;
            have_tpl = 1;
            if (pi->files[i].size > CFG_MAX_SIZE)
                return perr(err, errsz, "cfg_default file too large");
            break;
        }
        if (!have_tpl) return perr(err, errsz, "cfg_default file not found in package");
    }
    int entry_ok = 0;
    for (int i = 0; i < pi->nfiles; i++) {
        if (!path_eq(pi->files[i].path, pi->entry)) continue;
        entry_ok = 1;
        if (!(pi->files[i].mode & 0111)) return perr(err, errsz, "entry is not executable");
    }
    if (!entry_ok) return perr(err, errsz, "entry not found in package");
    return 0;
}

/* Read header + manifest; leaves reader positioned at payload start. */
static int pkg_parse(struct pkg_reader *r, struct pkg_info *pi, char *err, size_t errsz)
{
    memset(pi, 0, sizeof(*pi));
    if (r->size < PKG_HDR_SIZE) return perr(err, errsz, "truncated header");
    unsigned char hdr[PKG_HDR_SIZE];
    if (pkg_read(r, hdr, sizeof(hdr)) != 0) return perr(err, errsz, "cannot read header");
    if (memcmp(hdr, PKG_MAGIC, 8) != 0) return perr(err, errsz, "bad magic (not a " PKG_SUFFIX " package for " PKG_SYSTEM ")");
    unsigned ver = rd16(hdr + 8), hsz = rd16(hdr + 10);
    unsigned mlen = rd32(hdr + 12), nfiles = rd32(hdr + 16), flags = rd32(hdr + 20);
    unsigned long long poff = pkg_rd64(hdr + 24), psz = pkg_rd64(hdr + 32);
    unsigned long long stored = pkg_rd64(hdr + 104);
    if (ver != PKG_VERSION) return perr(err, errsz, "unsupported version %u", ver);
    if (hsz != PKG_HDR_SIZE) return perr(err, errsz, "bad header size");
    if (flags & ~1u) return perr(err, errsz, "unsupported flags 0x%x", flags);
    for (int i = 112; i < PKG_HDR_SIZE; i++)
        if (hdr[i] != 0) return perr(err, errsz, "non-zero reserved bytes");
    if (mlen == 0 || mlen > PKG_MAX_MANIFEST) return perr(err, errsz, "bad manifest size");
    if (nfiles == 0 || nfiles > MAX_FILES) return perr(err, errsz, "bad file count");
    if (poff != (unsigned long long)PKG_HDR_SIZE + mlen) return perr(err, errsz, "bad payload offset");
    if (psz > PKG_MAX_SIZE) return perr(err, errsz, "payload too large");
    if (flags & 1u) {
        if (stored == 0 || stored > PKG_MAX_SIZE) return perr(err, errsz, "bad stored payload size");
        if ((unsigned long long)PKG_HDR_SIZE + mlen + stored != r->size)
            return perr(err, errsz, "package size mismatch");
    } else {
        if (stored != 0) return perr(err, errsz, "bad stored payload size");
        if ((unsigned long long)PKG_HDR_SIZE + mlen + psz != r->size)
            return perr(err, errsz, "package size mismatch");
    }
    char mhex[65], phex[65];
    pkg_bytes_hex(hdr + 40, mhex);
    pkg_bytes_hex(hdr + 72, phex);
    char *man = malloc(mlen + 1);
    if (!man) return perr(err, errsz, "out of memory");
    if (pkg_read(r, man, mlen) != 0) { free(man); return perr(err, errsz, "truncated manifest"); }
    man[mlen] = 0;
    if (memchr(man, 0, mlen)) { free(man); return perr(err, errsz, "manifest contains NUL"); }
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, man, mlen);
    char mcalc[65];
    sha256_final(&c, mcalc);
    if (strcasecmp(mcalc, mhex) != 0) { free(man); return perr(err, errsz, "manifest sha256 mismatch"); }
    char merr[96];
    merr[0] = 0;
    int rc = pkg_manifest_parse(man, nfiles, psz, pi, merr, sizeof(merr));
    free(man);
    if (rc != 0) return perr(err, errsz, "%s", merr[0] ? merr : "bad manifest");
    memcpy(pi->manifest_sha, mhex, 65);
    memcpy(pi->payload_sha, phex, 65);
    pi->payload_size = psz;
    pi->flags = flags;
    pi->stored_size = stored;
    pi->package_size = r->size;
    return 0;
}

/* Inflate the raw-DEFLATE payload into a freshly allocated memory buffer. */
static int pkg_inflate_payload(struct pkg_reader *r, const struct pkg_info *pi,
                               unsigned char **out, size_t *outlen, char *err, size_t errsz)
{
    if (!(pi->flags & 1u)) return perr(err, errsz, "payload is not compressed");
    if (pi->stored_size == 0 || pi->stored_size > PKG_MAX_SIZE)
        return perr(err, errsz, "bad stored payload size");
    unsigned char *cbuf = malloc((size_t)pi->stored_size);
    unsigned char *dbuf = malloc((size_t)(pi->payload_size ? pi->payload_size : 1));
    if (!cbuf || !dbuf) {
        free(cbuf); free(dbuf);
        return perr(err, errsz, "out of memory");
    }
    if (pkg_read(r, cbuf, (size_t)pi->stored_size) != 0) {
        free(cbuf); free(dbuf);
        return perr(err, errsz, "truncated payload");
    }
    unsigned long dlen = (unsigned long)pi->payload_size;
    unsigned long slen = (unsigned long)pi->stored_size;
    int pr = puff(dbuf, &dlen, cbuf, &slen);
    free(cbuf);
    if (pr != 0 || dlen != (unsigned long)pi->payload_size ||
        slen != (unsigned long)pi->stored_size) {
        free(dbuf);
        return perr(err, errsz, "inflate failed (puff=%d, out=%lu/%llu, in=%lu/%llu)",
                    pr, dlen, pi->payload_size, slen, pi->stored_size);
    }
    *out = dbuf;
    *outlen = (size_t)dlen;
    return 0;
}

/* Reader must be positioned at payload start (just after pkg_parse).
 * Verifies every file sha256/size and the whole payload sha256 in one pass. */
static int pkg_verify_all(struct pkg_reader *r, const struct pkg_info *pi, char *err, size_t errsz)
{
    if (pi->flags & 1u) {
        unsigned char *plain = NULL;
        size_t plen = 0;
        if (pkg_inflate_payload(r, pi, &plain, &plen, err, errsz) != 0) return -1;
        char whex[65];
        pkg_sha256_bytes(plain, plen, whex);
        if (strcasecmp(whex, pi->payload_sha) != 0) {
            free(plain);
            return perr(err, errsz, "payload sha256 mismatch");
        }
        for (int i = 0; i < pi->nfiles; i++) {
            const struct pkg_file_ent *f = &pi->files[i];
            if (f->off + f->size > plen) {
                free(plain);
                return perr(err, errsz, "payload layout mismatch");
            }
            char hex[65];
            pkg_sha256_bytes(plain + f->off, f->size, hex);
            if (strcasecmp(hex, f->hex) != 0) {
                free(plain);
                return perr(err, errsz, "file sha256 mismatch: %s", f->path);
            }
        }
        free(plain);
        return 0;
    }
    unsigned char buf[4096];
    sha256_ctx whole;
    sha256_init(&whole);
    for (int i = 0; i < pi->nfiles; i++) {
        const struct pkg_file_ent *f = &pi->files[i];
        sha256_ctx fc;
        sha256_init(&fc);
        unsigned long long left = f->size;
        while (left > 0) {
            size_t chunk = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
            if (pkg_read(r, buf, chunk) != 0) return perr(err, errsz, "truncated payload");
            sha256_update(&fc, buf, chunk);
            sha256_update(&whole, buf, chunk);
            left -= chunk;
        }
        char hex[65];
        sha256_final(&fc, hex);
        if (strcasecmp(hex, f->hex) != 0)
            return perr(err, errsz, "file sha256 mismatch: %s", f->path);
    }
    char whex[65];
    sha256_final(&whole, whex);
    if (strcasecmp(whex, pi->payload_sha) != 0)
        return perr(err, errsz, "payload sha256 mismatch");
    return 0;
}

static uint64_t pkg_content_sig(const struct pkg_info *pi)
{
    uint64_t h = 1469598103934665603ULL;
    h = fnv1a(h, pi->manifest_sha, strlen(pi->manifest_sha));
    h = fnv1a(h, pi->payload_sha, strlen(pi->payload_sha));
    return h;
}

/* Loaded signature = package content + active config snapshot hash (if any). */
static uint64_t pkg_candidate_sig(const struct pkg_info *pi, const char *cfg_hex)
{
    uint64_t h = pkg_content_sig(pi);
    if (cfg_hex && cfg_hex[0]) h = fnv1a(h, cfg_hex, strlen(cfg_hex));
    return h;
}

/* SHA-256 of a FAT file: 1 = hashed, 0 = missing, -1 = invalid/too large. */
static int pkg_sha256_fat(struct fatfs *fs, const struct dent *d, char out[65])
{
    if (!d) return 0;
    if (d->size > CFG_MAX_SIZE) return -1;
    unsigned char *buf = malloc(d->size ? d->size : 1);
    if (!buf) return -1;
    size_t got = 0;
    if (fat_read_alloc(fs, d, buf, d->size, &got) != 0 || got != d->size) {
        free(buf);
        return -1;
    }
    pkg_sha256_bytes(buf, got, out);
    free(buf);
    return 1;
}

static uint64_t pkg_local_file_sig(const char *path, const struct stat *st)
{
    uint64_t h = 1469598103934665603ULL;
    h = fnv1a(h, path, strlen(path));
    long long sz = (long long)st->st_size;
    long long mt = (long long)st->st_mtime;
    unsigned long ino = (unsigned long)st->st_ino;
    h = fnv1a(h, &sz, sizeof(sz));
    h = fnv1a(h, &mt, sizeof(mt));
    h = fnv1a(h, &ino, sizeof(ino));
    return h;
}

static uint64_t pkg_fat_file_sig(const char *name, const struct dent *d)
{
    uint64_t h = 1469598103934665603ULL;
    h = fnv1a(h, name, strlen(name));
    h = fnv1a(h, &d->size, sizeof(d->size));
    h = fnv1a(h, &d->mdate, sizeof(d->mdate));
    h = fnv1a(h, &d->mtime, sizeof(d->mtime));
    h = fnv1a(h, &d->clus, sizeof(d->clus));
    return h;
}

static struct pkg_info *pkg_cache_get(const char *key, const char *label, uint64_t sig,
                                      int is_fat, const char *path, struct fatfs *fs,
                                      const struct dent *dent)
{
    for (int i = 0; i < PKG_CACHE_N; i++) {
        struct pkg_cache_ent *e = &g_pkg_cache[i];
        if (e->state && e->sig == sig && !strcmp(e->key, key))
            return e->state == 2 ? e->info : NULL;
    }
    struct pkg_reader r;
    int opened = is_fat ? pkg_reader_open_fat(fs, dent, &r) : pkg_reader_open_path(path, &r);
    char err[128];
    int ok = 0;
    struct pkg_info tmp;
    if (opened != 0) {
        snprintf(err, sizeof(err), "cannot open package (size must be 128..2097152 bytes)");
    } else {
        if (pkg_parse(&r, &tmp, err, sizeof(err)) == 0) {
            if (pkg_verify_all(&r, &tmp, err, sizeof(err)) == 0) ok = 1;
        }
        pkg_reader_close(&r);
    }
    struct pkg_cache_ent *slot = NULL;
    for (int i = 0; i < PKG_CACHE_N; i++) {
        if (g_pkg_cache[i].state && !strcmp(g_pkg_cache[i].key, key)) { slot = &g_pkg_cache[i]; break; }
    }
    if (!slot) {
        for (int i = 0; i < PKG_CACHE_N; i++)
            if (!g_pkg_cache[i].state) { slot = &g_pkg_cache[i]; break; }
    }
    if (!slot) slot = &g_pkg_cache[g_pkg_cache_rr++ % PKG_CACHE_N];
    free(slot->info);
    slot->info = NULL;
    snprintf(slot->key, sizeof(slot->key), "%s", key);
    slot->sig = sig;
    if (ok) {
        slot->info = malloc(sizeof(struct pkg_info));
        if (slot->info) {
            memcpy(slot->info, &tmp, sizeof(tmp));
            slot->state = 2;
            return slot->info;
        }
        snprintf(err, sizeof(err), "out of memory");
    }
    slot->state = 1;
    logmsg("package %s: invalid: %s", label, err);
    return NULL;
}

static int pkg_mkdirs_for(const char *stage, const char *rel, char *err, size_t errsz)
{
    char path[400];
    int n = snprintf(path, sizeof(path), "%s/%s", stage, rel);
    if (n < 0 || (size_t)n >= sizeof(path)) return perr(err, errsz, "path too long");
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(path, 0755) != 0 && errno != EEXIST)
            return perr(err, errsz, "mkdir %s failed: %s", path, strerror(errno));
        *p = '/';
    }
    return 0;
}

/* Prepare the in-memory config snapshot <stage>/<cfg_base> and initialize a
 * missing disk config from the package template (or a generated default). */
static int pkg_snapshot_cfg(const struct pkg_ref *ref, const struct pkg_info *fresh,
                            const char *stage, char *err, size_t errsz)
{
    if (!ref->cfg_base[0] || !(fresh->cfg || ref->cfg_file_present)) return 0;
    unsigned char *cbuf = malloc(CFG_MAX_SIZE + 1);
    if (!cbuf) return perr(err, errsz, "out of memory");
    size_t clen = 0;
    if (ref->cfg_file_present) {
        if (ref->is_fat) {
            size_t got = 0;
            if (!ref->cfg_dent.name[0] ||
                fat_read_alloc(ref->fs, &ref->cfg_dent, cbuf, CFG_MAX_SIZE, &got) != 0) {
                free(cbuf);
                return perr(err, errsz, "cannot read config %s", ref->cfg_base);
            }
            clen = got;
        } else if (pkg_read_file_limited(ref->cfg_disk, cbuf, CFG_MAX_SIZE, &clen) != 0) {
            free(cbuf);
            return perr(err, errsz, "cannot read config %s", ref->cfg_base);
        }
    } else {
        /* cfg=1 and missing on disk: initialize default (template or generated) */
        if (fresh->cfg_default[0]) {
            char tp[400];
            snprintf(tp, sizeof(tp), "%s/%s", stage, fresh->cfg_default);
            if (pkg_read_file_limited(tp, cbuf, CFG_MAX_SIZE, &clen) != 0) {
                free(cbuf);
                return perr(err, errsz, "cannot read default config template");
            }
        } else {
            clen = pkg_default_cfg_text(fresh->id, (char *)cbuf, CFG_MAX_SIZE + 1);
            if (!clen) { free(cbuf); return perr(err, errsz, "default config too long"); }
        }
        if (!ref->is_fat && ref->cfg_disk[0]) {
            int fd = open(ref->cfg_disk, O_WRONLY | O_CREAT | O_EXCL, 0644);
            if (fd >= 0) {
                int werr = 0;
                size_t w = 0;
                while (w < clen) {
                    ssize_t n = write(fd, cbuf + w, clen - w);
                    if (n < 0) { if (errno == EINTR) continue; werr = 1; break; }
                    if (n == 0) { werr = 1; break; }
                    w += (size_t)n;
                }
                if (close(fd) != 0) werr = 1;
                if (werr) {
                    unlink(ref->cfg_disk);
                    free(cbuf);
                    return perr(err, errsz, "cannot write default config %s", ref->cfg_disk);
                }
                logmsg("plugin %s: initialized default config %s", fresh->id, ref->cfg_disk);
            } else if (errno == EEXIST) {
                if (pkg_read_file_limited(ref->cfg_disk, cbuf, CFG_MAX_SIZE, &clen) != 0) {
                    free(cbuf);
                    return perr(err, errsz, "cannot read config %s", ref->cfg_base);
                }
            } else {
                free(cbuf);
                return perr(err, errsz, "cannot create config %s: %s", ref->cfg_disk, strerror(errno));
            }
        } else if (ref->is_fat) {
            if (fatw_root_write_file(ref->cfg_base, cbuf, clen) == 0)
                logmsg("plugin %s: initialized default config on U disk: %s", fresh->id, ref->cfg_base);
            else
                logmsg("plugin %s: WARN cannot create U disk config %s (using RAM snapshot)", fresh->id, ref->cfg_base);
        }
    }
    char snap[400];
    snprintf(snap, sizeof(snap), "%s/%s", stage, ref->cfg_base);
    int fd = open(snap, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        free(cbuf);
        return perr(err, errsz, "cannot write config snapshot");
    }
    size_t w = 0;
    while (w < clen) {
        ssize_t n = write(fd, cbuf + w, clen - w);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        w += (size_t)n;
    }
    if (close(fd) != 0 || w != clen) {
        unlink(snap);
        free(cbuf);
        return perr(err, errsz, "config snapshot write failed");
    }
    chmod(snap, 0644);
    free(cbuf);
    return 0;
}

/* Verify + extract package into a fresh stage dir; writes compatible PLUGIN.CFG. */
static int write_all_buf(int fd, const unsigned char *buf, size_t len)
{
    size_t w = 0;
    while (w < len) {
        ssize_t n = write(fd, buf + w, len - w);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        if (n == 0) return -1;
        w += (size_t)n;
    }
    return 0;
}

static int pkg_extract_ref(const struct pkg_ref *ref, const char *stage,
                           struct pkg_info *fresh, struct file_ent *files, int *nfiles,
                           char *err, size_t errsz)
{
    struct pkg_reader r;
    int opened = ref->is_fat ? pkg_reader_open_fat(ref->fs, &ref->dent, &r)
                             : pkg_reader_open_path(ref->path, &r);
    if (opened != 0) return perr(err, errsz, "cannot open package");
    char perrmsg[128];
    if (pkg_parse(&r, fresh, perrmsg, sizeof(perrmsg)) != 0) {
        pkg_reader_close(&r);
        return perr(err, errsz, "%s", perrmsg);
    }
    if (strcasecmp(fresh->id, ref->id) != 0) {
        pkg_reader_close(&r);
        return perr(err, errsz, "package id changed during scan");
    }
    unsigned char *plain = NULL;
    size_t plain_len = 0;
    if (fresh->flags & 1u) {
        if (pkg_inflate_payload(&r, fresh, &plain, &plain_len, err, errsz) != 0) {
            pkg_reader_close(&r);
            return -1;
        }
    }
    unsigned char buf[4096];
    int nf = 0;
    for (int i = 0; i < fresh->nfiles; i++) {
        struct pkg_file_ent *f = &fresh->files[i];
        if (pkg_mkdirs_for(stage, f->path, err, errsz) != 0) {
            free(plain);
            pkg_reader_close(&r);
            return -1;
        }
        char dst[400];
        snprintf(dst, sizeof(dst), "%s/%s", stage, f->path);
        int ofd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0700);
        if (ofd < 0) {
            int e = errno;
            free(plain);
            pkg_reader_close(&r);
            return perr(err, errsz, "create %s failed: %s", f->path, strerror(e));
        }
        int werr = 0;
        char hex[65];
        if (plain) {
            if (f->off + f->size > (unsigned long long)plain_len) {
                werr = 1;
            } else {
                pkg_sha256_bytes(plain + f->off, f->size, hex);
                if (write_all_buf(ofd, plain + f->off, f->size) != 0) werr = 1;
            }
        } else {
            sha256_ctx c;
            sha256_init(&c);
            unsigned long long left = f->size;
            while (left > 0) {
                size_t chunk = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
                if (pkg_read(&r, buf, chunk) != 0) { werr = 1; break; }
                if (write_all_buf(ofd, buf, chunk) != 0) { werr = 1; break; }
                sha256_update(&c, buf, chunk);
                left -= chunk;
            }
            sha256_final(&c, hex);
        }
        if (close(ofd) != 0) werr = 1;
        if (werr) {
            unlink(dst);
            free(plain);
            pkg_reader_close(&r);
            return perr(err, errsz, "extract %s failed", f->path);
        }
        if (strcasecmp(hex, f->hex) != 0) {
            unlink(dst);
            free(plain);
            pkg_reader_close(&r);
            return perr(err, errsz, "file sha256 mismatch: %s", f->path);
        }
        chmod(dst, (mode_t)f->mode);
        if (files && nf < MAX_FILES) {
            snprintf(files[nf].path, sizeof(files[0].path), "%s", f->path);
            snprintf(files[nf].hex, sizeof(files[0].hex), "%s", hex);
        }
        nf++;
    }
    free(plain);
    char cfgp[400];
    snprintf(cfgp, sizeof(cfgp), "%s/PLUGIN.CFG", stage);
    FILE *cf = fopen(cfgp, "w");
    if (!cf) {
        pkg_reader_close(&r);
        return perr(err, errsz, "cannot write PLUGIN.CFG");
    }
    fprintf(cf, "name=%s\nversion=%s\nentry=%s\nautostart=%d\n",
            fresh->name, fresh->version, fresh->entry, fresh->autostart);
    if (fresh->health_port) fprintf(cf, "health_port=%d\n", fresh->health_port);
    for (int i = 0; i < fresh->nfiles; i++)
        fprintf(cf, "sha256=%s:%s\n", fresh->files[i].path, fresh->files[i].hex);
    if (fclose(cf) != 0) {
        pkg_reader_close(&r);
        return perr(err, errsz, "PLUGIN.CFG write failed");
    }
    chmod(cfgp, 0644);
    if (pkg_snapshot_cfg(ref, fresh, stage, err, errsz) != 0) {
        pkg_reader_close(&r);
        return -1;
    }
    if (nfiles) *nfiles = nf;
    pkg_reader_close(&r);
    return 0;
}

static int pkg_cli(int argc, char **argv)
{
    if (argc < 1) {
        fprintf(stderr, "usage: plugin-mgr pkg <verify FILE.xil|unpack FILE.xil DIR>\n");
        return 2;
    }
    if (!strcmp(argv[0], "verify")) {
        if (argc < 2) { fprintf(stderr, "usage: plugin-mgr pkg verify FILE.xil\n"); return 2; }
        struct pkg_reader r;
        if (pkg_reader_open_path(argv[1], &r) != 0) {
            fprintf(stderr, "FAIL cannot open %s\n", argv[1]);
            return 1;
        }
        struct pkg_info *pi = malloc(sizeof(*pi));
        if (!pi) { pkg_reader_close(&r); fprintf(stderr, "FAIL out of memory\n"); return 1; }
        char err[128];
        int rc = pkg_parse(&r, pi, err, sizeof(err));
        if (rc == 0 && pkg_verify_all(&r, pi, err, sizeof(err)) != 0) rc = -1;
        pkg_reader_close(&r);
        if (rc != 0) {
            fprintf(stderr, "FAIL %s\n", err);
            free(pi);
            return 1;
        }
        printf("OK id=%s name=%s version=%s entry=%s cfg=%d cfg_default=%s compressed=%d stored=%llu payload=%llu package=%llu\n",
               pi->id, pi->name, pi->version, pi->entry, pi->cfg,
               pi->cfg_default[0] ? pi->cfg_default : "-", (pi->flags & 1u) ? 1 : 0,
               pi->stored_size ? pi->stored_size : pi->payload_size, pi->payload_size, r.size);
        printf("manifest_sha256=%s\npayload_sha256=%s\n", pi->manifest_sha, pi->payload_sha);
        free(pi);
        return 0;
    }
    if (!strcmp(argv[0], "unpack")) {
        if (argc < 3) { fprintf(stderr, "usage: plugin-mgr pkg unpack FILE.xil DIR\n"); return 2; }
        if (argv[2][0] != '/' || strstr(argv[2], "..")) {
            fprintf(stderr, "FAIL dest must be an absolute path without '..'\n");
            return 2;
        }
        struct pkg_reader r;
        if (pkg_reader_open_path(argv[1], &r) != 0) {
            fprintf(stderr, "FAIL cannot open %s\n", argv[1]);
            return 1;
        }
        struct pkg_info *pi = malloc(sizeof(*pi));
        struct pkg_info *fresh = malloc(sizeof(*fresh));
        if (!pi || !fresh) {
            pkg_reader_close(&r); free(pi); free(fresh);
            fprintf(stderr, "FAIL out of memory\n");
            return 1;
        }
        char err[128];
        int rc = pkg_parse(&r, pi, err, sizeof(err));
        pkg_reader_close(&r);
        if (rc != 0) {
            fprintf(stderr, "FAIL %s\n", err);
            free(pi); free(fresh);
            return 1;
        }
        mkdir_p(argv[2], 0755);
        struct pkg_ref ref;
        memset(&ref, 0, sizeof(ref));
        snprintf(ref.id, sizeof(ref.id), "%s", pi->id);
        const char *base = strrchr(argv[1], '/');
        snprintf(ref.name, sizeof(ref.name), "%s", base ? base + 1 : argv[1]);
        ref.is_fat = 0;
        ref.path = argv[1];
        const char *bn = base ? base + 1 : argv[1];
        if (pkg_cfg_base_from_name(bn, ref.cfg_base) == 0) {
            if (base)
                snprintf(ref.cfg_disk, sizeof(ref.cfg_disk), "%.*s/%s", (int)(base - argv[1]), argv[1], ref.cfg_base);
            else
                snprintf(ref.cfg_disk, sizeof(ref.cfg_disk), "%s", ref.cfg_base);
            if (access(ref.cfg_disk, R_OK) == 0) ref.cfg_file_present = 1;
        }
        int nf = 0;
        rc = pkg_extract_ref(&ref, argv[2], fresh, NULL, &nf, err, sizeof(err));
        if (rc == 0) {
            printf("OK unpacked id=%s version=%s entry=%s cfg=%s files=%d dir=%s\n",
                   fresh->id, fresh->version, fresh->entry,
                   fresh->cfg ? fresh->cfg_default[0] ? fresh->cfg_default : "(generated default)" : "-",
                   nf, argv[2]);
        } else {
            fprintf(stderr, "FAIL %s\n", err);
        }
        free(pi); free(fresh);
        return rc == 0 ? 0 : 1;
    }
    fprintf(stderr, "unknown pkg command: %s\n", argv[0]);
    return 2;
}

static int tcp_port_open(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int r = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (r < 0 && errno != EINPROGRESS) { close(fd); return 0; }
    if (r < 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 300000;
        r = select(fd + 1, NULL, &wfds, NULL, &tv);
        if (r <= 0) { close(fd); return 0; }
        int err = 0;
        socklen_t len = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&err, &len) < 0 || err != 0) {
            close(fd);
            return 0;
        }
    }
    close(fd);
    return 1;
}

static int path_eq(const char *a, const char *b)
{
    return strcasecmp(a, b) == 0;
}

/* ------------------------------------------------------------------ */
/* process management                                                  */
/* ------------------------------------------------------------------ */
static void stop_plugin(struct plugin *p)
{
    if (p->pid <= 0) return;
    pid_t pid = p->pid;
    kill(-pid, SIGTERM);
    kill(pid, SIGTERM);
    for (int i = 0; i < 20; i++) {
        int st;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) { p->pid = 0; return; }
        sleep_ms(50);
    }
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    p->pid = 0;
}

static int spawn_plugin(struct plugin *p)
{
    char entry[400];
    snprintf(entry, sizeof(entry), "%s/%s", p->stage, p->entry);
    if (access(entry, X_OK) != 0) {
        logmsg("plugin %s: entry %s missing/not executable", p->id, p->entry);
        return -1;
    }
    plugin_cache_prepare(p->id);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setsid();
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        chdir(p->stage);
        int in = open("/dev/null", O_RDONLY);
        if (in >= 0) { dup2(in, 0); if (in > 2) close(in); }
        char logp[160];
        snprintf(logp, sizeof(logp), "/tmp/log/plugin-%s.log", p->id);
        int lf = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); if (lf > 2) close(lf); }
        else { int nf = open("/dev/null", O_WRONLY); if (nf >= 0) { dup2(nf, 1); dup2(nf, 2); if (nf > 2) close(nf); } }
        setenv("PATH", "/sbin:/bin:/usr/sbin:/usr/bin", 1);
        setenv("HOME", "/", 1);
        setenv("TERM", "linux", 1);
        setenv("PLUGIN_DIR", p->stage, 1);
        char cachepath[160];
        plugin_cache_path(p->id, cachepath, sizeof(cachepath));
        setenv("PLUGIN_CACHE", cachepath, 1);
        setenv("PLUGIN_TMPDIR", cachepath, 1);
        setenv("TMPDIR", cachepath, 1);
        setenv("TMP", cachepath, 1);
        setenv("TEMP", cachepath, 1);
        if (p->cfg && p->cfg_base[0]) {
            char cfgpath[400];
            snprintf(cfgpath, sizeof(cfgpath), "%s/%s", p->stage, p->cfg_base);
            setenv("PLUGIN_CFG", cfgpath, 1);
            if (p->cfg_disk[0]) setenv("PLUGIN_CFG_DISK", p->cfg_disk, 1);
            else unsetenv("PLUGIN_CFG_DISK");
        } else {
            unsetenv("PLUGIN_CFG");
            unsetenv("PLUGIN_CFG_DISK");
        }
        /* never leak plugin-mgr fds (ctl client/listen socket, image fd) into plugins */
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execl(entry, entry, (char *)NULL);
        _exit(127);
    }
    p->pid = pid;
    p->started = now_ms();
    logmsg("plugin %s started pid=%d (%s v%s)", p->id, (int)pid, p->name, p->version);
    return 0;
}

static void reap_plugins(void)
{
    for (;;) {
        int st;
        pid_t r = waitpid(-1, &st, WNOHANG);
        if (r <= 0) break;
        for (int i = 0; i < g_nplugins; i++) {
            struct plugin *p = &g_plugins[i];
            if (p->pid != r) continue;
            long long ran = now_ms() - p->started;
            int code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1);
            logmsg("plugin %s pid=%d exited code=%d after %lldms", p->id, (int)r, code, ran);
            p->pid = 0;
            if (p->trial && (now_ms() - p->trial_start) < 5000 && p->has_old) {
                uint64_t bad_sig = p->sig;
                logmsg("plugin %s: new v%s failed, rolling back to v%s", p->id, p->version, p->old_version);
                rm_rf(p->stage);
                if (rename(p->old_stage, p->stage) != 0)
                    logmsg("plugin %s: rollback rename failed: %s", p->id, strerror(errno));
                snprintf(p->entry, sizeof(p->entry), "%s", p->old_entry);
                int au = state_autostart(p->id);
                p->autostart = au >= 0 ? au : p->old_autostart;
                p->sig = p->old_sig;
                snprintf(p->version, sizeof(p->version), "%s", p->old_version);
                p->source = p->old_source;
                p->health_port = p->old_health_port;
                p->packaged = p->old_packaged;
                snprintf(p->pkg_name, sizeof(p->pkg_name), "%s", p->old_pkg_name);
                p->cfg = p->old_cfg;
                snprintf(p->cfg_base, sizeof(p->cfg_base), "%s", p->old_cfg_base);
                snprintf(p->cfg_disk, sizeof(p->cfg_disk), "%s", p->old_cfg_disk);
                p->pkg_size = p->old_pkg_size;
                p->has_old = 0;
                p->trial = 0;
                p->fails = 0;
                p->next_start = 0;
                plugin_capture_files(p);
                p->failed_sig = bad_sig;
                p->has_failed_sig = 1;
                p->has_update = 1;
                p->disk_sig = bad_sig;
            } else {
                if (ran < 5000) p->fails++; else p->fails = 0;
                long long backoff = 2000 + (long long)p->fails * 3000;
                if (backoff > 30000) backoff = 30000;
                p->next_start = now_ms() + backoff;
            }
            break;
        }
    }
}

static void supervise(void)
{
    long long now = now_ms();
    reap_plugins();
    now = now_ms();
    static long long last_cache_check = 0;
    if (now - last_cache_check >= 1000) {
        last_cache_check = now;
        for (int i = 0; i < g_nplugins; i++)
            if (g_plugins[i].loaded) plugin_cache_enforce(g_plugins[i].id);
    }
    for (int i = 0; i < g_nplugins; i++) {
        struct plugin *p = &g_plugins[i];
        if (p->trial && p->pid > 0 && (now - p->trial_start) >= 5000) {
            int healthy = 1;
            if (p->health_port > 0 && !tcp_port_open(p->health_port)) {
                healthy = 0;
                logmsg("plugin %s: v%s health check port %d failed", p->id, p->version, p->health_port);
            }
            if (!healthy) {
                uint64_t bad_sig = p->sig;
                stop_plugin(p);
                if (p->has_old) {
                    logmsg("plugin %s: new v%s failed health check, rolling back to v%s", p->id, p->version, p->old_version);
                    rm_rf(p->stage);
                    if (rename(p->old_stage, p->stage) != 0)
                        logmsg("plugin %s: rollback rename failed: %s", p->id, strerror(errno));
                    snprintf(p->entry, sizeof(p->entry), "%s", p->old_entry);
                    int au = state_autostart(p->id);
                    p->autostart = au >= 0 ? au : p->old_autostart;
                    p->sig = p->old_sig;
                    snprintf(p->version, sizeof(p->version), "%s", p->old_version);
                    p->source = p->old_source;
                    p->health_port = p->old_health_port;
                    p->packaged = p->old_packaged;
                    snprintf(p->pkg_name, sizeof(p->pkg_name), "%s", p->old_pkg_name);
                    p->cfg = p->old_cfg;
                    snprintf(p->cfg_base, sizeof(p->cfg_base), "%s", p->old_cfg_base);
                    snprintf(p->cfg_disk, sizeof(p->cfg_disk), "%s", p->old_cfg_disk);
                    p->pkg_size = p->old_pkg_size;
                    p->has_old = 0;
                    p->fails = 0;
                    p->next_start = 0;
                    plugin_capture_files(p);
                } else {
                    rm_rf(p->stage);
                    p->loaded = 0;
                    p->fails++;
                    p->next_start = now_ms() + 30000;
                }
                p->trial = 0;
                p->failed_sig = bad_sig;
                p->has_failed_sig = 1;
                p->has_update = 1;
                p->disk_sig = bad_sig;
            } else {
                p->trial = 0;
                if (p->has_old) { rm_rf(p->old_stage); p->has_old = 0; }
                logmsg("plugin %s v%s stable after update", p->id, p->version);
            }
        }
        if (p->loaded && p->autostart && p->enabled && !p->manual_stop && p->pid == 0 && now >= p->next_start)
            spawn_plugin(p);
    }
}

/* ------------------------------------------------------------------ */
/* apply / update / remove plugins                                     */
/* ------------------------------------------------------------------ */
static struct plugin *find_plugin(const char *id)
{
    for (int i = 0; i < g_nplugins; i++)
        if (!strcasecmp(g_plugins[i].id, id)) return &g_plugins[i];
    return NULL;
}

static struct plugin *add_plugin(const char *id)
{
    if (g_nplugins >= MAX_PLUGINS) return NULL;
    struct plugin *p = &g_plugins[g_nplugins++];
    memset(p, 0, sizeof(*p));
    snprintf(p->id, sizeof(p->id), "%s", id);
    snprintf(p->stage, sizeof(p->stage), "%s/%s", PLUG_DIR, id);
    snprintf(p->old_stage, sizeof(p->old_stage), "%s/%s", OLD_DIR, id);
    p->enabled = state_enabled(id);
    return p;
}

static void remove_plugin_at(int idx)
{
    struct plugin *p = &g_plugins[idx];
    logmsg("plugin %s no longer present in any source, stopping", p->id);
    stop_plugin(p);
    rm_rf(p->stage);
    rm_rf(p->old_stage);
    plugin_cache_remove(p->id);
    if (idx < g_nplugins - 1)
        memmove(&g_plugins[idx], &g_plugins[idx + 1], (size_t)(g_nplugins - idx - 1) * sizeof(struct plugin));
    g_nplugins--;
}

static void plugin_capture_dir(struct plugin *p, const char *dir, const char *rel, int depth)
{
    if (depth > 4 || p->nfiles >= MAX_FILES) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && p->nfiles < MAX_FILES) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (strstr(de->d_name, "..") || strchr(de->d_name, '/')) continue;
        char path[400], rch[80];
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path)) continue;
        if (rel[0]) snprintf(rch, sizeof(rch), "%s/%s", rel, de->d_name);
        else snprintf(rch, sizeof(rch), "%s", de->d_name);
        if (strlen(rch) >= sizeof(p->files[0].path)) continue;
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (strlen(rch) < 40) plugin_capture_dir(p, path, rch, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (!rel[0] && !strcasecmp(de->d_name, "PLUGIN.CFG")) continue;
            if (p->cfg && !rel[0] && !strcasecmp(de->d_name, p->cfg_base)) continue;
            snprintf(p->files[p->nfiles].path, sizeof(p->files[0].path), "%s", rch);
            p->files[p->nfiles].size = (unsigned)st.st_size;
            p->files[p->nfiles].mode = (unsigned)(st.st_mode & 0777);
            p->nfiles++;
        }
    }
    closedir(d);
}

static void plugin_capture_files(struct plugin *p)
{
    p->nfiles = 0;
    if (p->loaded) plugin_capture_dir(p, p->stage, "", 0);
}

static int apply_plugin(struct plugin *p, struct fatfs *fs, unsigned dirclus,
                        const char *local_dir, struct cfg *cfg, uint64_t sig, int source,
                        const struct pkg_ref *pkg)
{
    logmsg("plugin %s: applying v%s (sig=%016llx source=%s%s%s)", p->id, cfg->version,
           (unsigned long long)sig, source ? "local" : "usb",
           pkg ? " package=" : "", pkg ? pkg->name : "");
    int was_running = p->loaded && p->enabled && p->pid > 0;
    stop_plugin(p);

    int had_stage = dir_exists(p->stage);
    if (p->loaded) {
        p->has_old = 1;
        snprintf(p->old_entry, sizeof(p->old_entry), "%s", p->entry);
        p->old_autostart = p->autostart;
        p->old_sig = p->sig;
        snprintf(p->old_version, sizeof(p->old_version), "%s", p->version);
        p->old_source = p->source;
        p->old_health_port = p->health_port;
        p->old_packaged = p->packaged;
        snprintf(p->old_pkg_name, sizeof(p->old_pkg_name), "%s", p->pkg_name);
        p->old_cfg = p->cfg;
        snprintf(p->old_cfg_base, sizeof(p->old_cfg_base), "%s", p->cfg_base);
        snprintf(p->old_cfg_disk, sizeof(p->old_cfg_disk), "%s", p->cfg_disk);
        p->old_pkg_size = p->pkg_size;
    } else {
        p->has_old = 0;
    }
    if (had_stage) {
        rm_rf(p->old_stage);
        if (rename(p->stage, p->old_stage) != 0) {
            logmsg("plugin %s: rotate stage failed: %s", p->id, strerror(errno));
            p->has_old = 0;
            return -1;
        }
    }
    if (mkdir(p->stage, 0755) != 0 && errno != EEXIST) {
        logmsg("plugin %s: mkdir stage failed: %s", p->id, strerror(errno));
        if (had_stage) rename(p->old_stage, p->stage);
        p->has_old = 0;
        return -1;
    }

    struct file_ent *files = calloc(MAX_FILES, sizeof(struct file_ent));
    if (!files) { rm_rf(p->stage); return -1; }
    int ok = 1, nfiles = 0;
    if (pkg) {
        struct pkg_info fresh;
        char perrmsg[128];
        if (pkg_extract_ref(pkg, p->stage, &fresh, files, &nfiles, perrmsg, sizeof(perrmsg)) != 0) {
            logmsg("plugin %s: package extract failed: %s", p->id, perrmsg);
            ok = 0;
        }
    } else if (source) {
        struct lcopy_ctx cc;
        memset(&cc, 0, sizeof(cc));
        cc.files = files; cc.stage = p->stage;
        copy_local_tree(&cc, local_dir, "");
        ok = !cc.err;
        nfiles = cc.nfiles;
        if (cc.err) logmsg("plugin %s: local copy error (too many files or I/O)", p->id);
    } else {
        struct copy_ctx cc;
        memset(&cc, 0, sizeof(cc));
        cc.fs = fs; cc.files = files; cc.stage = p->stage;
        copy_tree(&cc, dirclus, "");
        ok = !cc.err;
        nfiles = cc.nfiles;
        if (cc.err) logmsg("plugin %s: copy error (too many files or I/O)", p->id);
    }

    if (ok && !pkg) {
        for (int i = 0; i < cfg->nhashes; i++) {
            int found = 0;
            for (int j = 0; j < nfiles; j++) {
                if (path_eq(files[j].path, cfg->hashes[i].path)) {
                    found = 1;
                    if (strcasecmp(files[j].hex, cfg->hashes[i].hex) != 0) {
                        logmsg("plugin %s: sha256 mismatch for %s", p->id, cfg->hashes[i].path);
                        ok = 0;
                    }
                    break;
                }
            }
            if (!found) {
                logmsg("plugin %s: manifest file missing: %s", p->id, cfg->hashes[i].path);
                ok = 0;
            }
            if (!ok) break;
        }
    }
    int entry_found = 0;
    if (ok) {
        for (int j = 0; j < nfiles; j++)
            if (path_eq(files[j].path, cfg->entry)) { entry_found = 1; break; }
        if (!entry_found) {
            logmsg("plugin %s: entry not found in plugin dir: %s", p->id, cfg->entry);
            ok = 0;
        }
    }
    if (!ok) {
        rm_rf(p->stage);
        if (had_stage) {
            if (rename(p->old_stage, p->stage) != 0)
                logmsg("plugin %s: restore stage failed: %s", p->id, strerror(errno));
            p->has_old = 0;
            if (p->loaded && p->autostart && p->enabled && !p->manual_stop) p->next_start = 0;
        }
        free(files);
        return -1;
    }
    free(files);

    int has_cfg = 0;
    if (pkg && pkg->cfg_base[0]) {
        char cfgsnap[400];
        snprintf(cfgsnap, sizeof(cfgsnap), "%s/%s", p->stage, pkg->cfg_base);
        if (access(cfgsnap, R_OK) == 0) has_cfg = 1;
    }

    snprintf(p->name, sizeof(p->name), "%s", cfg->name);
    snprintf(p->version, sizeof(p->version), "%s", cfg->version);
    snprintf(p->entry, sizeof(p->entry), "%s", cfg->entry);
    int autostart_override = state_autostart(p->id);
    p->autostart = autostart_override >= 0 ? autostart_override : cfg->autostart;
    if (autostart_override >= 0)
        logmsg("plugin %s: autostart override=%d (manifest=%d)", p->id, autostart_override, cfg->autostart);
    p->sig = sig;
    p->source = source;
    p->health_port = cfg->health_port;
    p->packaged = pkg ? 1 : 0;
    snprintf(p->pkg_name, sizeof(p->pkg_name), "%s", pkg ? pkg->name : "");
    p->cfg = has_cfg;
    snprintf(p->cfg_base, sizeof(p->cfg_base), "%s", has_cfg ? pkg->cfg_base : "");
    snprintf(p->cfg_disk, sizeof(p->cfg_disk), "%s", has_cfg ? pkg->cfg_disk : "");
    p->pkg_size = pkg ? pkg->package_size : 0;
    p->loaded = 1;
    plugin_cache_prepare(p->id);
    plugin_capture_files(p);
    p->has_failed_sig = 0;
    p->fails = 0;
    p->next_start = 0;
    p->trial = 0;
    p->manual_stop = 0;
    if (p->enabled && (p->autostart || was_running)) {
        if (spawn_plugin(p) == 0) {
            if (p->has_old || p->health_port > 0) { p->trial = 1; p->trial_start = now_ms(); }
        } else if (p->has_old) {
            rm_rf(p->stage);
            rename(p->old_stage, p->stage);
            snprintf(p->entry, sizeof(p->entry), "%s", p->old_entry);
            int au = state_autostart(p->id);
            p->autostart = au >= 0 ? au : p->old_autostart;
            p->sig = p->old_sig;
            snprintf(p->version, sizeof(p->version), "%s", p->old_version);
            p->source = p->old_source;
            p->health_port = p->old_health_port;
            p->packaged = p->old_packaged;
            snprintf(p->pkg_name, sizeof(p->pkg_name), "%s", p->old_pkg_name);
            p->cfg = p->old_cfg;
            snprintf(p->cfg_base, sizeof(p->cfg_base), "%s", p->old_cfg_base);
            snprintf(p->cfg_disk, sizeof(p->cfg_disk), "%s", p->old_cfg_disk);
            p->pkg_size = p->old_pkg_size;
            p->has_old = 0;
            p->next_start = 0;
            plugin_capture_files(p);
            logmsg("plugin %s: spawn failed, rolled back to v%s", p->id, p->version);
            return -1;
        }
    } else if (p->has_old) {
        rm_rf(p->old_stage);
        p->has_old = 0;
    }
    logmsg("plugin %s: applied name=%s v%s autostart=%d enabled=%d source=%s%s%s pid=%d",
           p->id, p->name, p->version, p->autostart, p->enabled,
           p->source ? "local" : "usb", p->packaged ? " package=" : "",
           p->packaged ? p->pkg_name : "", (int)p->pid);
    return 0;
}

/* ---- plugin candidates from local .xil packages ---- */
struct pkg_cand {
    char id[24];
    char name[64];           /* package filename */
    char display[24];        /* manifest name */
    char version[32];
    char entry[64];
    int autostart;
    int health_port;
    char path[400];          /* local package path */
    int is_fat;
    struct dent dent;
    char cfg_base[64];       /* same-name cfg file, e.g. SSH.cfg */
    char cfg_disk[400];      /* local cfg path */
    int cfg_file_present;
    struct dent cfg_dent;    /* FAT cfg dent */
    uint64_t sig;            /* combined package + cfg signature */
    long long mtime;
    unsigned long long pkg_size; /* .xil package file size */
};

static int pkg_ver_cmp(const char *a, const char *b)
{
    const char *pa = a, *pb = b;
    while (*pa && *pb) {
        if (isdigit((unsigned char)*pa) && isdigit((unsigned char)*pb)) {
            while (*pa == '0') pa++;
            while (*pb == '0') pb++;
            const char *ea = pa, *eb = pb;
            while (isdigit((unsigned char)*ea)) ea++;
            while (isdigit((unsigned char)*eb)) eb++;
            size_t la = (size_t)(ea - pa), lb = (size_t)(eb - pb);
            if (la != lb) return la < lb ? -1 : 1;
            int c = la ? memcmp(pa, pb, la) : 0;
            if (c) return c < 0 ? -1 : 1;
            pa = ea;
            pb = eb;
        } else {
            int ca = tolower((unsigned char)*pa), cb = tolower((unsigned char)*pb);
            if (ca != cb) return ca < cb ? -1 : 1;
            pa++;
            pb++;
        }
    }
    if (*pa || *pb) return *pa ? 1 : -1;
    return 0;
}

static int cand_find(const struct pkg_cand *arr, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (!strcasecmp(arr[i].id, id)) return 1;
    return 0;
}

static void cand_keep_best(struct pkg_cand *arr, int *n, int max, const struct pkg_cand *c)
{
    for (int i = 0; i < *n; i++) {
        if (strcasecmp(arr[i].id, c->id) != 0) continue;
        int cmp = pkg_ver_cmp(c->version, arr[i].version);
        if (cmp > 0 || (cmp == 0 && (c->mtime > arr[i].mtime ||
            (c->mtime == arr[i].mtime && strcasecmp(c->name, arr[i].name) < 0))))
            arr[i] = *c;
        return;
    }
    if (*n < max) arr[(*n)++] = *c;
}

static void cand_from_info(const struct pkg_info *pi, struct pkg_cand *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->id, sizeof(c->id), "%s", pi->id);
    snprintf(c->display, sizeof(c->display), "%s", pi->name);
    snprintf(c->version, sizeof(c->version), "%s", pi->version);
    snprintf(c->entry, sizeof(c->entry), "%s", pi->entry);
    c->autostart = pi->autostart;
    c->health_port = pi->health_port;
    c->pkg_size = pi->package_size;
}

/* Candidate signature = package content + same-name cfg hash (actual or
 * predicted default when cfg=1 and the cfg file has not been created yet). */
static uint64_t pkg_disk_candidate_sig(const struct pkg_info *pi, int cfg_exists, const char *cfg_hex)
{
    char hex[65] = "";
    if (cfg_exists && cfg_hex && cfg_hex[0]) {
        snprintf(hex, sizeof(hex), "%s", cfg_hex);
    } else if (pi->cfg) {
        if (pkg_default_cfg_sha(pi, hex) != 0) hex[0] = 0;
    }
    return pkg_candidate_sig(pi, hex);
}

static int collect_local_pkgs(struct pkg_cand *arr, int max)
{
    int n = 0;
    DIR *d = opendir(PKG_LOCAL_DIR);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' || !pkg_has_ext_xil(de->d_name)) continue;
        char cfg_base[64];
        if (pkg_cfg_base_from_name(de->d_name, cfg_base) != 0) continue;
        char path[400];
        if (snprintf(path, sizeof(path), "%s/%s", PKG_LOCAL_DIR, de->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (st.st_size < PKG_HDR_SIZE || st.st_size > PKG_MAX_SIZE) continue;
        uint64_t stat_sig = pkg_local_file_sig(path, &st);
        char key[420];
        snprintf(key, sizeof(key), "L:%s", path);
        struct pkg_info *pi = pkg_cache_get(key, de->d_name, stat_sig, 0, path, NULL, NULL);
        if (!pi) continue;
        struct pkg_cand c;
        cand_from_info(pi, &c);
        snprintf(c.name, sizeof(c.name), "%s", de->d_name);
        snprintf(c.path, sizeof(c.path), "%s", path);
        snprintf(c.cfg_base, sizeof(c.cfg_base), "%s", cfg_base);
        snprintf(c.cfg_disk, sizeof(c.cfg_disk), "%s/%s", PKG_LOCAL_DIR, cfg_base);
        c.is_fat = 0;
        c.mtime = (long long)st.st_mtime;
        char cfg_hex[65] = "";
        int cfg_rc = pkg_sha256_file(c.cfg_disk, cfg_hex);
        int cfg_exists = cfg_rc != 0; /* 1 = hashed, -1 = exists but invalid */
        if (cfg_rc < 0) cfg_hex[0] = 0;
        c.cfg_file_present = cfg_rc == 1;
        c.sig = pkg_disk_candidate_sig(pi, cfg_exists, cfg_hex);
        cand_keep_best(arr, &n, max, &c);
    }
    closedir(d);
    return n;
}

static int is_force_reload(const struct plugin *p)
{
    return g_reload_id[0] && !strcasecmp(g_reload_id, p->id);
}

/* Decide whether a disk candidate should be applied now.  A loaded plugin is
 * an in-memory snapshot: disk changes only set has_update until RELOAD. */
static int plugin_should_apply(struct plugin *p, uint64_t sig, const char *label)
{
    int force = is_force_reload(p);
    if (p->loaded) {
        if (p->sig == sig && !force) {
            if (p->has_update) {
                p->has_update = 0;
                logmsg("plugin %s: disk matches loaded version, update flag cleared", p->id);
            }
            return 0;
        }
        if (!force) {
            if (!p->has_update || p->disk_sig != sig) {
                p->has_update = 1;
                p->disk_sig = sig;
                logmsg("plugin %s: disk changed (%s), loaded version stays active until reload", p->id, label);
            }
            return 0;
        }
        return 1;
    }
    if (!force && p->has_failed_sig && p->failed_sig == sig) return 0;
    return 1;
}

static void plugin_apply_result(struct plugin *p, uint64_t sig, int ok)
{
    int force = is_force_reload(p);
    if (ok) {
        p->has_update = 0;
        p->disk_sig = sig;
        if (force) g_reload_result = 1;
    } else {
        p->failed_sig = sig;
        p->has_failed_sig = 1;
        if (force) {
            g_reload_result = -1;
            p->disk_sig = sig;
            p->has_update = 1;
        }
    }
}

static void process_pkg_cand(const struct pkg_cand *c, int source, struct fatfs *fs, int *seen)
{
    struct plugin *p = find_plugin(c->id);
    if (p) seen[(int)(p - g_plugins)] = 1;
    if (p) {
        if (!plugin_should_apply(p, c->sig, c->name)) return;
    } else {
        p = add_plugin(c->id);
        if (!p) return;
        seen[(int)(p - g_plugins)] = 1;
    }
    struct cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.name, sizeof(cfg.name), "%s", c->display);
    snprintf(cfg.version, sizeof(cfg.version), "%s", c->version);
    snprintf(cfg.entry, sizeof(cfg.entry), "%s", c->entry);
    cfg.autostart = c->autostart;
    cfg.health_port = c->health_port;
    struct pkg_ref ref;
    memset(&ref, 0, sizeof(ref));
    snprintf(ref.id, sizeof(ref.id), "%s", c->id);
    snprintf(ref.name, sizeof(ref.name), "%s", c->name);
    ref.is_fat = c->is_fat;
    ref.path = c->is_fat ? NULL : c->path;
    ref.fs = c->is_fat ? fs : NULL;
    ref.dent = c->dent;
    snprintf(ref.cfg_base, sizeof(ref.cfg_base), "%s", c->cfg_base);
    snprintf(ref.cfg_disk, sizeof(ref.cfg_disk), "%s", c->cfg_disk);
    ref.cfg_file_present = c->cfg_file_present;
    ref.cfg_dent = c->cfg_dent;
    ref.package_size = c->pkg_size;
    int ok = apply_plugin(p, NULL, 0, NULL, &cfg, c->sig, source, &ref) == 0;
    plugin_apply_result(p, c->sig, ok);
}

static void scan_and_apply(void)
{
    struct pkg_cand *lp = calloc(32, sizeof(*lp));
    int nlp = lp ? collect_local_pkgs(lp, 32) : 0;
    int seen[MAX_PLUGINS];
    memset(seen, 0, sizeof(seen));

    /* local packages: /mnt/userdata/plugins *.xil */
    for (int i = 0; i < nlp; i++)
        process_pkg_cand(&lp[i], 1, NULL, seen);

    free(lp);
    for (int i = g_nplugins - 1; i >= 0; i--) {
        if (i < MAX_PLUGINS && !seen[i]) {
            remove_plugin_at(i);
        }
    }
}

static int pkg_copy_file(const char *src, const char *dst)
{
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { close(in); return -1; }
    unsigned char buf[4096];
    int rc = 0;
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; rc = -1; break; }
        if (n == 0) break;
        size_t w = 0;
        while (w < (size_t)n) {
            ssize_t m = write(out, buf + w, (size_t)n - w);
            if (m < 0) { if (errno == EINTR) continue; rc = -1; break; }
            if (m == 0) { rc = -1; break; }
            w += (size_t)m;
        }
        if (rc) break;
    }
    close(in);
    if (close(out) != 0) rc = -1;
    if (rc != 0) unlink(dst);
    return rc;
}

/* Validate a .xil package, store it as /mnt/userdata/plugins/<ID>.xil and apply it. */
static int install_package(const char *src, char *msg, size_t msgsz,
                           char *out_id, size_t idsz, char *out_ver, size_t versz,
                           int *out_files, unsigned long long *out_bytes, int *out_plugins,
                           int *out_pending, char *out_loaded_ver, size_t lvsiz)
{
    int is_inbox = !strcmp(src, PKG_INBOX);
    if (!src[0] || src[0] != '/' || strlen(src) >= 380 || strstr(src, "..")) {
        snprintf(msg, msgsz, "invalid package path");
        return -1;
    }
    struct pkg_reader r;
    if (pkg_reader_open_path(src, &r) != 0) {
        snprintf(msg, msgsz, "cannot open package (size must be 128..2097152 bytes)");
        if (is_inbox) unlink(src);
        return -1;
    }
    struct pkg_info *pi = malloc(sizeof(*pi));
    if (!pi) {
        pkg_reader_close(&r);
        snprintf(msg, msgsz, "out of memory");
        if (is_inbox) unlink(src);
        return -1;
    }
    char err[128];
    int rc = pkg_parse(&r, pi, err, sizeof(err));
    if (rc == 0 && pkg_verify_all(&r, pi, err, sizeof(err)) != 0) rc = -1;
    pkg_reader_close(&r);
    if (rc != 0) {
        snprintf(msg, msgsz, "%s", err[0] ? err : "invalid package");
        free(pi);
        if (is_inbox) unlink(src);
        return -1;
    }
    mkdir_p(PKG_LOCAL_DIR, 0755);
    char target[420], tmp[440];
    snprintf(target, sizeof(target), "%s/%s%s", PKG_LOCAL_DIR, pi->id, PKG_SUFFIX);
    snprintf(tmp, sizeof(tmp), "%s/.install.tmp", PKG_LOCAL_DIR);
    if (strcmp(src, target) != 0) {
        if (rename(src, target) != 0) {
            if (pkg_copy_file(src, tmp) != 0 || rename(tmp, target) != 0) {
                unlink(tmp);
                snprintf(msg, msgsz, "cannot store package: %s", strerror(errno));
                free(pi);
                if (is_inbox) unlink(src);
                return -1;
            }
            if (!is_inbox) unlink(src);
        }
    }
    logmsg("package %s: installing id=%s v%s (%d files, %llu bytes)", src, pi->id, pi->version,
           pi->nfiles, pi->payload_size);
    char cfg_path[420], cfg_hex[65] = "";
    snprintf(cfg_path, sizeof(cfg_path), "%s/%s.cfg", PKG_LOCAL_DIR, pi->id);
    int cfg_rc = pkg_sha256_file(cfg_path, cfg_hex);
    int cfg_exists = cfg_rc != 0;
    if (cfg_rc < 0) cfg_hex[0] = 0;
    uint64_t newsig = pkg_disk_candidate_sig(pi, cfg_exists, cfg_hex);
    scan_and_apply();
    struct plugin *p = find_plugin(pi->id);
    int pending = 0;
    if (p && p->loaded && p->sig == newsig) {
        /* applied immediately (new plugin, not-yet-loaded source, or reload) */
    } else if (p && p->loaded && p->has_update && p->disk_sig == newsig) {
        /* running snapshot kept; latest .xil + .cfg wait for Web reload/restart */
        pending = 1;
        logmsg("plugin %s: package v%s stored on disk; loaded v%s unchanged until reload",
               p->id, pi->version, p->version);
    } else {
        snprintf(msg, msgsz, "package verified but apply failed; see /tmp/log/plugin-mgr.log");
        free(pi);
        return -1;
    }
    if (out_id) snprintf(out_id, idsz, "%s", pi->id);
    if (out_ver) snprintf(out_ver, versz, "%s", pi->version);
    if (out_files) *out_files = pi->nfiles;
    if (out_bytes) *out_bytes = pi->payload_size;
    if (out_plugins) *out_plugins = g_nplugins;
    if (out_pending) *out_pending = pending;
    if (out_loaded_ver) snprintf(out_loaded_ver, lvsiz, "%s", p && p->loaded ? p->version : "");
    free(pi);
    return 0;
}

static int remove_local_pkgs_for_id(const char *id)
{
    int removed = 0;
    DIR *d = opendir(PKG_LOCAL_DIR);
    if (!d) return 0;
    struct pkg_info *pi = malloc(sizeof(*pi));
    if (!pi) { closedir(d); return 0; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' || !pkg_has_ext_xil(de->d_name)) continue;
        char path[400];
        if (snprintf(path, sizeof(path), "%s/%s", PKG_LOCAL_DIR, de->d_name) >= (int)sizeof(path)) continue;
        struct pkg_reader r;
        if (pkg_reader_open_path(path, &r) != 0) continue;
        char err[96];
        int rc = pkg_parse(&r, pi, err, sizeof(err));
        pkg_reader_close(&r);
        if (rc == 0 && !strcasecmp(pi->id, id)) {
            if (unlink(path) == 0) {
                removed++;
                char cfgbase[64];
                if (pkg_cfg_base_from_name(de->d_name, cfgbase) == 0) {
                    char cfgpath[400];
                    snprintf(cfgpath, sizeof(cfgpath), "%s/%s", PKG_LOCAL_DIR, cfgbase);
                    unlink(cfgpath);
                }
            }
        }
    }
    free(pi);
    closedir(d);
    return removed;
}

/* ------------------------------------------------------------------ */
/* control socket API + built-in CLI (plugin-mgr ctl ...)             */
/* ------------------------------------------------------------------ */
static char g_ctl_buf[65536];
static size_t g_ctl_len;

static void ctl_reset(void) { g_ctl_len = 0; g_ctl_buf[0] = 0; }

static void ctl_add(const char *fmt, ...)
{
    if (g_ctl_len >= sizeof(g_ctl_buf) - 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_ctl_buf + g_ctl_len, sizeof(g_ctl_buf) - g_ctl_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        g_ctl_len += (size_t)n;
        if (g_ctl_len >= sizeof(g_ctl_buf)) g_ctl_len = sizeof(g_ctl_buf) - 1;
    }
}

static void ctl_add_json_str(const char *str)
{
    ctl_add("\"");
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') ctl_add("\\%c", c);
        else if (c == '\n') ctl_add("\\n");
        else if (c == '\r') ctl_add("\\r");
        else if (c == '\t') ctl_add("\\t");
        else if (c < 32) ctl_add("\\u%04x", c);
        else ctl_add("%c", c);
    }
    ctl_add("\"");
}

static const char *plugin_state_str(const struct plugin *p)
{
    if (!p->enabled) return "disabled";
    if (!p->loaded) return "failed";
    if (p->pid > 0) return "running";
    if (p->manual_stop || !p->autostart) return "stopped";
    if (p->next_start > now_ms()) return "backoff";
    return "starting";
}

/* Sum PSS (proportional set size) from /proc/<pid>/smaps for a process. Returns
 * -1 if smaps/Pss is unavailable. PSS avoids double-counting shared pages. */
static int proc_pss_kb(long pid)
{
    char path[64], line[256];
    snprintf(path, sizeof(path), "/proc/%ld/smaps", pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    long sum = 0;
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Pss:", 4) == 0) {
            char *p = line + 4;
            while (*p == ' ' || *p == '\t') p++;
            long kb = strtol(p, NULL, 10);
            if (kb > 0) sum += kb;
            found = 1;
        }
    }
    fclose(f);
    return found ? (int)sum : -1;
}

/* Sum PSS (or RSS fallback) of all processes in the plugin's process group/session. */
static void plugin_mem_scan(const struct plugin *p, int *mem_kb, int *procs, int *rss_fallback)
{
    *mem_kb = 0;
    *procs = 0;
    *rss_fallback = 0;
    if (p->pid <= 0) return;
    DIR *d = opendir("/proc");
    if (!d) return;
    long target = (long)p->pid;
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0) page_kb = 4;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] < '1' || de->d_name[0] > '9') continue;
        char *end = NULL;
        long pid = strtol(de->d_name, &end, 10);
        if (!end || *end || pid <= 0) continue;
        char path[64], buf[1024];
        snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = 0;
        char *rp = strrchr(buf, ')');
        if (!rp) continue;
        char *save = NULL;
        long pgrp = 0, session = 0, rss_pages = 0;
        int idx = 0;
        for (char *tok = strtok_r(rp + 1, " ", &save); tok; tok = strtok_r(NULL, " ", &save), idx++) {
            if (idx == 2) pgrp = strtol(tok, NULL, 10);
            else if (idx == 3) session = strtol(tok, NULL, 10);
            else if (idx == 21) { rss_pages = strtol(tok, NULL, 10); break; }
        }
        if (pid == target || pgrp == target || session == target) {
            int pss = proc_pss_kb(pid);
            if (pss > 0) {
                *mem_kb += pss;
            } else {
                if (rss_pages > 0) *mem_kb += (int)(rss_pages * page_kb);
                *rss_fallback = 1;
            }
            (*procs)++;
        }
    }
    closedir(d);
}

static void ctl_add_plugin_obj(const struct plugin *p)
{
    int mem_kb = 0, procs = 0, rss_fallback = 0;
    plugin_mem_scan(p, &mem_kb, &procs, &rss_fallback);
    ctl_add("{\"id\":"); ctl_add_json_str(p->id);
    ctl_add(",\"name\":"); ctl_add_json_str(p->name);
    ctl_add(",\"version\":"); ctl_add_json_str(p->version);
    ctl_add(",\"state\":"); ctl_add_json_str(plugin_state_str(p));
    ctl_add(",\"pid\":%d", (int)p->pid);
    ctl_add(",\"loaded\":%s", p->loaded ? "true" : "false");
    ctl_add(",\"enabled\":%s", p->enabled ? "true" : "false");
    ctl_add(",\"autostart\":%s", p->autostart ? "true" : "false");
    ctl_add(",\"manual_stop\":%s", p->manual_stop ? "true" : "false");
    ctl_add(",\"fails\":%d", p->fails);
    ctl_add(",\"source\":\"%s\"", p->source ? "local" : "usb");
    ctl_add(",\"packaged\":%s", p->packaged ? "true" : "false");
    ctl_add(",\"format\":\"%s\"", p->packaged ? "package" : "directory");
    ctl_add(",\"pkg\":"); ctl_add_json_str(p->pkg_name);
    ctl_add(",\"cfg\":"); ctl_add_json_str(p->cfg ? p->cfg_base : "");
    ctl_add(",\"cfg_disk\":"); ctl_add_json_str(p->cfg ? p->cfg_disk : "");
    ctl_add(",\"has_update\":%s", p->has_update ? "true" : "false");
    ctl_add(",\"pkg_size\":%llu", p->pkg_size);
    ctl_add(",\"mem_kb\":%d,\"procs\":%d,\"mem_mode\":\"%s\"",
            mem_kb, procs, (procs > 0 && !rss_fallback) ? "pss" : "rss");
    ctl_add(",\"health_port\":%d", p->health_port);
    ctl_add(",\"files\":[");
    for (int i = 0; i < p->nfiles; i++) {
        if (i) ctl_add(",");
        ctl_add("{\"path\":"); ctl_add_json_str(p->files[i].path);
        ctl_add(",\"size\":%u,\"mode\":\"%04o\"}", p->files[i].size, p->files[i].mode);
    }
    ctl_add("]");
    ctl_add(",\"has_old\":%s", p->has_old ? "true" : "false");
    ctl_add(",\"trial\":%s", p->trial ? "true" : "false");
    ctl_add(",\"stage\":"); ctl_add_json_str(p->stage);
    ctl_add("}");
}

static struct plugin *find_plugin(const char *id);

static int plugin_cfg_path(struct plugin *p, char *path, size_t pathsz, char *base, size_t basesz)
{
    if (!p || !p->cfg || !p->packaged || p->source != 1) return -1;
    if (p->cfg_disk[0]) {
        size_t plen = strlen(PKG_LOCAL_DIR);
        if (strncmp(p->cfg_disk, PKG_LOCAL_DIR "/", plen + 1) != 0) return -1;
        snprintf(path, pathsz, "%s", p->cfg_disk);
        const char *bn = strrchr(p->cfg_disk, '/');
        snprintf(base, basesz, "%s", bn ? bn + 1 : p->cfg_base);
        return 0;
    }
    if (p->pkg_name[0]) {
        char cb[64];
        if (pkg_cfg_base_from_name(p->pkg_name, cb) == 0) {
            snprintf(path, pathsz, "%s/%s", PKG_LOCAL_DIR, cb);
            snprintf(base, basesz, "%s", cb);
            return 0;
        }
    }
    return -1;
}

static int webcfg_write_atomic(const char *path, const char *data, size_t len)
{
    char tmp[440];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t off = 0;
    int err = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) { if (errno == EINTR) continue; err = 1; break; }
        if (n == 0) { err = 1; break; }
        off += (size_t)n;
    }
    if (fsync(fd) != 0) err = 1;
    if (close(fd) != 0) err = 1;
    if (err || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

static void serve_ctl_client(int cfd)
{
    fcntl(cfd, F_SETFD, FD_CLOEXEC);
    struct timeval rt;
    rt.tv_sec = 1;
    rt.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rt, sizeof(rt));
    char req[512];
    size_t len = 0;
    while (len < sizeof(req) - 1) {
        char c;
        ssize_t n = read(cfd, &c, 1);
        if (n <= 0) break;
        if (c == '\n') break;
        if (c != '\r') req[len++] = c;
    }
    req[len] = 0;
    char *cmd = trim(req);
    char *arg = cmd;
    while (*arg && *arg != ' ') arg++;
    if (*arg) { *arg++ = 0; arg = trim(arg); }
    char *extra = arg;
    while (*extra && *extra != ' ') extra++;
    if (*extra) { *extra++ = 0; extra = trim(extra); } else extra = "";

    ctl_reset();
    if (!strcasecmp(cmd, "LIST")) {
        ctl_add("{\"ok\":true,\"plugins\":[");
        for (int i = 0; i < g_nplugins; i++) {
            if (i) ctl_add(",");
            ctl_add_plugin_obj(&g_plugins[i]);
        }
        ctl_add("]}");
    } else if (!strcasecmp(cmd, "STATUS") || !strcasecmp(cmd, "INFO")) {
        if (!arg[0]) {
            ctl_reset(); ctl_add("{\"ok\":false,\"error\":\"missing plugin id\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            if (!p) { ctl_reset(); ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}"); }
            else { ctl_add("{\"ok\":true,\"plugin\":"); ctl_add_plugin_obj(p); ctl_add("}"); }
        }
    } else if (!strcasecmp(cmd, "START") || !strcasecmp(cmd, "STOP") ||
               !strcasecmp(cmd, "RESTART") || !strcasecmp(cmd, "ENABLE") ||
               !strcasecmp(cmd, "DISABLE")) {
        struct plugin *p = arg[0] ? find_plugin(arg) : NULL;
        if (!p) {
            ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}");
        } else if (!strcasecmp(cmd, "STOP")) {
            stop_plugin(p);
            p->manual_stop = 1;
            if (p->trial) { /* cancel trial: drop stale rollback copy */
                p->trial = 0;
                if (p->has_old) { rm_rf(p->old_stage); p->has_old = 0; }
            }
            ctl_add("{\"ok\":true}");
        } else if (!strcasecmp(cmd, "DISABLE")) {
            stop_plugin(p);
            p->manual_stop = 1;
            if (p->trial) {
                p->trial = 0;
                if (p->has_old) { rm_rf(p->old_stage); p->has_old = 0; }
            }
            p->enabled = 0;
            p->autostart = 0;
            state_set(p->id, 0);
            state_set_autostart(p->id, 0);
            state_save();
            ctl_add("{\"ok\":true}");
        } else if (!strcasecmp(cmd, "ENABLE")) {
            p->enabled = 1;
            p->manual_stop = 0;
            state_set(p->id, 1);
            state_save();
            p->next_start = 0;
            if (p->has_update) {
                /* enabling picks up the latest disk .xil + cfg */
                snprintf(g_reload_id, sizeof(g_reload_id), "%s", p->id);
                g_reload_result = 0;
                scan_and_apply();
                g_reload_id[0] = 0;
                p = find_plugin(arg);
            }
            /* Manual enable always starts the plugin now (even if
             * autostart is off); autostart only controls unattended
             * boot/recovery behavior. */
            if (!p || !p->loaded) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not loaded\"}");
            } else if (p->pid == 0 && spawn_plugin(p) != 0) {
                ctl_add("{\"ok\":false,\"error\":\"spawn failed\"}");
            } else {
                ctl_add("{\"ok\":true}");
            }
        } else if (!strcasecmp(cmd, "START")) {
            if (!p->loaded) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not loaded\"}");
            } else {
                p->enabled = 1;
                p->manual_stop = 0;
                state_set(p->id, 1);
                state_save();
                p->next_start = 0;
                p->fails = 0;
                if (p->pid == 0 && spawn_plugin(p) != 0)
                    ctl_add("{\"ok\":false,\"error\":\"spawn failed\"}");
                else
                    ctl_add("{\"ok\":true}");
            }
        } else { /* RESTART */
            if (!p->loaded) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not loaded\"}");
            } else {
                stop_plugin(p);
                p->enabled = 1;
                p->manual_stop = 0;
                state_set(p->id, 1);
                state_save();
                p->next_start = 0;
                p->fails = 0;
                p->trial = 0;
                if (spawn_plugin(p) != 0)
                    ctl_add("{\"ok\":false,\"error\":\"spawn failed\"}");
                else
                    ctl_add("{\"ok\":true}");
            }
        }
    } else if (!strcasecmp(cmd, "AUTOSTART")) {
        if (!valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else if (strcmp(extra, "0") != 0 && strcmp(extra, "1") != 0) {
            ctl_add("{\"ok\":false,\"error\":\"value must be 0 or 1\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            if (!p) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}");
            } else {
                int on = !strcmp(extra, "1");
                if (on) {
                    /* Turning autostart on also enables and starts the
                     * plugin now, even if it was disabled/stopped. */
                    state_set_autostart(p->id, 1);
                    state_set(p->id, 1);
                    p->enabled = 1;
                    p->autostart = 1;
                    p->manual_stop = 0;
                    p->next_start = 0;
                    p->fails = 0;
                    state_save();
                    if (p->has_update) {
                        snprintf(g_reload_id, sizeof(g_reload_id), "%s", p->id);
                        g_reload_result = 0;
                        scan_and_apply();
                        g_reload_id[0] = 0;
                        p = find_plugin(arg);
                    }
                    int spawn_err = 0;
                    if (!p) spawn_err = 1;
                    else if (p->loaded && p->pid == 0 && spawn_plugin(p) != 0)
                        spawn_err = 1;
                    logmsg("plugin %s: autostart on (enabled+started=%d)", arg, !spawn_err);
                    if (spawn_err) {
                        ctl_add("{\"ok\":false,\"error\":\"spawn failed\"}");
                    } else {
                        ctl_add("{\"ok\":true,\"id\":");
                        ctl_add_json_str(p->id);
                        ctl_add(",\"enabled\":true,\"autostart\":true}");
                    }
                } else {
                    state_set_autostart(p->id, 0);
                    p->autostart = 0;
                    state_save();
                    logmsg("plugin %s: autostart off", p->id);
                    ctl_add("{\"ok\":true,\"id\":");
                    ctl_add_json_str(p->id);
                    ctl_add(",\"enabled\":%s,\"autostart\":false}", p->enabled ? "true" : "false");
                }
            }
        }
    } else if (!strcasecmp(cmd, "SCAN") || !strcasecmp(cmd, "UPDATE") ||
               (!strcasecmp(cmd, "RELOAD") && !arg[0])) {
        scan_and_apply();
        ctl_add("{\"ok\":true,\"plugins\":%d}", g_nplugins);
    } else if (!strcasecmp(cmd, "RELOAD")) {
        if (!valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            if (!p) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}");
            } else {
                snprintf(g_reload_id, sizeof(g_reload_id), "%s", p->id);
                g_reload_result = 0;
                scan_and_apply();
                g_reload_id[0] = 0;
                p = find_plugin(arg);
                if (g_reload_result == 1 && p && p->loaded) {
                    ctl_add("{\"ok\":true,\"reloaded\":"); ctl_add_json_str(p->id);
                    ctl_add(",\"version\":"); ctl_add_json_str(p->version);
                    ctl_add(",\"plugins\":%d}", g_nplugins);
                } else if (g_reload_result == 0) {
                    ctl_add("{\"ok\":false,\"error\":\"no disk source found for reload\"}");
                } else {
                    ctl_add("{\"ok\":false,\"error\":\"reload failed; kept previous version (see /tmp/log/plugin-mgr.log)\"}");
                }
            }
        }
    } else if (!strcasecmp(cmd, "INSTALL") || !strcasecmp(cmd, "INSTALL_PKG")) {
        char id[24] = "", ver[32] = "", msg[160] = "", loaded_ver[32] = "";
        int nf = 0, npl = 0, pending = 0;
        unsigned long long bytes = 0;
        const char *src = arg[0] ? arg : PKG_INBOX;
        if (install_package(src, msg, sizeof(msg), id, sizeof(id), ver, sizeof(ver),
                            &nf, &bytes, &npl, &pending, loaded_ver, sizeof(loaded_ver)) == 0) {
            ctl_add("{\"ok\":true,\"id\":"); ctl_add_json_str(id);
            ctl_add(",\"version\":"); ctl_add_json_str(ver);
            ctl_add(",\"files\":%d,\"bytes\":%llu,\"pending\":%s", nf, bytes, pending ? "true" : "false");
            if (pending) { ctl_add(",\"loaded_version\":"); ctl_add_json_str(loaded_ver); }
            ctl_add(",\"plugins\":%d}", npl);
        } else {
            ctl_add("{\"ok\":false,\"error\":"); ctl_add_json_str(msg[0] ? msg : "install failed");
            ctl_add("}");
        }
    } else if (!strcasecmp(cmd, "UNINSTALL") || !strcasecmp(cmd, "REMOVE")) {
        if (!arg[0] || !valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            char idbuf[24];
            snprintf(idbuf, sizeof(idbuf), "%s", p ? p->id : arg);
            int removed = remove_local_pkgs_for_id(idbuf);
            if (removed) {
                plugin_cache_remove(idbuf);
                scan_and_apply();
                ctl_add("{\"ok\":true,\"uninstalled\":\"local\"}");
            } else {
                ctl_add("{\"ok\":false,\"error\":\"local plugin package not found\"}");
            }
        }
    } else if (!strcasecmp(cmd, "GETCFG")) {
        if (!arg[0] || !valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            char path[420], base[64];
            if (!p) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}");
            } else if (plugin_cfg_path(p, path, sizeof(path), base, sizeof(base)) != 0) {
                ctl_add("{\"ok\":false,\"error\":\"plugin has no editable config\"}");
            } else {
                struct stat st;
                if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
                    ctl_add("{\"ok\":false,\"error\":\"config file not found\"}");
                } else if (st.st_size < 0 || st.st_size > WEB_CFG_MAX) {
                    ctl_add("{\"ok\":false,\"error\":\"config file exceeds 8 KiB web editor limit\"}");
                } else {
                    char *buf = malloc((size_t)st.st_size + 1);
                    size_t got = 0;
                    if (!buf) {
                        ctl_add("{\"ok\":false,\"error\":\"out of memory\"}");
                    } else if (pkg_read_file_limited(path, (unsigned char *)buf, WEB_CFG_MAX, &got) != 0) {
                        free(buf);
                        ctl_add("{\"ok\":false,\"error\":\"cannot read config\"}");
                    } else {
                        buf[got] = 0;
                        ctl_add("{\"ok\":true,\"id\":"); ctl_add_json_str(p->id);
                        ctl_add(",\"file\":"); ctl_add_json_str(base);
                        ctl_add(",\"path\":"); ctl_add_json_str(path);
                        ctl_add(",\"size\":%zu,\"content\":", got); ctl_add_json_str(buf);
                        ctl_add(",\"has_update\":%s}", p->has_update ? "true" : "false");
                        free(buf);
                    }
                }
            }
        }
    } else if (!strcasecmp(cmd, "SETCFG")) {
        if (!arg[0] || !valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else {
            struct plugin *p = find_plugin(arg);
            char path[420], base[64];
            if (!p) {
                ctl_add("{\"ok\":false,\"error\":\"plugin not found\"}");
            } else if (plugin_cfg_path(p, path, sizeof(path), base, sizeof(base)) != 0) {
                ctl_add("{\"ok\":false,\"error\":\"plugin has no editable config\"}");
            } else {
                struct stat st;
                if (stat(PKG_CFG_TMP, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > WEB_CFG_MAX) {
                    ctl_add("{\"ok\":false,\"error\":\"invalid config upload\"}");
                } else {
                    char *buf = malloc(WEB_CFG_MAX + 1);
                    size_t got = 0;
                    if (!buf) {
                        ctl_add("{\"ok\":false,\"error\":\"out of memory\"}");
                    } else if (pkg_read_file_limited(PKG_CFG_TMP, (unsigned char *)buf, WEB_CFG_MAX, &got) != 0) {
                        free(buf);
                        ctl_add("{\"ok\":false,\"error\":\"cannot read config upload\"}");
                    } else {
                        int wr = webcfg_write_atomic(path, buf, got);
                        free(buf);
                        if (wr != 0) {
                            ctl_add("{\"ok\":false,\"error\":\"cannot save config\"}");
                        } else {
                            scan_and_apply();
                            p = find_plugin(arg);
                            ctl_add("{\"ok\":true,\"id\":"); ctl_add_json_str(arg);
                            ctl_add(",\"file\":"); ctl_add_json_str(base);
                            ctl_add(",\"size\":%zu,\"has_update\":%s}", got, (p && p->has_update) ? "true" : "false");
                        }
                    }
                }
                unlink(PKG_CFG_TMP);
            }
        }
    } else if (!strcasecmp(cmd, "LOG")) {
        if (!arg[0] || !valid_plugin_id(arg)) {
            ctl_add("{\"ok\":false,\"error\":\"invalid plugin id\"}");
        } else {
            char lp[200];
            snprintf(lp, sizeof(lp), "/tmp/log/plugin-%s.log", arg);
            int maxbytes = extra[0] ? atoi(extra) : 4096;
            if (maxbytes <= 0 || maxbytes > 8192) maxbytes = 8192;
            int lf = open(lp, O_RDONLY);
            char *tmp = malloc((size_t)maxbytes + 1);
            int got = 0;
            if (lf >= 0 && tmp) {
                off_t sz = lseek(lf, 0, SEEK_END);
                off_t start = sz > maxbytes ? sz - maxbytes : 0;
                lseek(lf, start, SEEK_SET);
                got = (int)read(lf, tmp, (size_t)maxbytes);
                if (got < 0) got = 0;
            }
            if (lf >= 0) close(lf);
            if (tmp) {
                tmp[got] = 0;
                ctl_add("{\"ok\":true,\"log\":"); ctl_add_json_str(tmp); ctl_add("}");
                free(tmp);
            } else {
                ctl_add("{\"ok\":false,\"error\":\"out of memory\"}");
            }
        }
    } else {
        ctl_add("{\"ok\":false,\"error\":\"unknown command\"}");
    }
    ctl_add("\n");
    size_t sent = 0;
    while (sent < g_ctl_len) {
        ssize_t n = write(cfd, g_ctl_buf + sent, g_ctl_len - sent);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        sent += (size_t)n;
    }
    close(cfd);
}

static int ctl_client(int argc, char **argv)
{
    char cmd[512];
    size_t off = 0;
    cmd[0] = 0;
    for (int i = 1; i < argc && off < sizeof(cmd) - 2; i++) {
        if (i > 1) cmd[off++] = ' ';
        int n = snprintf(cmd + off, sizeof(cmd) - off, "%s", argv[i]);
        if (n < 0) break;
        off += (size_t)n;
        if (off >= sizeof(cmd) - 1) { off = sizeof(cmd) - 1; break; }
    }
    cmd[off] = 0;
    if (!off) {
        fprintf(stderr, "usage: plugin-mgr ctl <list|status ID|start ID|stop ID|restart ID|reload ID|enable ID|disable ID|autostart ID 0|1|scan|install [FILE.xil]|uninstall ID|log ID [bytes]>\n");
        return 2;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", CTL_SOCK);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        fprintf(stderr, "plugin-mgr: cannot connect %s: %s\n", CTL_SOCK, strerror(errno));
        close(fd);
        return 1;
    }
    (void)!write(fd, cmd, strlen(cmd));
    (void)!write(fd, "\n", 1);
    shutdown(fd, SHUT_WR);
    char buf[1024];
    ssize_t n;
    int rc = 0, first = 1;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        fwrite(buf, 1, (size_t)n, stdout);
        if (first) {
            first = 0;
            char tmp[64];
            size_t k = (size_t)n < sizeof(tmp) - 1 ? (size_t)n : sizeof(tmp) - 1;
            memcpy(tmp, buf, k);
            tmp[k] = 0;
            if (strstr(tmp, "\"ok\":false")) rc = 1;
        }
    }
    close(fd);
    return rc;
}

static int setup_ctl_socket(void)
{
    mkdir_p("/tmp/run", 0755);
    unlink(CTL_SOCK);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", CTL_SOCK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    chmod(CTL_SOCK, 0600);
    return fd;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "ctl"))
        return ctl_client(argc - 1, argv + 1);
    if (argc > 1 && !strcmp(argv[1], "pkg"))
        return pkg_cli(argc - 2, argv + 2);
    if (argc > 1 && !strcmp(argv[1], "fatw")) {
        if (!strcmp(argv[2], "rootwrite") && argc >= 6) {
            size_t n = 0;
            unsigned char *d = (unsigned char *)fatw_read_local(argv[5], 65536, &n);
            if (!d) { printf("FAIL read\n"); return 1; }
            int rc = fatw_root_write_file_img(argv[3], argv[4], d, n);
            free(d);
            printf(rc == 0 ? "OK rootwrite\n" : "FAIL rootwrite %d\n", rc);
            return rc == 0 ? 0 : 1;
        }
        fprintf(stderr, "usage: plugin-mgr fatw rootwrite IMG NAME LOCALFILE\n");
        return 2;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    mkdir_p("/tmp/run", 0755);
    mkdir_p("/tmp/log", 0755);
    mkdir_p(PLUG_DIR, 0755);
    mkdir_p(OLD_DIR, 0755);
    mkdir_p("/mnt/userdata/srv", 0755);
    mkdir_p(PKG_LOCAL_DIR, 0755);
    state_load();

    int ctl_fd = setup_ctl_socket();
    logmsg("plugin-mgr started (ctl=%s packages=%s state=%s)", CTL_SOCK, PKG_LOCAL_DIR, STATE_PATH);

    long long next_scan = 0, next_sup = 0;
    while (!g_stop) {
        long long now = now_ms();
        if (now >= next_scan) {
            scan_and_apply();
            next_scan = now_ms() + POLL_MS;
        }
        if (now >= next_sup) {
            supervise();
            next_sup = now_ms() + CTL_TICK_MS;
        }
        if (ctl_fd >= 0) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(ctl_fd, &rfds);
            struct timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = CTL_TICK_MS * 1000;
            int r = select(ctl_fd + 1, &rfds, NULL, NULL, &tv);
            if (r > 0 && FD_ISSET(ctl_fd, &rfds)) {
                int cfd = accept(ctl_fd, NULL, NULL);
                if (cfd >= 0) serve_ctl_client(cfd);
            }
        } else {
            sleep_ms(CTL_TICK_MS);
        }
    }
    if (ctl_fd >= 0) { close(ctl_fd); unlink(CTL_SOCK); }
    for (int i = 0; i < g_nplugins; i++) stop_plugin(&g_plugins[i]);
    logmsg("plugin-mgr stopped");
    return 0;
}
