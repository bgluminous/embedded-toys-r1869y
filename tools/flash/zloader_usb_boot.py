#!/usr/bin/env python3
"""Enable or restore the R1869Y BootROM USB boot window from the Web Failsafe recovery platform.

Must be run while the device is running Diag U-Boot (http://10.11.11.1).  Only the 32KB
zloader partition (mtd0) is erased/programmed via /upload (field=zloader) + /flash_step.

  python zloader_usb_boot.py restore   # write original 0x5A zloader (disable ~8s USB window)
  python zloader_usb_boot.py enable    # write 0x58 zloader (enable USB BootLoader window)

Note: the recovery platform's /backup?part=zloader is not used (it hangs); cold power-cycle after
writing to verify.  firmware/v10/mtd0_v10_table.bin = enabled (0x58),
firmware/v10/mtd0_v10_table_orig.bin = 0x5A.
"""
import argparse
import hashlib
import os
import sys

BASE = "http://10.11.11.1"
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
FW10 = os.path.join(ROOT, "firmware", "v10")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["enable", "restore"], nargs="?", default="restore")
    ap.add_argument("--image", help="override 32KB zloader image path")
    args = ap.parse_args()
    default = os.path.join(FW10, "mtd0_v10_table.bin" if args.mode == "enable" else "mtd0_v10_table_orig.bin")
    path = args.image or default
    data = open(path, "rb").read()
    if len(data) != 32768:
        raise SystemExit("zloader image must be 32768 bytes: %s" % path)
    exp = hashlib.md5(data).hexdigest()
    print("mode=%s image=%s md5=%s byte2=0x%02x" % (args.mode, path, exp, data[2]))
    try:
        import requests
    except Exception as e:
        raise SystemExit("requests is required: %s" % e)
    s = requests.Session()
    s.trust_env = False
    try:
        r = s.get(BASE + "/version", timeout=5)
    except Exception as e:
        raise SystemExit("recovery platform not reachable at %s: %s" % (BASE, e))
    print("failsafe:", r.status_code, r.text.strip().splitlines()[0])
    r = s.post(BASE + "/upload", files={"zloader": ("zloader.bin", data, "application/octet-stream")}, timeout=60)
    print("upload:", r.status_code, r.text.strip())
    parts = r.text.strip().split()
    if len(parts) < 2 or int(parts[0]) != len(data) or parts[1].lower() != exp:
        raise SystemExit("upload verify failed")
    for phase in ("erase", "write"):
        prev = 0
        while True:
            r = s.get(BASE + "/flash_step", params={"mode": phase, "offset": prev}, timeout=30)
            print("%s:" % phase, r.status_code, r.text.strip())
            j = r.json()
            if j.get("status") != "ok":
                raise SystemExit("flash_step %s failed: %s" % (phase, r.text))
            prev = j.get("written")
            if j.get("done"):
                break
    print("DONE (mtd0 written). Cold power-cycle the device to boot with the new zloader.")


if __name__ == "__main__":
    main()
