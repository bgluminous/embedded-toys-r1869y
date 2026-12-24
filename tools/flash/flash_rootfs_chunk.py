import hashlib, os, sys, time
import requests

BASE = "http://10.11.11.1"
# 通过 BootLoader + Diag U-Boot Web Failsafe 的 /flash_chunk 只写 rootfs 分区（不自动复位）。
# 默认使用项目 release/v10 下的干净正式版 rootfs（布局仍为 v8/v9/v10 通用）；也可命令行传入其他镜像。
DEFAULT_IMG = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "release", "v10", "mtd4_rootfs_clean_576k.bin"))
IMG = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_IMG
s = requests.Session(); s.trust_env = False
def md5(b): return hashlib.md5(b).hexdigest()

r = s.get(BASE + "/version", timeout=5)
print("failsafe:", r.status_code, r.text.strip().splitlines()[0])
data = open(IMG, "rb").read()
print("rootfs image:", len(data), "md5", md5(data))

t0 = time.time()
# Explicit two-pass erase + write. The Failsafe /flash_chunk retry cache is
# keyed by mode/address/length + content MD5 + nonce; send a fresh nonce per
# operation so flashing a second same-size image is never mistaken for a retry.
# U-Boot httpd only parses multipart/form-data, so form fields use files=(None,..).
nonce = os.urandom(8).hex()
r = s.post(BASE + "/flash_chunk",
           files={"part": (None, "rootfs"), "offset": (None, "0"),
                  "len": (None, str(len(data))), "mode": (None, "erase"),
                  "nonce": (None, nonce)},
           timeout=180)
print("erase resp:", r.status_code, r.text.strip())
try:
    j = r.json()
    assert j.get("status") == "ok", j
except Exception as e:
    raise SystemExit("flash erase failed: %r" % (e,))
with open(IMG, "rb") as f:
    r = s.post(BASE + "/flash_chunk",
               files={"chunk": (os.path.basename(IMG), f, "application/octet-stream"),
                      "part": (None, "rootfs"), "offset": (None, "0"),
                      "mode": (None, "write"), "nonce": (None, nonce)},
               timeout=180)
print("write resp:", r.status_code, r.text.strip(), "%.1fs" % (time.time() - t0))
try:
    j = r.json()
    assert j.get("status") == "ok", j
except Exception as e:
    raise SystemExit("flash write failed: %r" % (e,))

r = s.get(BASE + "/backup?part=rootfs", timeout=60)
print("backup rootfs status", r.status_code, "len", len(r.content), "md5", md5(r.content))
print("ROOTFS_VERIFY_OK" if r.content == data else "ROOTFS_VERIFY_MISMATCH")
