#!/usr/bin/env python3
"""Build the r1869y minimal fixed base rootfs (SquashFS; v10 mtd4 = 576KB / 18 blocks).

目录约定（本脚本位于 <项目>/tools/build/，项目根目录下有 src/web/plugins/resources 等）：
  backup/                 原厂 mtd0..mtd5 / 整片备份（只读输入，勿覆盖）
  resources/vendor/       原厂 busybox / uClibc / AIC 固件 / 库文件
  resources/overlay/      启动脚本与 /etc 覆盖文件
  src/                    固件 C 源码（init_v3.c / plugin-mgr.c / webd.c / ...）
  resources/prebuilt/     预编译二进制（无 Zig 编译器时直接使用）
  resources/sqfs-ng/      gensquashfs（SquashFS 打包工具）
  build/out/              本脚本与 build_v10_images.py 的输出目录

启动链踩坑提醒（详见 docs/NOTES-启动链踩坑记录.md）：
- SquashFS 只读，挂载点目录 /mnt/userdata、/mnt/nvrofs、/mnt/imagefs 必须预建；
  缺 /mnt/userdata 会导致 JFFS2 挂载、USB gadget 全部失败。
- 必须预建 /etc_rw -> /mnt/userdata/etc_rw、/var、/cache 符号链接；内核 SysEntry
  的 NV_Init 需要可写 /etc_rw/psnv，否则会走 modem panic 断言挂死。
- 正式版不再打包 bootmark/flashlog 诊断工具，init 也不再写任何 flash 进度码。
- v7 起 nvrofs 为 32K SquashFS 只读基线（boot 脚本优先 squashfs、失败回退 jffs2）；
  v6 的 JFFS2 nvrofs 仍要求至少 5 个 32K 擦除块（160K），否则内核报 Too few erase blocks。
- /etc/shadow 每次构建使用随机 salt，rootfs 的 md5 会变化（密码仍为默认 r1869y）。
"""
import hashlib, os, random, shutil, string, subprocess, sys

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(BUILD_DIR, "..", ".."))
B = BUILD_DIR
SRC = os.path.join(ROOT, "src")
V = os.path.join(ROOT, "resources", "vendor")
PRE = os.path.join(ROOT, "resources", "prebuilt")
SQ = os.path.join(ROOT, "resources", "sqfs-ng", "bin", "gensquashfs.exe")
# 可选：设置环境变量 ZIG 指向 zig.exe 即可从源码重新编译 init_v3 / plugin-mgr；
# 未设置时直接使用 resources/prebuilt 下的预编译二进制。
ZIG = os.environ.get("ZIG", "") or shutil.which("zig") or ""
OPENSSL = os.environ.get("OPENSSL") or r"C:\Program Files\Git\usr\bin\openssl.exe"
if not os.path.exists(OPENSSL):
    OPENSSL = shutil.which("openssl") or OPENSSL
OUTDIR = os.path.join(ROOT, "build", "out")
WORK = os.path.join(ROOT, "build", "work")
MTD4_SIZE = 576 * 1024
BLOCK = 262144

STAGE = os.path.join(WORK, "v3_base_stage")
PACK = os.path.join(WORK, "v3_base.pack")

BIN_APPLETS = ("ash cat chmod cp date df dnsdomainname echo egrep false fgrep fsync grep gunzip "
               "hostname kill ln login ls mkdir mknod mount mv netstat ping ping6 ps pwd rm rmdir "
               "sed sh sleep stat sync touch true umount uname zcat").split()
SBIN_APPLETS = "arp halt ifconfig mdev mkswap poweroff reboot route sysctl udhcpc udhcpd".split()
USRBIN_APPLETS = ("[ [[ awk basename cal cut dirname dumpleases env expr find free groups head hostid "
                  "id killall md5sum sort test tftp top tr traceroute traceroute6 tty unzip users wc wget").split()
USRSBIN_APPLETS = "arping brctl dhcprelay".split()

LIBS = {
    "ld-uClibc-0.9.33.2.so": "ld-uClibc-0.9.33.2.so",
    "libm-0.9.33.2.so": "libm-0.9.33.2.so",
    "libuClibc-0.9.33.2.so": "libuClibc-0.9.33.2.so",
}
LIBSLINKS = {
    "ld-uClibc.so.0": "ld-uClibc-0.9.33.2.so",
    "libc.so.0": "libuClibc-0.9.33.2.so",
    "libm.so.0": "libm-0.9.33.2.so",
}
FIRMWARE = ["aic_macconfig.txt", "aic_userconfig.txt", "fmacfw_patch_8800dc_u02.bin",
            "fmacfw_patch_tbl_8800dc_u02.bin", "fmacfw_rf_patch.bin", "lmacfw_rf.bin"]

