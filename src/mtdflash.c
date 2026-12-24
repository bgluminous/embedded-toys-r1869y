/* mtdflash: write/verify an image on an MTD character device (static musl).
 *
 * Usage:
 *   mtdflash write <image> [mtddev] [--reboot]
 *   mtdflash verify <image> [mtddev]
 *   mtdflash info [mtddev]
 *
 * Default mtddev: /dev/mtd4.  Erases block by block (MEMERASE), writes the
 * block, then reads everything back and compares before reporting success.
 * With --reboot it calls reboot(RB_AUTOBOOT) right after a successful verify.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MEMGETINFO 0x80204d01UL /* _IOR('M', 1, struct mtd_info_user) */
#define MEMERASE 0x40084d02UL   /* _IOW('M', 2, struct erase_info_user) */

struct mtd_info_user {
    uint8_t type;
    uint32_t flags;
    uint32_t size;
    uint32_t erasesize;
    uint32_t writesize;
    uint32_t oobsize;
    uint64_t padding;
};

struct erase_info_user {
    uint32_t start;
    uint32_t length;
};

#define BLK 32768

static int read_full(int fd, unsigned char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    return (int)got;
}

static int write_full(int fd, const unsigned char *buf, size_t n)
{
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, buf + done, n - done);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        done += (size_t)w;
    }
    return 0;
}

