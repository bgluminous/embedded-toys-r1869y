"""Rebuild legacy staging dirs for WIFI / SSH / ADB into build/out/plugins/.

Source artifacts in this project:
  resources/prebuilt/wifi-manage-v3   (compiled from src/wifi-manage-v3.c)
  resources/prebuilt/dropbear         (static Dropbear 2024.86)
  resources/prebuilt/dropbear_ed25519_host_key
  resources/vendor/*                  原厂 wpa_supplicant / adbd / libnl / libnvram 等

wifi-manage-v3.c 可用 Zig 重新编译（可选，需要 ZIG 环境变量）：
  zig cc -target arm-linux-musleabi -mcpu=generic+v7a -Os -static -s \
      -o resources/prebuilt/wifi-manage-v3 src/wifi-manage-v3.c
"""
import os, shutil, hashlib

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(BUILD_DIR, "..", ".."))
B = BUILD_DIR
V = os.path.join(ROOT, "resources", "vendor")
PRE = os.path.join(ROOT, "resources", "prebuilt")
OUT = os.path.join(ROOT, "build", "out", "plugins")

if os.path.isdir(OUT):
    shutil.rmtree(OUT)

def put(plugin, rel, src, data=None):
    dst = os.path.join(OUT, plugin, rel.replace("/", os.sep))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if data is not None:
        if isinstance(data, str):
            data = data.encode("utf-8")
        open(dst, "wb").write(data)
    else:
        shutil.copyfile(src, dst)

def sha(p):
    return hashlib.sha256(open(p, "rb").read()).hexdigest()

def manifest(plugin, name, version, entry, files, extra=None):
    lines = ["name=%s" % name, "version=%s" % version, "entry=%s" % entry, "autostart=1"]
    lines += list(extra or [])
    for rel in files:
        p = os.path.join(OUT, plugin, rel.replace("/", os.sep))
        lines.append("sha256=%s:%s" % (rel, sha(p)))
    data = ("\n".join(lines) + "\n")
    open(os.path.join(OUT, plugin, "PLUGIN.CFG"), "wb").write(data.encode("utf-8"))
    print("---", plugin, "---")
    for rel in ["PLUGIN.CFG"] + files:
        p = os.path.join(OUT, plugin, rel.replace("/", os.sep))
        print("  %-28s %8d  sha256=%s" % (rel, os.path.getsize(p), sha(p)[:16]))

# ---------------- WIFI ----------------
wifi_run = """#!/bin/sh
D=$(dirname "$0")
export WM_WPA="$D/wpa_supplicant"
export WM_UI="$D/ui.html"
export LD_LIBRARY_PATH="$D/LIB:/lib:/usr/lib"
exec "$D/wifi-manage"
"""
put("WIFI", "run.sh", None, wifi_run)
put("WIFI", "wifi-manage", os.path.join(PRE, "wifi-manage-v3"))
put("WIFI", "default.cfg", os.path.join(ROOT, "src", "plugins", "wifi", "default.cfg"))
put("WIFI", "ui.html", os.path.join(ROOT, "src", "plugins", "wifi", "ui.html"))
put("WIFI", "panel.js", os.path.join(ROOT, "src", "plugins", "wifi", "panel.js"))
put("WIFI", "wpa_supplicant", os.path.join(V, "wpa_supplicant"))
for rel, src in [
    ("LIB/libnl-3.so.200", "libnl-3.so.200.20.0"),
    ("LIB/libnl-genl-3.so.200", "libnl-genl-3.so.200.20.0"),
    ("LIB/libgcc_s.so.1", "libgcc_s.so.1"),
    ("LIB/libpthread.so.0", "libpthread-0.9.33.2.so"),
    ("LIB/librt.so.0", "librt-0.9.33.2.so"),
    ("LIB/libdl.so.0", "libdl-0.9.33.2.so"),
]:
    put("WIFI", rel, os.path.join(V, src))
manifest("WIFI", "wifi", "2", "run.sh", [
    "run.sh", "default.cfg", "ui.html", "panel.js", "wifi-manage", "wpa_supplicant",
    "LIB/libnl-3.so.200", "LIB/libnl-genl-3.so.200", "LIB/libgcc_s.so.1",
    "LIB/libpthread.so.0", "LIB/librt.so.0", "LIB/libdl.so.0",
], extra=["cfg=1", "cfg_default=default.cfg"])

# ---------------- SSH ----------------
ssh_run = """#!/bin/sh
D=$(dirname "$0")
mkdir -p /tmp/run
exec "$D/dropbear" -F -p 22 -P /tmp/run/dropbear.pid -r "$D/dropbear_ed25519_host_key"
"""
put("SSH", "run.sh", None, ssh_run)
put("SSH", "dropbear", os.path.join(PRE, "dropbear"))
put("SSH", "dropbear_ed25519_host_key", os.path.join(PRE, "dropbear_ed25519_host_key"))
manifest("SSH", "ssh", "1", "run.sh", ["run.sh", "dropbear", "dropbear_ed25519_host_key"])

# ---------------- ADB ----------------
adb_run = """#!/bin/sh
D=$(dirname "$0")
export LD_LIBRARY_PATH="$D/LIB:/lib:/usr/lib"
exec "$D/adbd"
"""
put("ADB", "run.sh", None, adb_run)
put("ADB", "adbd", os.path.join(V, "adbd"))
for rel, src in [
    ("LIB/libutil.so.0", "libutil-0.9.33.2.so"),
    ("LIB/libpthread.so.0", "libpthread-0.9.33.2.so"),
    ("LIB/libdl.so.0", "libdl-0.9.33.2.so"),
    ("LIB/libnvram.so", "libnvram.so"),
]:
    put("ADB", rel, os.path.join(V, src))
manifest("ADB", "adb", "2", "run.sh", [
    "run.sh", "adbd", "LIB/libutil.so.0", "LIB/libpthread.so.0", "LIB/libdl.so.0", "LIB/libnvram.so",
])

# total
tot = 0; files = 0
for dp, dn, fn in os.walk(OUT):
    for f in fn:
        files += 1; tot += os.path.getsize(os.path.join(dp, f))
print("TOTAL plugin files:", files, "bytes:", tot, "(%.1f KiB)" % (tot / 1024.0))