pack_entries = []

def run(cmd, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        raise SystemExit("command failed (%d): %s\n%s" % (r.returncode, cmd, r.stderr if r.stderr else ""))
    return r

def compile_arm(src, out):
    """有 Zig 时重新编译；否则保留 prebuilt/ 下的预编译文件。"""
    if not ZIG or not os.path.exists(ZIG):
        print("ZIG not found; use prebuilt/%s (set ZIG env to rebuild from source)" % out)
        return
    run([ZIG, "cc", "-target", "arm-linux-musleabi", "-mcpu=generic+v7a", "-Os", "-static", "-s",
         "-Wall", "-Wextra", "-Wno-unused-parameter", "-o", os.path.join(PRE, out),
         os.path.join(SRC, src)])

def add_file(path, mode):
    pack_entries.append("file %s %04o 0 0 %s" % (path, mode, path.lstrip("/")))

def cp(src, rel, mode):
    dst = os.path.join(STAGE, rel.replace("/", os.sep))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    os.chmod(dst, mode)
    add_file("/" + rel, mode)

def write(rel, data, mode):
    if isinstance(data, str):
        data = data.encode("utf-8")
    dst = os.path.join(STAGE, rel.replace("/", os.sep))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)
    os.chmod(dst, mode)
    add_file("/" + rel, mode)

