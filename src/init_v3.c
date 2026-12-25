/* r1869y minimal init (PID 1)
 * mounts pseudo filesystems, runs /etc/init.d/boot, then supervises services.
 *
 * 注意（启动链踩坑，详见 docs/NOTES-启动链踩坑记录.md）：
 * - 根文件系统是只读 SquashFS，/mnt/userdata、/mnt/nvrofs、/mnt/imagefs 等目录及
 *   /etc_rw、/var、/cache 符号链接必须在构建 rootfs 时预建，不能在启动时 mkdir。
 * - 内核 SysEntry 线程（ZTEMainThread）必须由用户态写 /proc/sys/kernel/sysentry 唤醒；
 *   唤醒前 /etc/init.d/boot 必须先挂载 imagefs、nvrofs 并准备好可写 /etc_rw/psnv，
 *   否则 SysEntry 的 NV_Init 会走 modem panic 断言挂死。
 * - 正式版 /sbin/init 不再写任何诊断进度码到 flash；诊断用的 bootmark/flashlog 已在清理时移除。
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t sig_chld = 0;
static volatile sig_atomic_t sig_term = 0;      /* SIGTERM: reboot */
static volatile sig_atomic_t sig_halt = 0;      /* SIGUSR1: halt */
static volatile sig_atomic_t sig_poweroff = 0;  /* SIGUSR2: poweroff */

static void on_chld(int s) { (void)s; sig_chld = 1; }
static void on_term(int s) { (void)s; sig_term = 1; }
static void on_halt(int s) { (void)s; sig_halt = 1; }
static void on_poweroff(int s) { (void)s; sig_poweroff = 1; }

/* busybox 非 -f 的 reboot/poweroff/halt 不会直接调用 reboot(2)，而是给 PID1 发
 * SIGTERM/SIGUSR2/SIGUSR1 等 init 处理；早期 init 只 sync 不重启导致 /sbin/reboot
 * 无效（只能 reboot -f）。这里统一 sync 后调用 reboot(2)。
 */

static void logmsg(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 1) n = sizeof(buf) - 1;
    int fd = open("/tmp/init.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)!write(fd, buf, n);
        close(fd);
    }
}

static long now_sec(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return ts.tv_sec;
    return time(NULL);
}

static void mkdir_p(const char *p, mode_t m)
{
    if (mkdir(p, m) < 0 && errno != EEXIST)
        logmsg("mkdir %s: %s\n", p, strerror(errno));
}

static void do_mount(const char *src, const char *tgt, const char *fstype,
                     unsigned long flags, const char *data)
{
    if (mount(src, tgt, fstype, flags, data) < 0)
        logmsg("mount %s -> %s (%s): %s\n", src, tgt, fstype, strerror(errno));
}

static int write_file(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_TRUNC);
    if (fd < 0) return -1;
    ssize_t r = write(fd, s, strlen(s));
    close(fd);
    return r == (ssize_t)strlen(s) ? 0 : -1;
}

static int wait_for(pid_t pid)
{
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return st;
}

/* Run a program synchronously, stdio to /dev/null */
static int run_sync(char *const argv[])
{
    pid_t p = fork();
    if (p < 0) return -1;
    if (p == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, 0); dup2(fd, 1); dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    return wait_for(p);
}

struct svc {
    const char *name;
    char *const argv[12];
    const char *logpath;
    int enabled;
    pid_t pid;
    long started;
    long next_start;
    int fails;
};

/* services supervised after /etc/init.d/boot finishes (v3 base) */
static struct svc services[] = {
    {
        "udhcpd",
        { "/sbin/udhcpd", "-f", "/etc/udhcpd.conf", NULL },
        "/tmp/log/udhcpd.log", 1, 0, 0, 0, 0
    },
    {
        "plugin-mgr",
        { "/usr/sbin/plugin-mgr", NULL },
        "/tmp/log/plugin-mgr.out", 1, 0, 0, 0, 0
    },
};
#define NSVC ((int)(sizeof(services) / sizeof(services[0])))

