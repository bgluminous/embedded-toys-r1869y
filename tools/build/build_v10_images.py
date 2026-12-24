# -*- coding: utf-8 -*-
"""Build r1869y v10 images (final layout: mtd4 rootfs 576K/18 blocks + mtd5 userdata 3488K/109 blocks @0x498000).

Layout (contiguous 8MiB):
  mtd0 zloader  32K @0x000000  (patched rootfs size 0x90000, userdata offset 0x498000 size 0x368000; byte 2=0x58)
  mtd1 nvrofs   32K SquashFS @0x008000
  mtd2 uboot    160K stock @0x010000
  mtd3 imagefs  3904K/122 blocks @0x038000
  mtd4 rootfs   576K/18 blocks @0x408000 (SquashFS 565,248 B / 552.0 KiB + 0xFF padding)
  mtd5 userdata 3488K/109 blocks @0x498000 (was 3424K/107 blocks @0x4A8000; 64K gap merged)
                pre-populated JFFS2 with default plugins/{{adb,ssh,web,wifi}}.xil + wifi.cfg
                (built by make_userdata_jffs2.py); first boot still seeds srv/web + web.xil

Base inputs (mtd0 v9 tables + mtd1/mtd2/mtd3) are kept in resources/inputs/v9_base/,
so rebuilding v10 no longer depends on the removed firmware/v9 directory.
"""
import hashlib
import os
import struct
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import jffs2_scan as j
import make_userdata_jffs2 as ud

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(BUILD_DIR, "..", ".."))
BASE_INPUTS = os.path.join(ROOT, "resources", "inputs", "v9_base")
ROOTFS_SRC = os.path.join(ROOT, "build", "out", "mtd4_rootfs_clean_576k.bin")
OUT = os.path.join(ROOT, "build", "out", "v10")
EB = 32768
USERDATA_BLOCKS = 109
PARTS = [
    ("mtd0_v10_table.bin",                "mtd0_v9_table.bin",               0x000000, 0x008000),
    ("mtd1_nvrofs_squashfs_32k.bin",      "mtd1_nvrofs_squashfs_32k.bin",    0x008000, 0x008000),
    ("mtd2_uboot_stock_160k.bin",         "mtd2_uboot_stock_160k.bin",       0x010000, 0x028000),
    ("mtd3_imagefs_merged_3904k.bin",     "mtd3_imagefs_merged_3904k.bin",   0x038000, 0x3D0000),
    ("mtd4_rootfs_clean_576k.bin",        None,                              0x408000, 0x090000),
    ("mtd5_userdata_default_3488k.bin",   None,                              0x498000, USERDATA_BLOCKS * EB),
]

def md5(b):
    return hashlib.md5(b).hexdigest()

def sha256(b):
    return hashlib.sha256(b).hexdigest()

def patch_mtd0_table(data, expected_byte2):
    b = bytearray(data)
    assert len(b) == 0x8000, len(b)
    assert b[2] == expected_byte2, hex(b[2])
    assert b[0x2000:0x200A] == b"vHY1WF7520", b[0x2000:0x200A]
    count = struct.unpack_from("<I", b, 0x2018)[0]
    assert count == 8, count
    found_rootfs = found_userdata = 0
    for i in range(count):
        off = 0x2020 + i * 40
        rec = b[off:off + 40]
        name = rec[:16].split(b"\0")[0].decode("ascii")
        typ = rec[16:32].split(b"\0")[0].decode("ascii")
        part_off, part_size = struct.unpack_from("<II", rec, 32)
        if name == "rootfs":
            assert typ == "nand" and part_off == 0x408000 and part_size == 0x0A0000, (name, typ, hex(part_off), hex(part_size))
            struct.pack_into("<I", b, off + 36, 0x090000)
            found_rootfs += 1
        elif name == "userdata":
            assert typ == "nand" and part_off == 0x4A8000 and part_size == 0x358000, (name, typ, hex(part_off), hex(part_size))
            struct.pack_into("<II", b, off + 32, 0x498000, USERDATA_BLOCKS * EB)
            found_userdata += 1
    assert found_rootfs == 1 and found_userdata == 1
    # verify contiguous 6 partitions cover 8MiB
    off = 0
    for i in range(6):
        rec = b[0x2020 + i * 40:0x2020 + (i + 1) * 40]
        po, ps = struct.unpack_from("<II", rec, 32)
        assert po == off, (i, hex(po), hex(off))
        off += ps
    assert off == 0x800000, hex(off)
    return bytes(b)

def build_default_userdata(nblocks):
    entries = ud.default_entries()
    data = ud.build_plugins_image(entries, nblocks)
    ud.verify_image(data, entries)
    print("default userdata: %d bytes, %d files, md5=%s" % (
        len(data), len(entries), md5(data)))
    return data

def main():
    os.makedirs(OUT, exist_ok=True)
    full = bytearray(b"\xff" * 0x800000)
    files = {}
    for out_name, src_name, off, size in PARTS:
        if out_name == "mtd5_userdata_default_3488k.bin":
            data = build_default_userdata(USERDATA_BLOCKS)
        elif src_name is None:
            data = open(ROOTFS_SRC, "rb").read()
        else:
            data = open(os.path.join(BASE_INPUTS, src_name), "rb").read()
        if src_name == "mtd0_v9_table.bin":
            data = patch_mtd0_table(data, 0x58)
        assert len(data) == size, (out_name, len(data), hex(size))
        open(os.path.join(OUT, out_name), "wb").write(data)
        files[out_name] = data
        full[off:off + size] = data
    orig = open(os.path.join(BASE_INPUTS, "mtd0_v9_table_orig.bin"), "rb").read()
    assert len(orig) == 0x8000 and orig[2] == 0x5A
    orig = patch_mtd0_table(orig, 0x5A)
    open(os.path.join(OUT, "mtd0_v10_table_orig.bin"), "wb").write(orig)
    files["mtd0_v10_table_orig.bin"] = orig
    full = bytes(full)
    open(os.path.join(OUT, "flash_v10_full_8MiB.bin"), "wb").write(full)
    lines = ["# r1869y v10 images (final layout: mtd4 rootfs 576K/18 blocks @0x408000, mtd5 userdata 3488K/109 blocks @0x498000, contiguous 8MiB)", ""]
    for out_name, src_name, off, size in PARTS:
        data = files[out_name]
        lines.append("%-34s off=0x%06x size=0x%06x md5=%s sha256=%s" % (
            out_name, off, size, md5(data), sha256(data)))
    lines.append("%-34s size=0x%06x md5=%s sha256=%s" % (
        "flash_v10_full_8MiB.bin", len(full), md5(full), sha256(full)))
    lines.append("")
    lines.append("# 可选恢复文件（不参与整片镜像）：zloader 原始 0x5A 版本（rootfs 576K + userdata 3488K @0x498000）")
    lines.append("%-34s off=0x000000 size=0x008000 md5=%s sha256=%s" % (
        "mtd0_v10_table_orig.bin", md5(orig), sha256(orig)))
    open(os.path.join(OUT, "checksums.txt"), "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    print("\n".join(lines))

if __name__ == "__main__":
    main()
