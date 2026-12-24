#!/usr/bin/env python3
"""R1869Y plugin package (.xil) tool: pack / inspect / verify / unpack / list.

Custom XIL1869Y v1 layout (little-endian; only for R1869Y system):
  128-byte header | UTF-8 manifest | payload (files concatenated in manifest order)

Header:
  0   8  magic "XIL1869Y"
  8   2  version (1)
  10  2  header_size (128)
  12  4  manifest_size
  16  4  file_count
  20  4  flags (bit0: payload is raw DEFLATE; other bits must be 0)
  24  8  payload_offset (= 128 + manifest_size)
  32  8  payload_size            (uncompressed length = sum of file sizes)
  40 32  manifest_sha256
  72 32  payload_sha256          (SHA-256 of uncompressed payload)
  104  8 stored_payload_size     (bytes stored after manifest; 0 when flags=0)
  112 16 reserved (zeros)

Manifest lines:
  format=1
  system=R1869Y             (required, must be exactly R1869Y)
  id=<plugin id>            (required, [A-Za-z0-9_-]{1,20})
  name=<display name>
  version=<version>
  entry=<entry path>        (required, must be an executable file in file=)
  autostart=1|0
  health_port=<1..65535>
  cfg=1|0                   (optional; 1 = plugin uses external <base>.cfg)
  cfg_default=<file path>   (optional, requires cfg=1; in-package default cfg template)
  file=<path>,<mode>,<size>,<sha256>   (1..64 lines, payload order)

Only Python stdlib is required.  This file is importable by build scripts.
"""
import argparse
import hashlib
import json
import os
import re
import stat
import struct
import sys
import zlib

MAGIC = b"XIL1869Y"
SYSTEM = "R1869Y"
VERSION = 1
HEADER_SIZE = 128
MAX_MANIFEST = 16384
MAX_FILES = 64
MAX_PAYLOAD = 2 * 1024 * 1024
MAX_PACKAGE_SIZE = 2 * 1024 * 1024
ALLOWED_MODES = (0o644, 0o755)
PKG_SUFFIX = ".xil"

_HEADER = struct.Struct("<8sHHIIIQQ32s32s24s")
assert _HEADER.size == HEADER_SIZE
_ID_RE = re.compile(r"^[A-Za-z0-9_-]{1,20}$")
_HEX_RE = re.compile(r"^[0-9a-f]{64}$")


class PackageError(ValueError):
    """Invalid package or source directory."""


def sha256_hex(data):
    return hashlib.sha256(data).hexdigest()


def valid_id(value):
    return bool(_ID_RE.match(value or ""))


def validate_relpath(path):
    """Validate a package-relative POSIX path; returns it unchanged or raises."""
    if not isinstance(path, str) or not path:
        raise PackageError("empty file path")
    try:
        raw = path.encode("utf-8")
    except UnicodeEncodeError:
        raise PackageError("file path is not valid UTF-8: %r" % (path,))
    if len(raw) > 63:
        raise PackageError("file path too long (>63 bytes): %s" % path)
    if path.startswith("/") or path.endswith("/") or "\\" in path or "," in path:
        raise PackageError("invalid file path: %s" % path)
    if any(ord(c) < 32 or ord(c) == 127 for c in path):
        raise PackageError("control character in file path")
    parts = path.split("/")
    if len(parts) > 4:
        raise PackageError("file path too deep (>4 components): %s" % path)
    for part in parts:
        if not part or part in (".", ".."):
            raise PackageError("invalid path component in: %s" % path)
    if path.casefold() == "plugin.cfg":
        raise PackageError("PLUGIN.CFG is generated from the manifest and cannot be a package file")
    return path


def _parse_mode(text):
    text = text.strip()
    if not re.match(r"^0?[0-7]{3,4}$", text):
        raise PackageError("invalid octal mode: %r" % text)
    return int(text, 8)


def _format_mode(mode):
    if mode not in ALLOWED_MODES:
        raise PackageError("unsupported file mode 0%o (only 0644/0755 allowed)" % mode)
    return "%04o" % mode


def _parse_int(text, name, lo, hi):
    if not re.match(r"^[0-9]+$", text.strip()):
        raise PackageError("invalid %s: %r" % (name, text))
    value = int(text.strip(), 10)
    if value < lo or value > hi:
        raise PackageError("%s out of range: %d" % (name, value))
    return value


