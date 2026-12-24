#!/usr/bin/env python3
"""Build a pre-populated JFFS2 userdata image (mtd5) with default plugin packages.

The image contains /plugins/{adb,ssh,web,wifi}.xil + wifi.cfg.  The first boot
rootfs-boot script still seeds /mnt/userdata/srv/web and /mnt/userdata/plugins/web.xil
when /mnt/userdata/srv/.web_seeded is absent (web.xil is identical to the rootfs
seed).  Only uncompressed JFFS2 (compr=0) inode nodes are emitted, split into
chunks that fit one 32 KiB erase block.  Empty erase blocks get a cleanmarker,
matching the previous blank userdata image behavior.

Usage:
  python make_userdata_jffs2.py OUT.bin [BLOCKS]
  (imported by build_v10_images.py; inputs are release/packages/*.xil and
   src/plugins/wifi/default.cfg from the project tree)
"""
import hashlib
import os
import struct
import sys

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(BUILD_DIR, "..", ".."))
sys.path.insert(0, BUILD_DIR)
import jffs2_scan as j  # noqa: E402

EB = 32768
MAGIC = 0x1985
NT_DIRENT = 0xE001
NT_INODE = 0xE002
NT_CLEANMARKER = 0x2003
DT_DIR = 4
DT_REG = 8
MTIME = 1766538000
MAX_CHUNK = EB - 68  # maximum uncompressed inode data per node

PLUGIN_IDS = ("adb", "ssh", "web", "wifi")


def cleanmarker():
    h = struct.pack("<HHI", MAGIC, NT_CLEANMARKER, 12)
    return h + struct.pack("<I", j.crc32(h))


def node_header(nodetype, totlen):
    h = struct.pack("<HHI", MAGIC, nodetype, totlen)
    return h + struct.pack("<I", j.crc32(h))


def dirent_node(pino, version, ino, mctime, dtype, name):
    nb = name.encode("ascii")
    totlen = 40 + len(nb)
    fields = struct.pack("<IIIIBBH", pino, version, ino, mctime, len(nb), dtype, 0)
    node_crc = j.crc32(fields)
    name_crc = j.crc32(nb)
    return (node_header(NT_DIRENT, totlen) + fields +
            struct.pack("<II", node_crc, name_crc) + nb)


def inode_node(ino, version, mode, isize, offset, data, mtime):
    totlen = 68 + len(data)
    fields = struct.pack(
        "<IIIHHIIIIIIIBBH",
        ino, version, mode, 0, 0, isize,
        mtime, mtime, mtime, offset, len(data), len(data), 0, 0, 0)
    node_crc = j.crc32(fields)
    data_crc = j.crc32(data) if data else 0
    return (node_header(NT_INODE, totlen) + fields +
            struct.pack("<II", data_crc, node_crc) + data)


class ImageWriter:
    def __init__(self):
        self.blocks = []
        self.cur = bytearray(b"\xff" * EB)
        self.pos = 0

    def _flush_block(self):
        self.blocks.append(bytes(self.cur))
        self.cur = bytearray(b"\xff" * EB)
        self.pos = 0

    def add(self, node):
        # nodes are 4-byte aligned; gap bytes stay 0xFF
        if self.pos and self.pos + len(node) > EB:
            self._flush_block()
        if len(node) > EB:
            raise ValueError("node too large: %d" % len(node))
        self.cur[self.pos:self.pos + len(node)] = node
        self.pos += len(node)
        if self.pos % 4:
            self.pos += 4 - (self.pos % 4)
        if self.pos >= EB:
            self._flush_block()

    def finish(self, total_blocks):
        if self.pos:
            self._flush_block()
        if len(self.blocks) > total_blocks:
            raise ValueError("data needs %d blocks > %d" % (len(self.blocks), total_blocks))
        cm = cleanmarker() + b"\xff" * (EB - 12)
        while len(self.blocks) < total_blocks:
            self.blocks.append(cm)
        return b"".join(self.blocks)


def build_plugins_image(plugin_files, blocks=109):
    """plugin_files: list of (name, data) placed under /plugins."""
    w = ImageWriter()
    ino_dir = 2
    w.add(dirent_node(1, 1, ino_dir, MTIME, DT_DIR, "plugins"))
    w.add(inode_node(ino_dir, 1, 0o040755, 0, 0, b"", MTIME))
    ino = 3
    for name, data in plugin_files:
        w.add(dirent_node(ino_dir, 1, ino, MTIME, DT_REG, name))
        off = 0
        ver = 1
        while off < len(data):
            chunk = data[off:off + MAX_CHUNK]
            w.add(inode_node(ino, ver, 0o100644, len(data), off, chunk, MTIME))
            off += len(chunk)
            ver += 1
        if not data:
            w.add(inode_node(ino, 1, 0o100644, 0, 0, b"", MTIME))
        ino += 1
    return w.finish(blocks)


