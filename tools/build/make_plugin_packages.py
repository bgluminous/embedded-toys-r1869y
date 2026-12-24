#!/usr/bin/env python3
"""Build R1869Y .xil plugin packages into release/packages/.

Inputs:
  src/plugins/{wifi,ssh,adb}/        plugin source dirs (PLUGIN.CFG + files)
  src/plugins/web/                   WEB plugin seed (PLUGIN.CFG + run.sh)
  resources/prebuilt/webd            WEB plugin binary

Each package is a custom XIL1869Y v1 file (.xil) carrying system=R1869Y in its
manifest; see docs/XIL-PACKAGE-FORMAT.md. Plugin version comes from each
plugin's PLUGIN.CFG (bump it whenever the plugin changes).
"""
import hashlib
import os
import shutil
import sys

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(BUILD_DIR, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import xil_pack as xp  # noqa: E402

OUT = os.path.join(ROOT, "release", "packages")


def pack_one(plugin_id, src_dir):
    cfg_path = os.path.join(src_dir, "PLUGIN.CFG")
    fields = xp.parse_legacy_cfg(cfg_path)[0] if os.path.isfile(cfg_path) else {}
    version = fields.get("version", "0")
    out = os.path.join(OUT, "%s.xil" % plugin_id)
    meta = xp.pack_dir(src_dir, out, plugin_id=plugin_id)
    print("%-4s v%-3s %8d B  md5=%s  sha256=%s" % (
        meta["id"], meta["version"], meta["package_size"],
        hashlib.md5(open(out, "rb").read()).hexdigest(), meta["package_sha256"]))
    return out


def main():
    os.makedirs(OUT, exist_ok=True)
    packed = []
    for plugin_id in ("wifi", "ssh", "adb", "frpc"):
        packed.append(pack_one(plugin_id, os.path.join(ROOT, "src", "plugins", plugin_id)))

    # WEB package is assembled from the web plugin seed + resources/prebuilt/webd.
    tmp = os.path.join(ROOT, "build", "work", "web_pkg_src")
    if os.path.isdir(tmp):
        shutil.rmtree(tmp)
    os.makedirs(tmp)
    seed = os.path.join(ROOT, "src", "plugins", "web")
    for name in sorted(os.listdir(seed)):
        fp = os.path.join(seed, name)
        if os.path.isfile(fp):
            shutil.copyfile(fp, os.path.join(tmp, name))
    shutil.copyfile(os.path.join(ROOT, "resources", "prebuilt", "webd"), os.path.join(tmp, "webd"))
    packed.append(pack_one("web", tmp))

    lines = []
    for path in packed:
        data = open(path, "rb").read()
        lines.append("%-12s %8d  md5=%s  sha256=%s" % (
            os.path.basename(path), len(data), hashlib.md5(data).hexdigest(),
            hashlib.sha256(data).hexdigest()))
    with open(os.path.join(OUT, "checksums.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote %d packages to %s" % (len(packed), OUT))


if __name__ == "__main__":
    main()