def parse_legacy_cfg(path):
    """Parse a legacy PLUGIN.CFG into (fields, sha256 map)."""
    fields = {}
    hashes = {}
    with open(path, "r", encoding="utf-8-sig") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line[0] in "#;":
                continue
            if "=" not in line:
                continue
            key, val = line.split("=", 1)
            key = key.strip().lower()
            val = val.strip()
            if key == "sha256":
                sep = ":" if ":" in val else ("=" if "=" in val else None)
                if not sep:
                    raise PackageError("%s:%d: bad sha256 line" % (path, lineno))
                rel, digest = val.split(sep, 1)
                rel = rel.strip().replace("\\", "/")
                digest = digest.strip().lower()
                if not _HEX_RE.match(digest):
                    raise PackageError("%s:%d: bad sha256 for %s" % (path, lineno, rel))
                hashes[rel] = digest
            else:
                fields[key] = val
    return fields, hashes


def _collect_source_files(plugin_dir, legacy_hashes=None):
    """Return sorted [(relpath, mode, size, sha256, data)] for a plugin dir."""
    plugin_dir = os.path.abspath(plugin_dir)
    if not os.path.isdir(plugin_dir):
        raise PackageError("plugin directory not found: %s" % plugin_dir)
    entries = []
    for root, dirs, files in os.walk(plugin_dir, followlinks=False):
        dirs.sort()
        files.sort()
        for name in list(dirs) + list(files):
            full = os.path.join(root, name)
            if os.path.islink(full):
                rel = os.path.relpath(full, plugin_dir).replace(os.sep, "/")
                raise PackageError("symbolic links are not supported: %s" % rel)
        for name in files:
            full = os.path.join(root, name)
            rel = os.path.relpath(full, plugin_dir).replace(os.sep, "/")
            if rel == "PLUGIN.CFG":
                continue
            validate_relpath(rel)
            st = os.stat(full)
            if not stat.S_ISREG(st.st_mode):
                raise PackageError("not a regular file: %s" % rel)
            data = open(full, "rb").read()
            if os.name == "nt":
                # Windows has no reliable executable bit; legacy plugin-mgr also
                # installs every plugin file as 0755, so packages match that.
                mode = 0o755
            else:
                mode = 0o755 if ((st.st_mode & 0o111) or rel.endswith(".sh")) else 0o644
            _format_mode(mode)
            entries.append((rel, mode, len(data), sha256_hex(data), data))
    entries.sort(key=lambda e: e[0])
    files = {e[0] for e in entries}
    if legacy_hashes:
        by_lower = {p.casefold(): p for p in files}
        for rel, digest in legacy_hashes.items():
            rel_norm = rel.replace("\\", "/")
            if rel_norm.casefold() == "plugin.cfg":
                continue
            actual = by_lower.get(rel_norm.casefold())
            if actual is None:
                raise PackageError("PLUGIN.CFG sha256 references missing file: %s" % rel_norm)
            expected = next(e[3] for e in entries if e[0] == actual)
            if expected != digest:
                raise PackageError("sha256 mismatch for %s (PLUGIN.CFG says %s, file is %s)" % (
                    rel_norm, digest[:16], expected[:16]))
    return entries


def build_manifest(info, entries):
    lines = [
        "format=1",
        "system=%s" % SYSTEM,
        "id=%s" % info["id"],
        "name=%s" % info["name"],
        "version=%s" % info["version"],
        "entry=%s" % info["entry"],
        "autostart=%d" % info["autostart"],
        "health_port=%d" % info["health_port"],
    ]
    if info.get("cfg"):
        lines.append("cfg=1")
    if info.get("cfg_default"):
        lines.append("cfg_default=%s" % info["cfg_default"])
    for rel, mode, size, digest, _data in entries:
        lines.append("file=%s,%04o,%d,%s" % (rel, mode, size, digest))
    return ("\n".join(lines) + "\n").encode("utf-8")


def _deflate_raw(data):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def _inflate_raw(data, expected_size):
    try:
        d = zlib.decompressobj(-15)
        out = d.decompress(data, expected_size + 1) + d.flush()
    except zlib.error as exc:
        raise PackageError("inflate failed: %s" % exc)
    if d.unused_data:
        raise PackageError("trailing data after deflate stream")
    if len(out) != expected_size:
        raise PackageError("inflated payload size %d != header payload_size %d" % (len(out), expected_size))
    return out