static void start_svc(struct svc *s)
{
    pid_t p = fork();
    if (p < 0) {
        logmsg("fork %s: %s\n", s->name, strerror(errno));
        s->next_start = now_sec() + 5;
        return;
    }
    if (p == 0) {
        setsid();
        int fd = open("/dev/null", O_RDONLY);
        if (fd >= 0) { dup2(fd, 0); if (fd > 2) close(fd); }
        int lf = open(s->logpath, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (lf >= 0) {
            dup2(lf, 1); dup2(lf, 2);
            if (lf > 2) close(lf);
        } else {
            int nf = open("/dev/null", O_WRONLY);
            if (nf >= 0) { dup2(nf, 1); dup2(nf, 2); if (nf > 2) close(nf); }
        }
        /* sane environment */
        setenv("PATH", "/sbin:/bin:/usr/sbin:/usr/bin", 1);
        setenv("HOME", "/", 1);
        setenv("TERM", "linux", 1);
        execv(s->argv[0], (char *const *)s->argv);
        _exit(127);
    }
    s->pid = p;
    s->started = now_sec();
    logmsg("started %s pid=%d\n", s->name, (int)p);
}

static void reap_services(void)
{
    for (;;) {
        int st = 0;
        pid_t p = waitpid(-1, &st, WNOHANG);
        if (p <= 0) break;
        for (int i = 0; i < NSVC; i++) {
            struct svc *s = &services[i];
            if (s->pid == p) {
                long ran = now_sec() - s->started;
                int code = WIFEXITED(st) ? WEXITSTATUS(st)
                         : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1);
                logmsg("%s pid=%d exited code=%d after %lds\n",
                       s->name, (int)p, code, ran);
                s->pid = 0;
                if (ran < 5) s->fails++; else s->fails = 0;
                long backoff = 2 + s->fails * 3;
                if (backoff > 30) backoff = 30;
                s->next_start = now_sec() + backoff;
                break;
            }
        }
    }
}

int main(void)
{
    /* Keep signals blocked until handlers are installed */
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGCHLD);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGUSR2);
    sigprocmask(SIG_BLOCK, &set, NULL);

    umask(022);
    sethostname("luminous-r1869y", 15);
    setenv("PATH", "/sbin:/bin:/usr/sbin:/usr/bin", 1);

    mkdir_p("/proc", 0555);
    mkdir_p("/sys", 0555);
    mkdir_p("/dev", 0755);
    mkdir_p("/tmp", 01777);

    do_mount("proc", "/proc", "proc", 0, NULL);
    do_mount("sysfs", "/sys", "sysfs", 0, NULL);
    do_mount("tmpfs", "/dev", "tmpfs", 0, "mode=0755");
    mkdir_p("/dev/pts", 0755);
    do_mount("devpts", "/dev/pts", "devpts", 0, "mode=0600");
    do_mount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777");

    mkdir_p("/tmp/run", 0755);
    mkdir_p("/tmp/log", 0755);
    mkdir_p("/tmp/wifi", 0755);
    mkdir_p("/tmp/wifi/sock", 0755);

    logmsg("init start\n");

    /* /bin/sh -> busybox may not exist if something is badly wrong */
    if (access("/bin/sh", X_OK) != 0)
        logmsg("WARNING: /bin/sh missing!\n");

    /* hotplug helper for mdev */
    write_file("/proc/sys/kernel/hotplug", "/sbin/mdev\n");

    /* populate /dev from sysfs */
    {
        char *mdev_argv[] = { "/sbin/mdev", "-s", NULL };
        int st = run_sync(mdev_argv);
        logmsg("mdev -s status=%d\n", st);
    }

    /* boot script: mount userdata/imagefs/nvrofs, USB gadget, then trigger sysentry */
    {
        char *boot_argv[] = { "/bin/sh", "/etc/init.d/boot", NULL };
        int st = run_sync(boot_argv);
        logmsg("boot script status=%d\n", st);
    }

    /* optional services availability */
    for (int i = 0; i < NSVC; i++) {
        if (access(services[i].argv[0], X_OK) != 0) {
            logmsg("service %s disabled (%s not found)\n",
                   services[i].name, services[i].argv[0]);
            services[i].enabled = 0;
        }
        services[i].next_start = now_sec();
    }

    /* Install handlers (unblock) */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_chld;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = on_halt;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_poweroff;
    sigaction(SIGUSR2, &sa, NULL);
    sigprocmask(SIG_UNBLOCK, &set, NULL);

    for (;;) {
        reap_services();
        long t = now_sec();
        for (int i = 0; i < NSVC; i++) {
            struct svc *s = &services[i];
            if (s->enabled && s->pid == 0 && t >= s->next_start)
                start_svc(s);
        }
        if (sig_poweroff || sig_halt || sig_term) {
            int how = sig_poweroff ? RB_POWER_OFF : (sig_halt ? RB_HALT_SYSTEM : RB_AUTOBOOT);
            sig_poweroff = sig_halt = sig_term = 0;
            logmsg("init: shutdown/reboot request, cmd=%d\n", how);
            sync();
            sleep(1);
            sync();
            reboot(how);
            /* if reboot failed, keep supervising */
        }
        sig_chld = 0;
        /* sleep up to 1s, woken by SIGCHLD */
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
    }
    return 0;
}
