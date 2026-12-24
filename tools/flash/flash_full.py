import hashlib, os, sys, time
import requests

BASE = "http://10.11.11.1"
# 默认刷写项目 firmware/v10 下的最新整片镜像；也可命令行传入镜像路径
DEFAULT_IMG = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "firmware", "v10", "flash_v10_full_8MiB.bin"))
IMG = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_IMG
s = requests.Session(); s.trust_env = False
def md5(b): return hashlib.md5(b).hexdigest()
for i in range(40):
    try:
        r = s.get(BASE + "/version", timeout=3)
        if r.status_code == 200 and "Web Failsafe" in r.text:
            print("failsafe up:", r.text.strip().splitlines()[0]); break
    except Exception:
        pass
    time.sleep(1)
else:
    raise SystemExit("failsafe not reachable")
data = open(IMG, "rb").read()
print("image:", len(data), "md5", md5(data)); assert len(data) == 8 * 1024 * 1024
t0 = time.time()
with open(IMG, "rb") as f:
    r = s.post(BASE + "/upload", files={"custom": ("flash_full.bin", f, "application/octet-stream")},
               data={"custom_target": "0x00000000"}, timeout=300)
print("upload resp:", r.status_code, r.text.strip(), "%.1fs" % (time.time() - t0))
parts = r.text.strip().split()
if len(parts) < 2 or int(parts[0]) != len(data) or parts[1].lower() != md5(data):
    raise SystemExit("upload verify failed")
def flash_phase(mode):
    prev = 0
    while True:
        r = s.get(BASE + "/flash_step", params={"mode": mode, "offset": prev}, timeout=300)
        try: j = r.json()
        except Exception: raise SystemExit("bad flash_step response: %s %s" % (r.status_code, r.text[:200]))
        if j.get("status") != "ok": raise SystemExit("flash_step error: %s" % j)
        print("  %-5s written=%d/%d done=%s erase_ms=%s write_ms=%s" % (mode, j.get("written"), j.get("total"), j.get("done"), j.get("erase_ms"), j.get("write_ms")), flush=True)
        prev = j.get("written")
        if j.get("done"): break
print("erase pass ..."); flash_phase("erase")
print("write pass ..."); flash_phase("write")
print("DONE")