def pack_bytes(entries, info, compress=True):
    """Build a .xil byte string from collected entries and normalized info dict."""
    if not valid_id(info["id"]):
        raise PackageError("invalid plugin id: %r" % info["id"])
    if not _ID_RE.match(info["id"]):
        raise PackageError("invalid plugin id: %r" % info["id"])
    name = info["name"]
    version = info["version"]
    entry = info["entry"]
    if not name or len(name.encode("utf-8")) > 23 or "\n" in name or "\r" in name:
        raise PackageError("invalid or too long plugin name")
    if not version or len(version.encode("utf-8")) > 31 or "\n" in version or "\r" in version:
        raise PackageError("invalid or too long plugin version")
    if not entry or len(entry.encode("utf-8")) > 63 or "\n" in entry or "\r" in entry:
        raise PackageError("invalid plugin entry")
    validate_relpath(entry)
    if info["autostart"] not in (0, 1):
        raise PackageError("autostart must be 0 or 1")
    if not (0 <= info["health_port"] <= 65535):
        raise PackageError("health_port out of range")
    if info.get("cfg") not in (None, 0, 1):
        raise PackageError("invalid cfg flag")
    info.setdefault("cfg", 0)
    info.setdefault("cfg_default", "")
    if info["cfg_default"]:
        if not info["cfg"]:
            raise PackageError("cfg_default requires cfg=1")
        validate_relpath(info["cfg_default"])
        if not any(e[0].casefold() == info["cfg_default"].casefold() for e in entries):
            raise PackageError("cfg_default file not found in package: %s" % info["cfg_default"])
        if not info["cfg_default"].endswith(".cfg") and not info["cfg_default"].endswith(".txt"):
            # template may have any safe name; only document typical .cfg/.txt
            pass
    if not 1 <= len(entries) <= MAX_FILES:
        raise PackageError("package must contain 1..%d files" % MAX_FILES)
    manifest = build_manifest(info, entries)
    if len(manifest) > MAX_MANIFEST:
        raise PackageError("manifest too large (%d > %d bytes)" % (len(manifest), MAX_MANIFEST))
    payload_parts = []
    total = 0
    seen = set()
    entry_found = False
    for rel, mode, size, digest, data in entries:
        validate_relpath(rel)
        if rel.casefold() in seen:
            raise PackageError("duplicate file path (case-insensitive): %s" % rel)
        seen.add(rel.casefold())
        _format_mode(mode)
        if len(data) != size or sha256_hex(data) != digest:
            raise PackageError("internal size/hash mismatch for %s" % rel)
        total += size
        if total > MAX_PAYLOAD:
            raise PackageError("payload exceeds %d bytes" % MAX_PAYLOAD)
        payload_parts.append(data)
        if rel.casefold() == entry.casefold():
            if not (mode & 0o111):
                raise PackageError("entry file is not executable: %s" % entry)
            entry_found = True
    if not entry_found:
        raise PackageError("entry file not found in package: %s" % entry)
    payload = b"".join(payload_parts)
    flags = 0
    stored = payload
    if compress:
        packed = _deflate_raw(payload)
        if len(packed) < len(payload):
            flags = 1
            stored = packed
    if HEADER_SIZE + len(manifest) + len(stored) > MAX_PACKAGE_SIZE:
        raise PackageError("package file exceeds %d bytes (manifest+stored payload)" % MAX_PACKAGE_SIZE)
    reserved = struct.pack("<Q", len(stored) if flags else 0) + b"\0" * 16
    header = _HEADER.pack(
        MAGIC, VERSION, HEADER_SIZE, len(manifest), len(entries), flags,
        HEADER_SIZE + len(manifest), len(payload),
        hashlib.sha256(manifest).digest(), hashlib.sha256(payload).digest(),
        reserved,
    )
    return header + manifest + stored