def shadow_line(pw):
    salt = "".join(random.choice(string.ascii_lowercase + string.digits) for _ in range(12))
    r = subprocess.run([OPENSSL, "passwd", "-6", "-salt", salt], input=(pw + "\n").encode(),
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
    return r.stdout.decode().strip()

def main():
    pw = sys.argv[1] if len(sys.argv) > 1 else "r1869y"
    os.makedirs(OUTDIR, exist_ok=True)
    os.makedirs(WORK, exist_ok=True)
    os.makedirs(PRE, exist_ok=True)
    compile_arm("init_v3.c", "init_v3")
    compile_arm("plugin-mgr.c", "plugin-mgr")
    compile_arm("webd.c", "webd")

    if not os.path.exists(SQ):
        raise SystemExit("missing SquashFS tool: " + SQ)
    if not os.path.exists(OPENSSL):
        raise SystemExit("missing openssl for password hash (set OPENSSL env): " + OPENSSL)

    if os.path.isdir(STAGE):
        shutil.rmtree(STAGE)
    os.makedirs(STAGE)
    del pack_entries[:]
    # 只读根必须预建挂载点：/mnt/userdata（v3 早期漏建导致 boot 全失败）、
    # /mnt/nvrofs（NV_Init 需要）、/mnt/imagefs（nvrwall.bin/hash 等需要）。
    for d, m in [("/bin", 0o755), ("/dev", 0o755), ("/etc", 0o755), ("/etc/firmware", 0o755),
                 ("/etc/init.d", 0o755), ("/lib", 0o755), ("/mnt", 0o755), ("/mnt/imagefs", 0o755),
                 ("/mnt/userdata", 0o755), ("/mnt/nvrofs", 0o755), ("/proc", 0o555),
                 ("/root", 0o700), ("/sbin", 0o755), ("/sys", 0o555), ("/tmp", 0o1777),
                 ("/usr", 0o755), ("/usr/bin", 0o755), ("/usr/sbin", 0o755),
                 ("/usr/share", 0o755), ("/usr/share/web", 0o755), ("/usr/share/packages", 0o755)]:
        pack_entries.append("dir %s %04o 0 0" % (d, m))

    ov = os.path.join(ROOT, "resources", "overlay")
    for root, dirs, files in os.walk(ov):
        for fn in files:
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, ov).replace(os.sep, "/")
            data = open(full, "rb").read()
            mode = 0o755 if (rel.startswith("etc/init.d/") or rel.endswith(".sh")) else 0o644
            write(rel, data, mode)

    h = shadow_line(pw)
    write("etc/shadow", "root:%s:19000:0:99999:7:::\nadmin:%s:19000:0:99999:7:::\n" % (h, h), 0o600)

    # 3.5MB U-disk template (sparse zeros + WIFI.TXT + PLUGINS/README.TXT)

    for fw in FIRMWARE:
        cp(os.path.join(V, fw), "etc/firmware/" + fw, 0o644)

    cp(os.path.join(PRE, "init_v3"), "sbin/init", 0o755)
    cp(os.path.join(PRE, "swapon"), "sbin/swapon", 0o755)
    cp(os.path.join(PRE, "plugin-mgr"), "usr/sbin/plugin-mgr", 0o755)
    cp(os.path.join(PRE, "mtdflash"), "usr/sbin/mtdflash", 0o755)
    # 默认 Web 管理页面（rootfs 只读兜底；首次启动由 boot 脚本复制到 userdata，可自由替换）
    from pack_web import assets
    for fn, payload in assets().items():
        write("usr/share/web/" + fn, payload, 0o644)
    # 默认 WEB 插件包（本地包种子；含轻量 HTTP 服务 webd，首次启动复制到 userdata/packages）
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import xil_pack
    wp_src = os.path.join(ROOT, "src", "plugins", "web")
    wp_stage = os.path.join(WORK, "web_pkg_rootfs_src")
    if os.path.isdir(wp_stage):
        shutil.rmtree(wp_stage)
    os.makedirs(wp_stage)
    for fn in sorted(os.listdir(wp_src)):
        fp = os.path.join(wp_src, fn)
        if os.path.isfile(fp):
            shutil.copyfile(fp, os.path.join(wp_stage, fn))
    shutil.copyfile(os.path.join(PRE, "webd"), os.path.join(wp_stage, "webd"))
    wp_out = os.path.join(WORK, "web.xil")
    xil_pack.pack_dir(wp_stage, wp_out, plugin_id="web")
    cp(wp_out, "usr/share/packages/web.xil", 0o644)
    # 正式版不再包含 bootmark/flashlog（诊断工具会擦写 mtd4 尾部，不能留在正式基座）
    cp(os.path.join(V, "busybox"), "bin/busybox", 0o755)

    for dst, src in LIBS.items():
        cp(os.path.join(V, src), "lib/" + dst, 0o755)
    for dst, tgt in LIBSLINKS.items():
        pack_entries.append("slink /lib/%s 0777 0 0 %s" % (dst, tgt))
    for a in BIN_APPLETS:
        pack_entries.append("slink /bin/%s 0777 0 0 busybox" % a)
    for a in SBIN_APPLETS:
        pack_entries.append("slink /sbin/%s 0777 0 0 ../bin/busybox" % a)
    for a in USRBIN_APPLETS:
        pack_entries.append("slink /usr/bin/%s 0777 0 0 ../../bin/busybox" % a)
    for a in USRSBIN_APPLETS:
        pack_entries.append("slink /usr/sbin/%s 0777 0 0 ../../bin/busybox" % a)
    pack_entries.append("slink /etc/resolv.conf 0777 0 0 /tmp/resolv.conf")
    # 原厂 rootfs 关键符号链接：可写路径都落在 /mnt/userdata。
    # 缺 /etc_rw 会让内核 NV_Init 写 /etc_rw/psnv 失败 -> c024add0 modem panic 挂死！
    pack_entries.append("slink /etc_rw 0777 0 0 /mnt/userdata/etc_rw")
    pack_entries.append("slink /var 0777 0 0 /mnt/userdata/var")
    pack_entries.append("slink /cache 0777 0 0 /mnt/userdata/cache")

    with open(PACK, "w", encoding="utf-8", newline="\n") as f:
        f.write("# generated by make_rootfs_v3.py\n")
        for e in pack_entries:
            f.write(e + "\n")

    sqfs = os.path.join(OUTDIR, "mtd4_rootfs_clean_576k.bin.tmp")
    run([SQ, "-q", "-f", "-c", "xz", "-X", "level=6", "-b", str(BLOCK), "--all-root",
         "-D", STAGE, "-F", PACK, sqfs])
    data = open(sqfs, "rb").read()
    used = len(data)
    print("squashfs bytes_used = %d (%.1f KB, %.1f%%)" % (used, used / 1024.0, used * 100.0 / MTD4_SIZE))
    if used > MTD4_SIZE:
        raise SystemExit("ERROR: base image %d exceeds mtd4 size %d" % (used, MTD4_SIZE))
    padded = data + b"\xff" * (MTD4_SIZE - used)
    out = os.path.join(OUTDIR, "mtd4_rootfs_clean_576k.bin")
    open(out, "wb").write(padded)
    os.remove(sqfs)
    print("wrote %s: %d bytes, md5=%s sha256=%s" % (out, len(padded), hashlib.md5(padded).hexdigest(), hashlib.sha256(padded).hexdigest()))
    print("password:", pw)

if __name__ == "__main__":
    main()
