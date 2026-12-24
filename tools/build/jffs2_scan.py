#!/usr/bin/env python3
"""Scan JFFS2 images (mtd1 nvrofs, mtd3 imagefs) from raw dumps."""
import struct
import sys
from collections import defaultdict

JFFS2_MAGIC = 0x1985
NODE = {0xE001: "DIRENT", 0xE002: "INODE", 0x2003: "CLEANMARKER", 0x2004: "PADDING",
        0x2006: "SUMMARY", 0xE008: "XATTR", 0xE009: "XREF", 0xE00A: "XATTR_REF"}
DT = {4: "DIR", 8: "REG", 10: "LNK"}


_T = []
for _i in range(256):
    _c = _i
    for _ in range(8):
        _c = (_c >> 1) ^ (0xEDB88320 if _c & 1 else 0)
    _T.append(_c)


def crc32(data):
    """jffs2 raw crc32_le(0, data) (no pre/post inversion)."""
    c = 0
    for b in data:
        c = _T[(c ^ b) & 0xFF] ^ (c >> 8)
    return c & 0xFFFFFFFF


def scan(path):
    d = open(path, "rb").read()
    EB = 32768
    nodes = []
    bad = 0
    raw_scan = 0
    for eb in range(0, len(d), EB):
        blk = d[eb:eb + EB]
        off = 0
        while off + 12 <= len(blk):
            magic, nt, totlen, hcrc = struct.unpack_from("<HHII", blk, off)
            if magic != JFFS2_MAGIC or totlen < 12 or off + totlen > len(blk):
                # skip to next block
                nxt = off + 4
                found = False
                # look for next valid node header in this block
                while nxt + 12 <= len(blk):
                    m2, t2, l2, c2 = struct.unpack_from("<HHII", blk, nxt)
                    if m2 == JFFS2_MAGIC and 12 <= l2 <= len(blk) - nxt and (t2 in NODE):
                        # check header crc
                        h = struct.pack("<HHI", m2, t2, l2)
                        if crc32(h) == c2:
                            off = nxt
                            found = True
                            break
                    nxt += 4
                if not found:
                    break
                bad += 1
                continue
            h = struct.pack("<HHI", magic, nt, totlen)
            ok = (crc32(h) == hcrc)
            if not ok:
                off += 4
                bad += 1
                continue
            nodes.append((eb + off, nt, totlen, blk[off:off + totlen]))
            if nt in (0x2003, 0x2004):
                # cleanmarker/padding: jump by totlen (or 8 for padding?)
                off += max(totlen, 12) if nt == 0x2003 else (totlen if totlen >= 12 else 4)
            else:
                off += totlen
            # align? jffs2 nodes are 4-byte aligned
            if off % 4:
                off += 4 - (off % 4)
    return d, nodes, bad


def analyze(path):
    d, nodes, bad = scan(path)
    print("== %s: %d bytes, %d nodes, %d bad skips" % (path, len(d), len(nodes), bad))
    kinds = defaultdict(int)
    bytes_by_kind = defaultdict(int)
    for off, nt, totlen, nb in nodes:
        kinds[nt] += 1
        bytes_by_kind[nt] += totlen
    for k in sorted(kinds):
        print("   %-12s %5d nodes  %9d bytes" % (NODE.get(k, hex(k)), kinds[k], bytes_by_kind[k]))

    inodes = {}  # ino -> dict(version, isize, mode, sizes...)
    dirents = []
    inode_nodes = []
    for off, nt, totlen, nb in nodes:
        if nt == 0xE002 and totlen >= 68:
            (magic, nt2, totlen2, hcrc, ino, version, mode, uid, gid, isize, atime, mtime, ctime,
             offset, csize, dsize, compr, usercompr, flags, data_crc, node_crc) = struct.unpack_from(
                "<HHIIIIIHHIIIIIIIBBHII", nb, 0)
            inode_nodes.append((ino, version, offset, csize, dsize, compr, isize, mode, nb[68:68 + csize]))
            cur = inodes.get(ino)
            if cur is None or version > cur["version"]:
                inodes[ino] = {"version": version, "isize": isize, "mode": mode, "uid": uid, "gid": gid,
                               "compr": compr, "latest_data": offset + dsize}
            else:
                # older version node may still add data? keep max data extent
                pass
        elif nt == 0xE001 and totlen >= 40:
            (magic, nt2, totlen2, hcrc, pino, version, ino, mctime, nsize, dtype, unused, node_crc, name_crc) = \
                struct.unpack_from("<HHIIIIIIBBHII", nb, 0)
            name = nb[40:40 + nsize].decode("utf-8", "replace")
            dirents.append((pino, version, ino, dtype, name))
    print("   inode versions: %d unique inodes: %d ; dirents: %d" % (len(inode_nodes), len(inodes), len(dirents)))

    # latest dirent name per ino (highest version)
    best = {}
    for pino, version, ino, dtype, name in dirents:
        cur = best.get(ino)
        if cur is None or version > cur[1]:
            best[ino] = (pino, version, name, dtype)
    # build paths
    paths = {}

    def path_of(ino, depth=0):
        if ino in paths:
            return paths[ino]
        if ino == 1:
            paths[ino] = ""
            return ""
        if ino not in best or depth > 20:
            paths[ino] = "?ino%d" % ino
            return paths[ino]
        pino, ver, name, dtype = best[ino]
        p = path_of(pino, depth + 1)
        r = (p + "/" + name) if p else name
        paths[ino] = r
        return r

    rows = []
    for ino, meta in inodes.items():
        if ino == 1:
            continue
        p = path_of(ino)
        dt = best.get(ino, (0, 0, "?", 8))[3]
        rows.append((p, meta["isize"], meta["mode"], dt))
    # Also include dirs that have dirents but no inode node
    for ino in best:
        if ino not in inodes and ino != 1:
            p = path_of(ino)
            dt = best[ino][3]
            rows.append((p, 0, 0, dt))
    rows.sort()
    total_files = 0
    total_size = 0
    dircount = defaultdict(lambda: [0, 0])
    for p, isize, mode, dt in rows:
        if dt == 8 or (dt == 0 and isize > 0):
            total_files += 1
            total_size += isize
            top = "/".join(p.split("/")[:2]) if "/" in p else p
            dircount[top][0] += 1
            dircount[top][1] += isize
    print("   files: %d, total isize: %d (%.1f KB)" % (total_files, total_size, total_size / 1024.0))
    print("   -- by top dir --")
    for k, (n, sz) in sorted(dircount.items(), key=lambda kv: -kv[1][1]):
        print("     %-30s %4d files %9d B (%.1f KB)" % (k, n, sz, sz / 1024.0))
    print("   -- top 25 files --")
    for p, isize, mode, dt in sorted(rows, key=lambda r: -r[1])[:25]:
        if isize or dt == 8:
            print("     %9d  %s%s" % (isize, p, "" if dt == 8 else " [%s]" % DT.get(dt, dt)))
    out = path + ".list.txt"
    with open(out, "w", encoding="utf-8") as f:
        for p, isize, mode, dt in rows:
            f.write("%9d %o %-4s %s\n" % (isize, mode, DT.get(dt, str(dt)), p))
    print("   full listing ->", out)


if __name__ == "__main__":
    for p in sys.argv[1:]:
        analyze(p)