def pack_dir(plugin_dir, out_path=None, *, plugin_id=None, name=None, version=None,
             entry=None, autostart=None, health_port=None, cfg=None, cfg_default=None,
             compress=True):
    """Pack a legacy plugin directory into a .xil file. Returns metadata dict."""
    plugin_dir = os.path.abspath(plugin_dir)
    cfg_path = os.path.join(plugin_dir, "PLUGIN.CFG")
    fields, hashes = parse_legacy_cfg(cfg_path) if os.path.isfile(cfg_path) else ({}, {})
    cfg_text = fields.get("cfg", "0").strip().lower()
    if cfg is not None:
        cfg_val = 1 if cfg else 0
    elif cfg_text in ("1", "true", "yes", "on"):
        cfg_val = 1
    elif cfg_text in ("0", "false", "no", "off", ""):
        cfg_val = 0
    else:
        raise PackageError("invalid cfg value: %r" % cfg_text)
    info = {
        "id": (plugin_id or fields.get("id") or os.path.basename(plugin_dir)).strip(),
        "name": (name if name is not None else fields.get("name") or "").strip(),
        "version": (version if version is not None else fields.get("version") or "0").strip(),
        "entry": (entry if entry is not None else fields.get("entry") or "run.sh").strip(),
        "autostart": (autostart if autostart is not None else fields.get("autostart", "1")).strip().lower(),
        "health_port": (health_port if health_port is not None else fields.get("health_port") or "0"),
        "cfg": cfg_val,
        "cfg_default": (cfg_default if cfg_default is not None else fields.get("cfg_default") or "").strip().replace("\\", "/"),
    }
    if not info["id"]:
        info["id"] = os.path.basename(plugin_dir)
    if not info["name"]:
        info["name"] = info["id"]
    if info["autostart"] in ("1", "true", "yes", "on", ""):
        info["autostart"] = 1
    elif info["autostart"] in ("0", "false", "no", "off"):
        info["autostart"] = 0
    else:
        raise PackageError("invalid autostart value: %r" % info["autostart"])
    hp = str(info["health_port"]).strip()
    if hp in ("", "none"):
        info["health_port"] = 0
    else:
        info["health_port"] = _parse_int(hp, "health_port", 0, 65535)
    info["id"] = info["id"].strip()
    info["entry"] = info["entry"].replace("\\", "/")
    entries = _collect_source_files(plugin_dir, hashes)
    blob = pack_bytes(entries, info, compress=compress)
    meta = package_summary(package_meta_from_bytes(blob, verify_payload=True))
    meta["source"] = plugin_dir
    if out_path:
        out_path = os.path.abspath(out_path)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        tmp = out_path + ".tmp"
        with open(tmp, "wb") as f:
            f.write(blob)
        os.replace(tmp, out_path)
        meta["path"] = out_path
    return meta


