#!/usr/bin/env python3
"""Generate a Dropbear-format ed25519 host key without running dropbearkey.

Dropbear private key file layout (from buf_put_priv_key / buf_writefile):
    u32be 11, "ssh-ed25519"
    u32be 64, priv[32] (seed), pub[32]
Public key is derived with the standard Ed25519 algorithm (ref10, Python).
"""
import base64
import hashlib
import os
import struct
import sys

b = 256
q = 2 ** 255 - 19
l = 2 ** 252 + 27742317777372353535851937790883648493


def H(m):
    return hashlib.sha512(m).digest()


def expmod(bb, e, m):
    return pow(bb, e, m)


def inv(x):
    return expmod(x, q - 2, q)


d = -121665 * inv(121666) % q
I = expmod(2, (q - 1) // 4, q)


def xrecover(y):
    xx = (y * y - 1) * inv(d * y * y + 1)
    x = expmod(xx, (q + 3) // 8, q)
    if (x * x - xx) % q != 0:
        x = (x * I) % q
    if x % 2 != 0:
        x = q - x
    return x


By = 4 * inv(5) % q
Bx = xrecover(By)
B = [Bx % q, By % q]


def edwards(P, Q):
    x1, y1 = P
    x2, y2 = Q
    x3 = (x1 * y2 + x2 * y1) * inv(1 + d * x1 * x2 * y1 * y2)
    y3 = (y1 * y2 + x1 * x2) * inv(1 - d * x1 * x2 * y1 * y2)
    return [x3 % q, y3 % q]


def scalarmult(P, e):
    if e == 0:
        return [0, 1]
    Q = scalarmult(P, e // 2)
    Q = edwards(Q, Q)
    if e & 1:
        Q = edwards(Q, P)
    return Q


def encodepoint(P):
    x, y = P
    bits = [(y >> i) & 1 for i in range(b - 1)] + [x & 1]
    return bytes(sum(bits[i * 8 + j] << j for j in range(8)) for i in range(b // 8))


def publickey(seed):
    h = H(seed)
    a = 2 ** (b - 2) + sum(2 ** i * ((h[i // 8] >> (i % 8)) & 1) for i in range(3, b - 2))
    A = scalarmult(B, a)
    return encodepoint(A)


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(outdir, exist_ok=True)
    seed = os.urandom(32)
    pub = publickey(seed)
    blob = struct.pack(">I", 11) + b"ssh-ed25519" + struct.pack(">I", 64) + seed + pub
    path = os.path.join(outdir, "dropbear_ed25519_host_key")
    with open(path, "wb") as f:
        f.write(blob)
    # ssh public key blob: string "ssh-ed25519" + string pub
    sshblob = struct.pack(">I", 11) + b"ssh-ed25519" + struct.pack(">I", 32) + pub
    b64 = base64.b64encode(sshblob).decode()
    print("wrote", path, len(blob), "bytes")
    print("ssh-ed25519", b64, "root@r1869y")


if __name__ == "__main__":
    main()
