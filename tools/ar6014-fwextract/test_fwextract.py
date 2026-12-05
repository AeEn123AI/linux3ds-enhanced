#!/usr/bin/env python3
"""Tests for ar6014-fwextract using synthetic NCCH files.

No Nintendo data is used: the NCCH/ExeFS/.code structure, the NWM literal
pool layouts and the .code LZ compression are generated here from random
bytes, so the extractor can be checked end to end without a console dump.

usage: test_fwextract.py <ar6014-fwextract binary> [reference extract_wifi.py]
       test_fwextract.py --make-sample <out.app> <expected-container.bin>

If a reference extractor (3dslinux.org's extract_wifi.py) is given, its
output is required to be byte-identical to ours for every positive case.
It is run with `python3 -I` in a scratch directory.
"""
import os
import random
import struct
import subprocess
import sys
import tempfile

MAIN, STUB, DB, HI = 0x524C00, 0x527000, 0x53FE18, 0x520000


def blz_compress(u, rng):
    """3DS .code backwards-LZ encoder (greedy). Returns the compressed file."""
    L = len(u)
    k = 0
    while True:
        seq = []        # bytes in the order the decoder reads them
        p = L
        while p > k:
            ctrl_i = len(seq)
            seq.append(0)
            ctrl = 0
            for bit in range(8):
                if p <= k:
                    break
                best_n, best_d = 0, 0
                for d in range(3, min(4098, L - p + 1) + 1):
                    n = 0
                    while n < 18 and p - n - 1 >= k and p - n - 1 + d < L and \
                            u[p - n - 1] == u[p - n - 1 + d]:
                        n += 1
                    if n > best_n:
                        best_n, best_d = n, d
                        if n == 18:
                            break
                if best_n >= 3:
                    ctrl |= 0x80 >> bit
                    hi = ((best_n - 3) << 4) | ((best_d - 3) >> 8)
                    seq += [hi, (best_d - 3) & 0xFF]
                    p -= best_n
                else:
                    seq.append(u[p - 1])
                    p -= 1
            seq[ctrl_i] = ctrl
        region = bytes(reversed(seq))
        pad = (-len(region)) % 4
        hdr = pad + 8
        clen = len(region) + hdr
        dlen = k + clen
        if dlen >= L:
            k += 0x100
            continue
        comp = u[:k] + region + b"\xff" * pad + struct.pack("<II", hdr << 24 | clen, L - dlen)
        if blz_reference_inplace(comp) == u:
            return comp
        k += 0x100      # in-place overlap: keep more of the start verbatim


def blz_reference_inplace(data):
    """In-place decoder, same algorithm as the console/reference tools."""
    dlen = len(data)
    btb, add = struct.unpack_from("<II", data, dlen - 8)
    res = bytearray(data) + bytearray(add)
    stop, ip, op = dlen - (btb & 0xFFFFFF), dlen - (btb >> 24), dlen + add
    while ip > stop:
        ip -= 1
        ctrl = res[ip]
        for _ in range(8):
            if ctrl & 0x80:
                ip -= 1; hi = res[ip]; ip -= 1; lo = res[ip]
                n = (hi >> 4) + 3; d = (((hi & 0xF) << 8) | lo) + 3
                for _ in range(n):
                    op -= 1; res[op] = res[op + d]
            else:
                ip -= 1; op -= 1; res[op] = res[ip]
            ctrl = (ctrl << 1) & 0xFF
            if ip <= stop:
                break
    return bytes(res)