def parse_manifest(text):
    """Parse and validate a package manifest; returns normalized metadata with files."""
    lines = text.split("\n")
    info = {
        "format": None,
        "system": None,
        "id": "",
        "name": "",
        "version": "",
        "entry": "",
        "autostart": 1,
        "health_port": 0,
        "cfg": 0,
        "cfg_default": "",
        "files": [],
    }
    offset = 0
    seen_paths = set()
    for lineno, raw in enumerate(lines, 1):
        line = raw.strip()
        if not line or line[0] in "#;":
            continue
        if "=" not in line:
            raise PackageError("manifest:%d: missing '='" % lineno)
        key, val = line.split("=", 1)
        key = key.strip().lower()
        val = val.strip()
        if key == "format":
            if val != "1":
                raise PackageError("manifest:%d: unsupported format %r" % (lineno, val))
            info["format"] = 1
        elif key == "system":
            if val != SYSTEM:
                raise PackageError("manifest:%d: package is not for system %s (got %r)" % (lineno, SYSTEM, val))
            info["system"] = val
        elif key == "id":
            if not valid_id(val):
                raise PackageError("manifest:%d: invalid plugin id %r" % (lineno, val))
            info["id"] = val
        elif key == "name":
            if len(val.encode("utf-8")) > 23 or not val:
                raise PackageError("manifest:%d: invalid name" % lineno)
            info["name"] = val
        elif key == "version":
            if len(val.encode("utf-8")) > 31 or not val:
                raise PackageError("manifest:%d: invalid version" % lineno)
            info["version"] = val
        elif key == "entry":
            info["entry"] = val.replace("\\", "/")
        elif key == "autostart":
            low = val.lower()
            if low in ("1", "true", "yes", "on"):
                info["autostart"] = 1
            elif low in ("0", "false", "no", "off"):
                info["autostart"] = 0
            else:
                raise PackageError("manifest:%d: invalid autostart" % lineno)
        elif key == "health_port":
            info["health_port"] = _parse_int(val, "health_port", 0, 65535)
        elif key == "cfg":
            low = val.lower()
            if low in ("1", "true", "yes", "on"):
                info["cfg"] = 1
            elif low in ("0", "false", "no", "off", ""):
                info["cfg"] = 0
            else:
                raise PackageError("manifest:%d: invalid cfg flag" % lineno)
        elif key == "cfg_default":
            info["cfg_default"] = validate_relpath(val.replace("\\", "/"))
        elif key == "file":
            parts = val.split(",")
            if len(parts) != 4:
                raise PackageError("manifest:%d: file= needs path,mode,size,sha256" % lineno)
            rel, mode_txt, size_txt, digest = parts
            rel = validate_relpath(rel.strip())
            if rel.casefold() in seen_paths:
                raise PackageError("manifest:%d: duplicate file %s" % (lineno, rel))
            seen_paths.add(rel.casefold())
            mode = _parse_mode(mode_txt)
            _format_mode(mode)
            size = _parse_int(size_txt, "file size", 0, MAX_PAYLOAD)
            digest = digest.strip().lower()
            if not _HEX_RE.match(digest):
                raise PackageError("manifest:%d: invalid sha256 for %s" % (lineno, rel))
            if len(info["files"]) >= MAX_FILES:
                raise PackageError("manifest: too many files (>%d)" % MAX_FILES)
            info["files"].append({
                "path": rel, "mode": mode, "size": size, "sha256": digest, "offset": offset,
            })
            offset += size
        # unknown keys are ignored for forward compatibility
    if info["format"] != 1:
        raise PackageError("manifest: missing format=1")
    if info["system"] != SYSTEM:
        raise PackageError("manifest: missing system=%s (not an R1869Y package)" % SYSTEM)
    if not info["id"]:
        raise PackageError("manifest: missing id=")
    if not info["files"]:
        raise PackageError("manifest: no file= entries")
    if offset > MAX_PAYLOAD:
        raise PackageError("manifest: payload too large (%d > %d)" % (offset, MAX_PAYLOAD))
    if not info["name"]:
        info["name"] = info["id"]
    if not info["version"]:
        info["version"] = "0"
    if not info["entry"]:
        raise PackageError("manifest: missing entry=")
    info["entry"] = validate_relpath(info["entry"])
    entry_file = next((f for f in info["files"] if f["path"].casefold() == info["entry"].casefold()), None)
    if entry_file is None:
        raise PackageError("manifest: entry not found in file= list: %s" % info["entry"])
    if not (entry_file["mode"] & 0o111):
        raise PackageError("manifest: entry is not executable: %s" % info["entry"])
    if info["cfg_default"]:
        if not info["cfg"]:
            raise PackageError("manifest: cfg_default requires cfg=1")
        tpl = next((f for f in info["files"] if f["path"].casefold() == info["cfg_default"].casefold()), None)
        if tpl is None:
            raise PackageError("manifest: cfg_default file not found in file= list: %s" % info["cfg_default"])
        if tpl["size"] > 128 * 1024:
            raise PackageError("manifest: cfg_default file too large (>128 KiB)")
    info["payload_size"] = offset
    return info