static long file_size(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    const char *img = NULL, *dev = "/dev/mtd4";
    long dump_len = -1;
    int do_reboot = 0;
    int pos = 2;
    if (strcmp(mode, "write") == 0 || strcmp(mode, "verify") == 0 || strcmp(mode, "dump") == 0) {
        if (argc > 2) img = argv[pos++];
        if (pos < argc && argv[pos][0] != '-') dev = argv[pos++];
    } else { /* info */
        if (pos < argc && argv[pos][0] != '-') dev = argv[pos++];
    }
    for (; pos < argc; pos++) {
        if (strcmp(argv[pos], "--reboot") == 0) do_reboot = 1;
        else if (strcmp(argv[pos], "--size") == 0 && pos + 1 < argc) dump_len = atol(argv[++pos]);
    }

    int mfd = open(dev, O_RDWR);
    if (mfd < 0) {
        fprintf(stderr, "open %s: %s\n", dev, strerror(errno));
        return 1;
    }
    struct mtd_info_user mi;
    memset(&mi, 0, sizeof(mi));
    if (ioctl(mfd, MEMGETINFO, &mi) != 0) {
        fprintf(stderr, "MEMGETINFO %s: %s\n", dev, strerror(errno));
        return 1;
    }
    printf("mtd: %s size=%u erasesize=%u writesize=%u\n", dev, mi.size, mi.erasesize, mi.writesize);

    if (strcmp(mode, "info") == 0)
        return 0;

    if (!img) {
        fprintf(stderr, "usage: mtdflash write|verify <image> [mtddev] [--reboot]\n"
                        "       mtdflash dump <outfile> [mtddev] [--size N]\n"
                        "       mtdflash info [mtddev]\n");
        return 2;
    }
    unsigned esz = mi.erasesize ? mi.erasesize : BLK;
    unsigned char *buf = malloc(esz);
    unsigned char *rb = malloc(esz);
    if (!buf || !rb) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    if (strcmp(mode, "dump") == 0) {
        long len = dump_len > 0 ? dump_len : (long)mi.size;
        if (len > (long)mi.size) len = (long)mi.size;
        int ofd = open(img, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (ofd < 0) {
            fprintf(stderr, "open %s: %s\n", img, strerror(errno));
            return 1;
        }
        long off = 0;
        while (off < len) {
            size_t want = esz;
            if ((long)(off + (long)want) > len) want = (size_t)(len - off);
            if (lseek(mfd, (off_t)off, SEEK_SET) < 0) return 1;
            int r = read_full(mfd, buf, want);
            if (r < 0 || (size_t)r != want) {
                fprintf(stderr, "read %s @0x%lx failed\n", dev, off);
                return 1;
            }
            if (write_full(ofd, buf, want) != 0) {
                fprintf(stderr, "write %s failed\n", img);
                return 1;
            }
            off += esz;
        }
        fsync(ofd);
        close(ofd);
        printf("dumped %ld bytes from %s to %s\n", len, dev, img);
        return 0;
    }
    long isz = file_size(img);
    if (isz <= 0) {
        fprintf(stderr, "stat %s: %s\n", img, strerror(errno));
        return 1;
    }
    if ((unsigned long)isz > mi.size) {
        fprintf(stderr, "image (%ld) larger than MTD (%u)\n", isz, mi.size);
        return 1;
    }

    int ifd = open(img, O_RDONLY);
    if (ifd < 0) {
        fprintf(stderr, "open %s: %s\n", img, strerror(errno));
        return 1;
    }

    if (strcmp(mode, "write") == 0) {
        long off = 0;
        int blk = 0;
        while (off < isz) {
            size_t want = esz;
            if ((long)(off + (long)want) > isz) want = (size_t)(isz - off);
            memset(buf, 0xFF, esz);
            int got = read_full(ifd, buf, want);
            if (got < 0 || (size_t)got != want) {
                fprintf(stderr, "read %s at %ld failed\n", img, off);
                return 1;
            }
            struct erase_info_user ei;
            ei.start = (uint32_t)off;
            ei.length = esz;
            if (ioctl(mfd, MEMERASE, &ei) != 0) {
                fprintf(stderr, "erase @0x%lx failed: %s\n", off, strerror(errno));
                return 1;
            }
            if (lseek(mfd, (off_t)off, SEEK_SET) < 0) {
                fprintf(stderr, "lseek @0x%lx failed: %s\n", off, strerror(errno));
                return 1;
            }
            if (write_full(mfd, buf, esz) != 0) {
                fprintf(stderr, "write @0x%lx failed: %s\n", off, strerror(errno));
                return 1;
            }
            off += esz;
            blk++;
            if (blk % 8 == 0 || off >= isz)
                printf("  written %ld / %ld bytes\n", off > isz ? isz : off, isz);
            fflush(stdout);
        }
        fsync(mfd);
    } else if (strcmp(mode, "verify") != 0) {
        fprintf(stderr, "unknown mode '%s'\n", mode);
        return 2;
    }

    /* read-back verification */
    if (lseek(ifd, 0, SEEK_SET) < 0) return 1;
    long off = 0;
    int bad = 0;
    while (off < isz) {
        size_t want = esz;
        if ((long)(off + (long)want) > isz) want = (size_t)(isz - off);
        int got = read_full(ifd, buf, want);
        if (got < 0 || (size_t)got != want) {
            fprintf(stderr, "re-read image failed at %ld\n", off);
            return 1;
        }
        if (lseek(mfd, (off_t)off, SEEK_SET) < 0) {
            fprintf(stderr, "lseek readback @0x%lx failed: %s\n", off, strerror(errno));
            return 1;
        }
        int r = read_full(mfd, rb, want);
        if (r < 0 || (size_t)r != want) {
            fprintf(stderr, "readback @0x%lx failed (r=%d)\n", off, r);
            return 1;
        }
        for (size_t i = 0; i < want; i++) {
            if (buf[i] != rb[i]) {
                fprintf(stderr, "VERIFY MISMATCH at 0x%lx: image=%02x flash=%02x\n",
                        off + (long)i, buf[i], rb[i]);
                bad = 1;
                break;
            }
        }
        if (bad) break;
        off += esz;
    }
    if (bad) {
        fprintf(stderr, "VERIFY FAILED\n");
        return 1;
    }
    fsync(mfd);
    printf("VERIFY OK: %ld bytes match (%s)\n", isz, img);
    fflush(stdout);
    close(mfd);
    close(ifd);

    if (strcmp(mode, "write") == 0 && do_reboot) {
        sync();
        printf("rebooting...\n");
        fflush(stdout);
        reboot(RB_AUTOBOOT);
        /* if reboot returned, try harder via syscall */
        sync();
        return 0;
    }
    return 0;
}
