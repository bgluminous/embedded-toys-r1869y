#!/usr/bin/env python3
"""Reboot R1869Y from normal Linux straight into BootLoader `19D2:0256` without pin shorting.

Prerequisite on the device: the USB boot window must be enabled in the zloader header
(mtd0 byte 2 != 0x5A; the v9 firmware ships with 0x58).  The BootROM then opens a ~8 second
USB download window on every boot and falls back to normal boot automatically if no PC
download command arrives.

This helper:
  1. starts `zx_usb_download.py -e -1 openloader.bin -2 u-boot-diag.bin` (USB listener);
  2. reboots the device over SSH (`sync; reboot -f`) unless --wait-only is given;
  3. lets the listener catch 19D2:0256, load openloader + u-boot-diag to RAM;
  4. waits for Web Failsafe at http://10.11.11.1/ and prints its banner.
"""
import argparse
import os
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser(description="Soft-reboot R1869Y into 19D2:0256 BootLoader / Web Failsafe.")
    ap.add_argument("--host", default="10.11.11.1", help="device SSH address (default 10.11.11.1)")
    ap.add_argument("--port", type=int, default=22, help="device SSH port (default 22)")
    ap.add_argument("--user", default="admin", help="SSH user (default admin)")
    ap.add_argument("--password", default="r1869y", help="SSH password (default r1869y)")
    ap.add_argument("--wait-only", action="store_true", help="do not reboot via SSH; only listen (reboot device manually)")
    ap.add_argument("--timeout", type=float, default=60.0, help="seconds to wait for the downloader (default 60)")
    ap.add_argument("--no-failsafe-wait", action="store_true", help="skip waiting for http://10.11.11.1/version")
    args = ap.parse_args()

    zx = os.path.join(HERE, "zx_usb_download.py")
    openloader = os.path.join(HERE, "openloader.bin")
    uboot = os.path.join(HERE, "u-boot-diag.bin")
    for p in (zx, openloader, uboot):
        if not os.path.exists(p):
            print("missing required file:", p, file=sys.stderr)
            return 1

    env = dict(os.environ)
    env["PATH"] = HERE + os.pathsep + env.get("PATH", "")
    env["PYTHONIOENCODING"] = "utf-8"

    print("[*] Starting USB BootLoader listener (zx_usb_download.py) ...")
    proc = subprocess.Popen([sys.executable, zx, "-e", "-1", openloader, "-2", uboot],
                            cwd=HERE, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def reader():
        for line in proc.stdout:
            print("[dl] " + line.decode("utf-8", "replace").rstrip(), flush=True)

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    time.sleep(1.2)

    if args.wait_only:
        print("[*] --wait-only: please reboot the device now (SSH/Web/power cycle); listening ...")
    else:
        try:
            import paramiko
        except Exception as e:
            print("paramiko is required for SSH reboot; install paramiko or use --wait-only:", e, file=sys.stderr)
            proc.kill()
            return 1
        print("[*] SSH %s@%s:%d -> sync; reboot -f" % (args.user, args.host, args.port))
        try:
            c = paramiko.SSHClient()
            c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
            c.connect(args.host, args.port, username=args.user, password=args.password,
                      timeout=5, look_for_keys=False, allow_agent=False)
            c.exec_command("sync; reboot -f", timeout=3)
            time.sleep(0.3)
            c.close()
        except Exception as e:
            # The connection normally drops while the reboot executes.
            print("[*] SSH reboot command sent/disconnected:", type(e).__name__)
        print("[*] Waiting for device to reset into 19D2:0256 BootLoader window ...")

    try:
        rc = proc.wait(timeout=args.timeout)
    except subprocess.TimeoutExpired:
        print("[-] Timed out after %.0fs: device did not enter 19D2:0256." % args.timeout)
        print("    Make sure the zloader USB boot window is enabled (mtd0 byte 2 != 0x5A) and USB is connected.")
        proc.kill()
        return 1
    if rc != 0:
        print("[-] zx_usb_download.py failed (exit %d)" % rc)
        return 1
    print("[+] BootLoader download completed.")
    if args.no_failsafe_wait:
        return 0

    try:
        import requests
    except Exception as e:
        print("requests not installed; cannot poll Web Failsafe:", e, file=sys.stderr)
        return 0
    s = requests.Session()
    s.trust_env = False
    for _ in range(40):
        try:
            r = s.get("http://10.11.11.1/version", timeout=2)
            if r.status_code == 200 and "Web Failsafe" in r.text:
                print("[+] Web Failsafe ready at http://10.11.11.1/")
                print(r.text.strip())
                return 0
        except Exception:
            pass
        time.sleep(0.5)
    print("[!] Download finished but http://10.11.11.1/ did not answer yet (check PC RNDIS 10.11.11.100/24).")
    return 2


if __name__ == "__main__":
    sys.exit(main())