def package_meta_from_bytes(data, verify_payload=True, verify_files=False):
    """Validate header/manifest and (by default) payload SHA-256; return metadata."""
    if len(data) < HEADER_SIZE:
        raise PackageError("truncated header")
    (magic, version, header_size, manifest_size, file_count, flags,
     payload_offset, payload_size, manifest_sha, payload_sha, reserved) = _HEADER.unpack_from(data, 0)
    if magic != MAGIC:
        raise PackageError("bad magic (not an XIL1869Y package for system %s)" % SYSTEM)
    if version != VERSION:
        raise PackageError("unsupported package version %d" % version)
    if header_size != HEADER_SIZE:
        raise PackageError("bad header size %d" % header_size)
    if flags & ~1:
        raise PackageError("unsupported flags 0x%x" % flags)
    stored_size = struct.unpack_from("<Q", reserved, 0)[0]
    if reserved[8:] != b"\0" * 16:
        raise PackageError("non-zero reserved header bytes")
    if not (1 <= manifest_size <= MAX_MANIFEST):
        raise PackageError("bad manifest size %d" % manifest_size)
    if not (1 <= file_count <= MAX_FILES):
        raise PackageError("bad file count %d" % file_count)
    if payload_offset != HEADER_SIZE + manifest_size:
        raise PackageError("bad payload offset")
    if payload_size > MAX_PAYLOAD:
        raise PackageError("payload too large (%d > %d)" % (payload_size, MAX_PAYLOAD))
    if flags & 1:
        if stored_size == 0 or stored_size > MAX_PAYLOAD:
            raise PackageError("bad stored payload size %d" % stored_size)
        in_file_payload = stored_size
    else:
        if stored_size != 0:
            raise PackageError("stored payload size must be 0 for uncompressed package")
        in_file_payload = payload_size
    expected_len = HEADER_SIZE + manifest_size + in_file_payload
    if len(data) != expected_len:
        raise PackageError("package size mismatch (file %d, header expects %d)" % (len(data), expected_len))
    if len(data) > MAX_PACKAGE_SIZE:
        raise PackageError("package file too large (%d > %d)" % (len(data), MAX_PACKAGE_SIZE))
    hdr_manifest_sha = manifest_sha.hex()
    hdr_payload_sha = payload_sha.hex()
    manifest_bytes = data[HEADER_SIZE:HEADER_SIZE + manifest_size]
    if hashlib.sha256(manifest_bytes).hexdigest() != hdr_manifest_sha:
        raise PackageError("manifest sha256 mismatch")
    if b"\0" in manifest_bytes:
        raise PackageError("manifest contains NUL byte")
    try:
        manifest_text = manifest_bytes.decode("utf-8")
    except UnicodeDecodeError:
        raise PackageError("manifest is not valid UTF-8")
    info = parse_manifest(manifest_text)
    if len(info["files"]) != file_count:
        raise PackageError("manifest file count (%d) != header file_count (%d)" % (
            len(info["files"]), file_count))
    if info["payload_size"] != payload_size:
        raise PackageError("manifest payload size (%d) != header payload_size (%d)" % (
            info["payload_size"], payload_size))
    stored = memoryview(data)[HEADER_SIZE + manifest_size:HEADER_SIZE + manifest_size + in_file_payload]
    plain = None
    if flags & 1:
        if verify_payload or verify_files:
            plain = _inflate_raw(bytes(stored), payload_size)
        if verify_payload and hashlib.sha256(plain).hexdigest() != hdr_payload_sha:
            raise PackageError("payload sha256 mismatch")
    else:
        if verify_payload and hashlib.sha256(stored).hexdigest() != hdr_payload_sha:
            raise PackageError("payload sha256 mismatch")
        if verify_files:
            plain = bytes(stored)
    if verify_files:
        for f in info["files"]:
            chunk = plain[f["offset"]:f["offset"] + f["size"]]
            if len(chunk) != f["size"] or hashlib.sha256(chunk).hexdigest() != f["sha256"]:
                raise PackageError("file sha256 mismatch: %s" % f["path"])
    info["manifest_sha256"] = hdr_manifest_sha
    info["payload_sha256"] = hdr_payload_sha
    info["package_sha256"] = hashlib.sha256(data).hexdigest()
    info["package_size"] = len(data)
    info["manifest_size"] = manifest_size
    info["payload_offset"] = payload_offset
    info["flags"] = flags
    info["compressed"] = bool(flags & 1)
    info["stored_payload_size"] = in_file_payload
    info["_plain_payload"] = plain
    return info


def load_package(path, verify_payload=True, verify_files=False):
    size = os.path.getsize(path)
    if size > MAX_PACKAGE_SIZE:
        raise PackageError("package file too large (%d > %d)" % (size, MAX_PACKAGE_SIZE))
    data = open(path, "rb").read()
    return package_meta_from_bytes(data, verify_payload=verify_payload, verify_files=verify_files), data


def verify_package_file(path):
    info, _data = load_package(path, verify_payload=True, verify_files=True)
    return info


def generate_plugin_cfg(info):
    lines = [
        "name=%s" % info["name"],
        "version=%s" % info["version"],
        "entry=%s" % info["entry"],
        "autostart=%d" % info["autostart"],
    ]
    if info["health_port"]:
        lines.append("health_port=%d" % info["health_port"])
    if info.get("cfg"):
        lines.append("cfg=1")
    if info.get("cfg_default"):
        lines.append("cfg_default=%s" % info["cfg_default"])
    for f in info["files"]:
        lines.append("sha256=%s:%s" % (f["path"], f["sha256"]))
    return ("\n".join(lines) + "\n").encode("utf-8")