def default_entries():
    pkg_dir = os.path.join(ROOT, "release", "packages")
    entries = []
    for pid in PLUGIN_IDS:
        path = os.path.join(pkg_dir, pid + ".xil")
        entries.append((pid + ".xil", open(path, "rb").read()))
    cfg = os.path.join(ROOT, "src", "plugins", "wifi", "default.cfg")
    entries.append(("wifi.cfg", open(cfg, "rb").read()))
    return entries


def verify_image(data, expected):
    """Parse the image with jffs2_scan and confirm files match expected."""
    EB_ = EB
    nodes = []
    for eb in range(0, len(data), EB_):
        blk = data[eb:eb + EB_]
        off = 0
        while off + 12 <= len(blk):
            magic, nt, totlen, hcrc = struct.unpack_from("<HHII", blk, off)
            if magic == 0xFFFF and nt == 0xFFFF:
                break
            if magic != MAGIC or totlen < 12 or off + totlen > EB_:
                raise ValueError("bad node at 0x%x" % (eb + off))
            h = struct.pack("<HHI", magic, nt, totlen)
            if j.crc32(h) != hcrc:
                raise ValueError("bad hdr crc at 0x%x" % (eb + off))
            nb = blk[off:off + totlen]
            if nt == 0xE002 and totlen >= 68:
                f = struct.unpack_from("<HHIIIIIHHIIIIIIIBBHII", nb, 0)
                if j.crc32(nb[12:60]) != f[20]:
                    raise ValueError("bad inode node_crc at 0x%x" % (eb + off))
                if f[14] and j.crc32(nb[68:68 + f[14]]) != f[19]:
                    raise ValueError("bad inode data_crc at 0x%x" % (eb + off))
                nodes.append((off, nt, nb))
            elif nt == 0xE001 and totlen >= 40:
                f = struct.unpack_from("<HHIIIIIIBBHII", nb, 0)
                name = nb[40:40 + f[8]]
                if j.crc32(nb[12:32]) != f[11] or j.crc32(name) != f[12]:
                    raise ValueError("bad dirent crc at 0x%x" % (eb + off))
                nodes.append((off, nt, nb))
            elif nt == NT_CLEANMARKER:
                if totlen != 12:
                    raise ValueError("bad cleanmarker at 0x%x" % (eb + off))
            else:
                raise ValueError("unknown node type 0x%x at 0x%x" % (nt, eb + off))
            off += totlen
            if off % 4:
                off += 4 - (off % 4)
    # reconstruct names by ino and files by ino
    names = {}
    for _, nt, nb in nodes:
        if nt == 0xE001:
            f = struct.unpack_from("<HHIIIIIIBBHII", nb, 0)
            if f[4] == 2:
                names[f[6]] = nb[40:40 + f[8]].decode("ascii")
    files = {}
    for _, nt, nb in nodes:
        if nt == 0xE002:
            f = struct.unpack_from("<HHIIIIIHHIIIIIIIBBHII", nb, 0)
            ino, off, csize, dsize, isize, compr = f[4], f[13], f[14], f[15], f[9], f[16]
            if ino == 2:
                continue
            if compr != 0 or csize != dsize:
                raise ValueError("unexpected compression in ino %d" % ino)
            buf = files.setdefault(ino, {"size": isize, "parts": []})
            buf["parts"].append((off, nb[68:68 + csize]))
    out = {}
    for ino, meta in files.items():
        data = b""
        for off, chunk in sorted(meta["parts"]):
            if off != len(data):
                raise ValueError("non-contiguous inode %d" % ino)
            data += chunk
        if len(data) != meta["size"]:
            raise ValueError("size mismatch inode %d: %d != %d" % (ino, len(data), meta["size"]))
        out[names[ino]] = data
    if out != dict(expected):
        raise ValueError("reconstructed files differ: %r" % sorted(out))
    return len(nodes)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "out", "mtd5_userdata_default_3488k.bin")
    blocks = int(sys.argv[2]) if len(sys.argv) > 2 else 109
    entries = default_entries()
    data = build_plugins_image(entries, blocks)
    n = verify_image(data, entries)
    print("wrote %s: %d bytes, %d nodes, md5=%s sha256=%s" % (
        out, len(data), n, hashlib.md5(data).hexdigest(), hashlib.sha256(data).hexdigest()))
    for name, d in entries:
        print("  %-10s %8d B" % (name, len(d)))


if __name__ == "__main__":
    main()