def make_case(rng, layout, compress, extra_pool=None):
    """Build an NCCH with an NWM-like .code; return (ncch bytes, expected container)."""
    text_va, ro_va, data_va = 0x100000, 0x140000, 0x160000
    blobs = {name: bytes(rng.randrange(256) for _ in range(size))
             for name, size in (("stubdata", 0x2A0), ("stubcode", 0x700),
                                ("main1", 0x1B1B), ("database", 0x3C4))}
    # repetitive filler so compression has something to find
    filler = lambda n: bytes((i * 7 + rng.randrange(3)) & 0xFF for i in range(n))
    ro = bytearray(filler(0x9000))
    # database immediately followed by stub code (as NWM stores them)
    places = {"main1": 0x100, "stubdata": 0x2000, "database": 0x3000}
    places["stubcode"] = places["database"] + len(blobs["database"])
    for name, off in places.items():
        ro[off:off + len(blobs[name])] = blobs[name]
    va = {n: ro_va + o for n, o in places.items()}
    rng_ = lambda n: (va[n], va[n] + len(blobs[n]))

    pool = bytearray(0x50)
    def w(off, v): struct.pack_into("<I", pool, off, v)
    w(0, MAIN)
    if layout == "newer":
        w(0x04, 0x3ED); w(0x28, DB); w(0x34, STUB)
        pairs = {"stubdata": (0x3c, 0x38), "stubcode": (0x30, 0x2c),
                 "main1": (0x0c, 0x08), "database": (0x24, 0x20)}
    else:
        w(0x48, 0x3ED); w(0x0c, DB); w(0x18, STUB)
        pairs = {"stubdata": (0x28, 0x24), "stubcode": (0x20, 0x1c),
                 "main1": (0x3c, 0x38), "database": (0x14, 0x10)}
    for n, (so, eo) in pairs.items():
        s, e = rng_(n)
        w(so, s); w(eo, e)
    text = bytearray(filler(0x5000))
    text[0x1230:0x1230 + len(pool)] = pool
    text[0x2230:0x2230 + len(pool)] = pool          # duplicate pool: same blobs
    if extra_pool:
        text[0x3230:0x3230 + len(extra_pool)] = extra_pool
    data = filler(0x800)

    def pages(b): return (len(b) + 0xFFF) // 0x1000
    code = bytes(text) + b"\0" * (pages(text) * 0x1000 - len(text))
    code += bytes(ro) + b"\0" * (pages(ro) * 0x1000 - len(ro))
    code += data
    exe_code = blz_compress(code, rng) if compress else code

    ncch = bytearray(0x600)
    ncch[0x100:0x104] = b"NCCH"
    ncch[0x18F] = 0x04                              # NoCrypto
    struct.pack_into("<I", ncch, 0x180, 0x400)      # exheader size
    ncch[0x20D] = 1 if compress else 0
    for i, (a, b_) in enumerate(((text_va, text), (ro_va, ro), (data_va, data))):
        struct.pack_into("<III", ncch, 0x210 + i * 0x10, a, pages(b_), len(b_))
    exefs_off = 0xA00
    struct.pack_into("<I", ncch, 0x1A0, exefs_off // 0x200)
    ncch += b"\0" * (exefs_off - len(ncch))
    exefs = bytearray(0x200)
    exefs[0:8] = b"banner\0\0"                      # .code is not first
    struct.pack_into("<II", exefs, 8, 0, 0x10)
    exefs[16:24] = b".code\0\0\0"
    struct.pack_into("<II", exefs, 24, 0x200, len(exe_code))
    ncch += exefs + b"B" * 0x200 + exe_code

    parts = [(0, MAIN, blobs["stubdata"]), (0, STUB, blobs["stubcode"]),
             (2, 0x927000, b""), (1, MAIN, blobs["main1"]),
             (0, DB, blobs["database"]), (0, HI + 0x18, struct.pack("<I", DB))]
    exp = b"AR6014FW" + struct.pack("<II", 1, len(parts))
    exp += b"".join(struct.pack("<III", m, a, len(d)) for m, a, d in parts)
    exp += b"".join(d for _, _, d in parts)
    return bytes(ncch), exp


def run(tool, ncch, tmp):
    src, dst = os.path.join(tmp, "nwm.app"), os.path.join(tmp, "fw.bin")
    open(src, "wb").write(ncch)
    if os.path.exists(dst):
        os.unlink(dst)
    p = subprocess.run([tool, src, dst], capture_output=True, text=True)
    return p.returncode, (open(dst, "rb").read() if p.returncode == 0 else None), p.stderr


def run_ref(ref, ncch, tmp):
    d = tempfile.mkdtemp(dir=tmp)
    open(os.path.join(d, "in.app"), "wb").write(ncch)
    p = subprocess.run([sys.executable, "-I", os.path.abspath(ref), "in.app"],
                       cwd=d, capture_output=True, text=True)
    out = os.path.join(d, "fw-ar6014.bin")
    return open(out, "rb").read() if p.returncode == 0 and os.path.exists(out) else None


def main():
    if sys.argv[1] == "--make-sample":
        ncch, exp = make_case(random.Random(7), "newer", True)
        open(sys.argv[2], "wb").write(ncch)
        open(sys.argv[3], "wb").write(exp)
        return
    tool = os.path.abspath(sys.argv[1])
    ref = sys.argv[2] if len(sys.argv) > 2 else None
    rng = random.Random(3)
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for layout in ("newer", "older"):
            for compress in (False, True):
                name = f"{layout}/{'lz' if compress else 'plain'}"
                ncch, exp = make_case(rng, layout, compress)
                rc, got, err = run(tool, ncch, tmp)
                ok = rc == 0 and got == exp
                msg = ""
                if ref:
                    r = run_ref(ref, ncch, tmp)
                    ok = ok and r == got
                    msg = " (matches reference)" if r == got else " (DIFFERS from reference)"
                print(f"{'PASS' if ok else 'FAIL'} {name}{msg}")
                if not ok:
                    failures += 1
                    print(err)

        # negative cases: must refuse and write nothing
        ncch, _ = make_case(rng, "newer", False)
        enc = bytearray(ncch); enc[0x18F] = 0
        bad = {"encrypted": bytes(enc), "truncated": ncch[:0x900],
               "not-ncch": b"\0" * 0x1000}
        # second, different pool -> ambiguous
        other = bytearray(0x50)
        struct.pack_into("<I", other, 0, MAIN)
        struct.pack_into("<I", other, 4, 0x3ED)
        struct.pack_into("<I", other, 0x28, DB)
        struct.pack_into("<I", other, 0x34, STUB)
        for so, eo, s, e in ((0x3c, 0x38, 0x140010, 0x140020), (0x30, 0x2c, 0x140040, 0x140080),
                             (0x0c, 0x08, 0x140100, 0x140200), (0x24, 0x20, 0x140020, 0x140040)):
            struct.pack_into("<I", other, so, s); struct.pack_into("<I", other, eo, e)
        bad["ambiguous"], _ = make_case(rng, "newer", False, extra_pool=bytes(other))
        lz = bytearray(make_case(rng, "older", True)[0])
        lz[-8:-4] = struct.pack("<I", 0x08FFFFFF)    # footer claims too much
        bad["bad-lz-footer"] = bytes(lz)
        for name, data in bad.items():
            rc, got, err = run(tool, data, tmp)
            ok = rc != 0 and got is None
            print(f"{'PASS' if ok else 'FAIL'} reject {name}: {err.strip().splitlines()[-1] if err.strip() else ''}")
            failures += not ok
    print("all tests passed" if not failures else f"{failures} test(s) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