def unpack_package(path, dest_dir, write_plugin_cfg=True):
    info, data = load_package(path, verify_payload=True, verify_files=True)
    dest_dir = os.path.abspath(dest_dir)
    os.makedirs(dest_dir, exist_ok=True)
    plain = info.get("_plain_payload")
    if plain is None:
        raise PackageError("internal error: plain payload not available")
    for f in info["files"]:
        validate_relpath(f["path"])
        target = os.path.join(dest_dir, *f["path"].split("/"))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        chunk = plain[f["offset"]:f["offset"] + f["size"]]
        if sha256_hex(chunk) != f["sha256"]:
            raise PackageError("file sha256 mismatch: %s" % f["path"])
        with open(target, "wb") as out:
            out.write(chunk)
        os.chmod(target, f["mode"])
    if write_plugin_cfg:
        cfg = os.path.join(dest_dir, "PLUGIN.CFG")
        with open(cfg, "wb") as out:
            out.write(generate_plugin_cfg(info))
        os.chmod(cfg, 0o644)
    return info


def list_packages(directory):
    directory = os.path.abspath(directory)
    result = []
    if not os.path.isdir(directory):
        raise PackageError("directory not found: %s" % directory)
    for name in sorted(os.listdir(directory)):
        if name.startswith(".") or not name.lower().endswith(PKG_SUFFIX):
            continue
        path = os.path.join(directory, name)
        if not os.path.isfile(path):
            continue
        try:
            info = verify_package_file(path)
            result.append({"file": name, "ok": True, **package_summary(info)})
        except Exception as exc:  # keep listing other packages
            result.append({"file": name, "ok": False, "error": str(exc)})
    return result


def package_summary(info):
    return {
        "system": info["system"],
        "id": info["id"],
        "name": info["name"],
        "version": info["version"],
        "entry": info["entry"],
        "autostart": info["autostart"],
        "health_port": info["health_port"],
        "cfg": info.get("cfg", 0),
        "cfg_default": info.get("cfg_default", ""),
        "files": info["files"],
        "file_count": len(info["files"]),
        "payload_size": info["payload_size"],
        "flags": info.get("flags", 0),
        "compressed": info.get("compressed", False),
        "stored_payload_size": info.get("stored_payload_size", info["payload_size"]),
        "manifest_size": info["manifest_size"],
        "package_size": info["package_size"],
        "package_sha256": info["package_sha256"],
        "manifest_sha256": info["manifest_sha256"],
        "payload_sha256": info["payload_sha256"],
    }


def _cmd_pack(args):
    meta = pack_dir(
        args.plugin_dir, args.output, plugin_id=args.id, name=args.name,
        version=args.version, entry=args.entry, autostart=args.autostart,
        health_port=args.health_port, cfg=(True if args.cfg else None),
        cfg_default=args.cfg_default, compress=not args.no_compress)
    print("packed %s: id=%s name=%s version=%s entry=%s files=%d payload=%d bytes compressed=%s stored=%d package=%d bytes" % (
        meta.get("path", "?"), meta["id"], meta["name"], meta["version"], meta["entry"],
        meta["file_count"], meta["payload_size"], meta["compressed"],
        meta["stored_payload_size"], meta["package_size"]))
    print("package_sha256=%s" % meta["package_sha256"])
    print("payload_sha256=%s" % meta["payload_sha256"])
    return 0


def _cmd_verify(args):
    info = verify_package_file(args.package)
    print("OK %s: id=%s name=%s version=%s entry=%s files=%d payload=%d bytes compressed=%s stored=%d package=%d bytes" % (
        args.package, info["id"], info["name"], info["version"], info["entry"],
        len(info["files"]), info["payload_size"], info.get("compressed", False),
        info.get("stored_payload_size", info["payload_size"]), info["package_size"]))
    print("package_sha256=%s" % info["package_sha256"])
    print("payload_sha256=%s" % info["payload_sha256"])
    return 0


def _cmd_inspect(args):
    info = verify_package_file(args.package)
    if args.json:
        out = {"file": os.path.abspath(args.package), **package_summary(info)}
        print(json.dumps(out, ensure_ascii=False, indent=2))
        return 0
    print("file:            %s" % os.path.abspath(args.package))
    print("format:          XIL1869Y v%d (system %s)" % (VERSION, info["system"]))
    print("id:              %s" % info["id"])
    print("name:            %s" % info["name"])
    print("version:         %s" % info["version"])
    print("entry:           %s" % info["entry"])
    print("autostart:       %d" % info["autostart"])
    print("health_port:     %d" % info["health_port"])
    print("cfg:             %d%s" % (info.get("cfg", 0), (" (default: %s)" % info["cfg_default"]) if info.get("cfg_default") else ""))
    print("manifest_size:   %d bytes" % info["manifest_size"])
    print("payload_size:    %d bytes (uncompressed)" % info["payload_size"])
    print("compressed:      %s (stored payload %d bytes)" % (info.get("compressed", False), info.get("stored_payload_size", info["payload_size"])))
    print("package_size:    %d bytes" % info["package_size"])
    print("package_sha256:  %s" % info["package_sha256"])
    print("manifest_sha256: %s" % info["manifest_sha256"])
    print("payload_sha256:  %s" % info["payload_sha256"])
    print("files (%d):" % len(info["files"]))
    for f in info["files"]:
        print("  %-40s %04o %9d %s" % (f["path"], f["mode"], f["size"], f["sha256"]))
    return 0


def _cmd_unpack(args):
    info = unpack_package(args.package, args.dest)
    print("unpacked %s -> %s (id=%s version=%s, %d files, %d bytes)" % (
        args.package, os.path.abspath(args.dest), info["id"], info["version"],
        len(info["files"]), info["payload_size"]))
    return 0


def _cmd_list(args):
    rows = list_packages(args.directory)
    if args.json:
        print(json.dumps(rows, ensure_ascii=False, indent=2))
        return 0
    for row in rows:
        if row["ok"]:
            print("%-28s OK   id=%-10s version=%-8s files=%-2d payload=%-8d pkg=%d" % (
                row["file"], row["id"], row["version"], row["file_count"],
                row["payload_size"], row["package_size"]))
        else:
            print("%-28s FAIL %s" % (row["file"], row["error"]))
    if not rows:
        print("(no .xil packages)")
    return 0 if all(r["ok"] for r in rows) else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description="R1869Y .xil plugin package tool")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("pack", help="pack a plugin directory into .xil")
    p.add_argument("plugin_dir")
    p.add_argument("-o", "--output", help="output .xil path (default <plugin_dir>.xil)")
    p.add_argument("--id", help="plugin id (default PLUGIN.CFG id or directory name)")
    p.add_argument("--name", help="display name")
    p.add_argument("--version", help="version string")
    p.add_argument("--entry", help="entry file relative path")
    p.add_argument("--autostart", type=int, choices=(0, 1))
    p.add_argument("--health-port", type=int, default=None)
    p.add_argument("--cfg", action="store_true", help="plugin uses external <base>.cfg (manifest cfg=1)")
    p.add_argument("--cfg-default", help="in-package default config template path (requires --cfg)")
    p.add_argument("--no-compress", action="store_true", help="store payload uncompressed (flags=0)")
    p.set_defaults(func=_cmd_pack)

    p = sub.add_parser("verify", help="fully verify a .xil (header, manifest, payload, files)")
    p.add_argument("package")
    p.set_defaults(func=_cmd_verify)

    p = sub.add_parser("inspect", help="show package metadata and file table")
    p.add_argument("package")
    p.add_argument("--json", action="store_true")
    p.set_defaults(func=_cmd_inspect)

    p = sub.add_parser("unpack", help="verify and extract a .xil into a directory")
    p.add_argument("package")
    p.add_argument("dest")
    p.set_defaults(func=_cmd_unpack)

    p = sub.add_parser("list", help="list and verify all .xil files in a directory")
    p.add_argument("directory")
    p.add_argument("--json", action="store_true")
    p.set_defaults(func=_cmd_list)

    args = parser.parse_args(argv)
    if args.cmd == "pack" and not args.output:
        base = os.path.basename(os.path.normpath(args.plugin_dir))
        cfg_path = os.path.join(args.plugin_dir, "PLUGIN.CFG")
        version = args.version
        if version is None and os.path.isfile(cfg_path):
            version = parse_legacy_cfg(cfg_path)[0].get("version")
        args.output = os.path.join(os.path.dirname(os.path.abspath(args.plugin_dir)),
                                   "%s-%s.xil" % (args.id or base, version or "0"))
    try:
        return args.func(args)
    except PackageError as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1
    except OSError as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
