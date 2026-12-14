#!/usr/bin/env python3
"""Build and cryptographically sign a local Alpine APKv2 armhf repository.

Generates genuine APKv2 .apk packages (3 concatenated gzip streams:
signature tar.gz + control .PKGINFO tar.gz + PAX data tar.gz with
APK-TOOLS.checksum.SHA1) and a signed APKINDEX.tar.gz (2 concatenated gzip
streams: signature tar.gz + DESCRIPTION/APKINDEX tar.gz).

No external Python packages required; uses stdlib + openssl CLI.
"""

import argparse
import base64
import gzip
import hashlib
import io
import json
import os
import stat
import subprocess
import sys
import tarfile
import tempfile
import zlib

KEY_NAME = "linux3ds@local.rsa.pub"
ARCH = "armhf"
URL = "https://github.com/AeEn123/linux3ds-enhanced"
LICENSE = "GPL-2.0-or-later"


def gzip_bytes(raw: bytes) -> bytes:
    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, compresslevel=9, mtime=0) as gz:
        gz.write(raw)
    return buf.getvalue()


def tar_single_bytes(
    name: str, payload: bytes, mode: int = 0o644, mtime: int = 0, cut: bool = False
) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        ti = tarfile.TarInfo(name=name)
        ti.size = len(payload)
        ti.mode = mode
        ti.mtime = mtime
        ti.uid = 0
        ti.gid = 0
        ti.uname = "root"
        ti.gname = "root"
        tf.addfile(ti, io.BytesIO(payload))
    raw = buf.getvalue()
    if cut:
        # APKv2 non-final gzip streams MUST omit trailing 512-byte EOF zero blocks
        # (equivalent to `abuild-tar --cut`) because apk-tools concatenates the
        # uncompressed streams into a single logical tar archive.
        exact_len = 512 + ((len(payload) + 511) // 512) * 512
        raw = raw[:exact_len]
    return raw


def tar_multi_bytes(items: list[tuple[str, bytes, int]], mtime: int = 0) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        for name, payload, mode in items:
            ti = tarfile.TarInfo(name=name)
            ti.size = len(payload)
            ti.mode = mode
            ti.mtime = mtime
            ti.uid = 0
            ti.gid = 0
            ti.uname = "root"
            ti.gname = "root"
            tf.addfile(ti, io.BytesIO(payload))
    # Trim tarfile's 10 KiB record padding down to standard 2x512-byte EOF blocks
    raw = buf.getvalue()
    zero_block = b"\x00" * 512
    while len(raw) >= 1536 and raw[-1536:] == zero_block * 3:
        raw = raw[:-512]
    return raw


def build_data_stream(root_dir: str, mtime: int) -> tuple[bytes, int]:
    """Pack root_dir into a PAX tar.gz with APK-TOOLS.checksum.SHA1 headers.
    Returns (gzip_bytes, total_installed_bytes)."""
    buf = io.BytesIO()
    installed_size = 0
    entries: list[str] = []
    for dirpath, dirnames, filenames in os.walk(root_dir):
        dirnames.sort()
        filenames.sort()
        rel_dir = os.path.relpath(dirpath, root_dir)
        if rel_dir != ".":
            entries.append(rel_dir)
        for fn in filenames:
            rel = fn if rel_dir == "." else os.path.join(rel_dir, fn)
            entries.append(rel)

    with tarfile.open(fileobj=buf, mode="w", format=tarfile.PAX_FORMAT) as tf:
        for rel in entries:
            full = os.path.join(root_dir, rel)
            st = os.lstat(full)
            rel_posix = rel.replace(os.sep, "/")
            ti = tarfile.TarInfo(name=rel_posix)
            ti.uid = 0
            ti.gid = 0
            ti.uname = "root"
            ti.gname = "root"
            ti.mtime = mtime
            if stat.S_ISDIR(st.st_mode):
                ti.type = tarfile.DIRTYPE
                ti.mode = stat.S_IMODE(st.st_mode) or 0o755
                tf.addfile(ti)
            elif stat.S_ISLNK(st.st_mode):
                ti.type = tarfile.SYMTYPE
                ti.linkname = os.readlink(full)
                ti.mode = 0o777
                tf.addfile(ti)
            elif stat.S_ISREG(st.st_mode):
                with open(full, "rb") as f:
                    data = f.read()
                ti.type = tarfile.REGTYPE
                ti.size = len(data)
                ti.mode = stat.S_IMODE(st.st_mode)
                ti.pax_headers = {
                    "APK-TOOLS.checksum.SHA1": hashlib.sha1(data).hexdigest()
                }
                tf.addfile(ti, io.BytesIO(data))
                installed_size += len(data)
            else:
                raise RuntimeError(f"Unsupported file type in package: {full}")
    return gzip_bytes(buf.getvalue()), installed_size


def rsa_sign_sha1(privkey_path: str, data: bytes) -> bytes:
    with tempfile.NamedTemporaryFile(delete=False) as tf:
        tf.write(data)
        tmp_path = tf.name
    try:
        res = subprocess.run(
            ["openssl", "dgst", "-sha1", "-sign", privkey_path, tmp_path],
            check=True,
            capture_output=True,
        )
        return res.stdout
    finally:
        os.unlink(tmp_path)


def rsa_verify_sha1(pubkey_path: str, data: bytes, sig: bytes) -> bool:
    with tempfile.NamedTemporaryFile(delete=False) as df, tempfile.NamedTemporaryFile(delete=False) as sf:
        df.write(data)
        sf.write(sig)
        dpath, spath = df.name, sf.name
    try:
        res = subprocess.run(
            ["openssl", "dgst", "-sha1", "-verify", pubkey_path, "-signature", spath, dpath],
            capture_output=True,
        )
        return res.returncode == 0
    finally:
        os.unlink(dpath)
        os.unlink(spath)


def split_gzip_streams(data: bytes) -> list[tuple[bytes, bytes]]:
    streams = []
    off = 0
    while off < len(data):
        d = zlib.decompressobj(16 + zlib.MAX_WBITS)
        out = d.decompress(data[off:])
        out += d.flush()
        consumed = len(data) - off - len(d.unused_data)
        if consumed <= 0:
            raise RuntimeError("Invalid gzip stream boundary")
        streams.append((data[off : off + consumed], out))
        off += consumed
    return streams


def build_apk(spec: dict, privkey_path: str, out_dir: str, builddate: int) -> dict:
    pkgname = spec["pkgname"]
    pkgver = spec["pkgver"]
    pkgdesc = spec["pkgdesc"]
    depends = spec.get("depends", [])
    provides = spec.get("provides", [])
    install_if = spec.get("install_if", [])
    root_dir = spec["root"]

    data_gz, installed_size = build_data_stream(root_dir, builddate)
    datahash = hashlib.sha256(data_gz).hexdigest()

    pkginfo_lines = [
        "# Generated by linux3ds-enhanced build-apk-repo.py",
        f"pkgname = {pkgname}",
        f"pkgver = {pkgver}",
        f"pkgdesc = {pkgdesc}",
        f"url = {URL}",
        f"builddate = {builddate}",
        "packager = linux3ds-enhanced",
        f"size = {installed_size}",
        f"arch = {ARCH}",
        f"origin = {pkgname}",
        f"license = {LICENSE}",
    ]
    for dep in depends:
        pkginfo_lines.append(f"depend = {dep}")
    for prov in provides:
        pkginfo_lines.append(f"provides = {prov}")
    if install_if:
        pkginfo_lines.append(f"install_if = {' '.join(install_if)}")
    pkginfo_lines.append(f"datahash = {datahash}")
    pkginfo_bytes = ("\n".join(pkginfo_lines) + "\n").encode("utf-8")

    ctrl_gz = gzip_bytes(tar_single_bytes(".PKGINFO", pkginfo_bytes, 0o644, builddate, cut=True))
    sig_bytes = rsa_sign_sha1(privkey_path, ctrl_gz)
    sig_gz = gzip_bytes(tar_single_bytes(f".SIGN.RSA.{KEY_NAME}", sig_bytes, 0o644, builddate, cut=True))

    apk_bytes = sig_gz + ctrl_gz + data_gz
    apk_name = f"{pkgname}-{pkgver}.apk"
    apk_path = os.path.join(out_dir, apk_name)
    with open(apk_path, "wb") as f:
        f.write(apk_bytes)

    ctrl_q1 = "Q1" + base64.b64encode(hashlib.sha1(ctrl_gz).digest()).decode("ascii")
    return {
        "C": ctrl_q1,
        "P": pkgname,
        "V": pkgver,
        "A": ARCH,
        "S": str(len(apk_bytes)),
        "I": str(installed_size),
        "T": pkgdesc,
        "U": URL,
        "L": LICENSE,
        "o": pkgname,
        "t": str(builddate),
        "D": " ".join(depends),
        "p": " ".join(provides),
        "i": " ".join(install_if),
        "_file": apk_name,
    }


def build_repo(manifest_path: str, out_root: str, privkey_in: str | None, builddate: int) -> None:
    with open(manifest_path, "r", encoding="utf-8") as f:
        specs = json.load(f)

    arch_dir = os.path.join(out_root, ARCH)
    os.makedirs(arch_dir, exist_ok=True)
    pubkey_path = os.path.join(out_root, KEY_NAME)

    temp_priv = None
    if privkey_in:
        privkey_path = privkey_in
    else:
        fd, temp_priv = tempfile.mkstemp(prefix="l3ds-apk-key-", suffix=".rsa")
        os.close(fd)
        os.chmod(temp_priv, 0o600)
        subprocess.run(["openssl", "genrsa", "-out", temp_priv, "2048"], check=True, capture_output=True)
        privkey_path = temp_priv

    try:
        subprocess.run(
            ["openssl", "rsa", "-in", privkey_path, "-pubout", "-out", pubkey_path],
            check=True,
            capture_output=True,
        )

        entries = []
        for spec in specs:
            entries.append(build_apk(spec, privkey_path, arch_dir, builddate))

        # Assemble APKINDEX
        stanzas = []
        for e in entries:
            lines = [
                f"C:{e['C']}",
                f"P:{e['P']}",
                f"V:{e['V']}",
                f"A:{e['A']}",
                f"S:{e['S']}",
                f"I:{e['I']}",
                f"T:{e['T']}",
                f"U:{e['U']}",
                f"L:{e['L']}",
                f"o:{e['o']}",
                f"t:{e['t']}",
            ]
            if e["D"]:
                lines.append(f"D:{e['D']}")
            if e["p"]:
                lines.append(f"p:{e['p']}")
            if e.get("i"):
                lines.append(f"i:{e['i']}")
            stanzas.append("\n".join(lines) + "\n")
        index_bytes = ("\n".join(stanzas) + "\n").encode("utf-8")
        desc_bytes = b"linux3ds-enhanced local armhf repository\n"

        idx_tar = tar_multi_bytes(
            [("DESCRIPTION", desc_bytes, 0o644), ("APKINDEX", index_bytes, 0o644)],
            mtime=builddate,
        )
        idx_gz = gzip_bytes(idx_tar)
        idx_sig = rsa_sign_sha1(privkey_path, idx_gz)
        idx_sig_gz = gzip_bytes(
            tar_single_bytes(f".SIGN.RSA.{KEY_NAME}", idx_sig, 0o644, builddate, cut=True)
        )

        idx_path = os.path.join(arch_dir, "APKINDEX.tar.gz")
        with open(idx_path, "wb") as f:
            f.write(idx_sig_gz + idx_gz)

        # Write SHA256SUMS for every file in the local repo
        sum_lines = []
        rel_files = [KEY_NAME, f"{ARCH}/APKINDEX.tar.gz"] + [f"{ARCH}/{e['_file']}" for e in entries]
        for rel in sorted(rel_files):
            full = os.path.join(out_root, rel)
            h = hashlib.sha256(open(full, "rb").read()).hexdigest()
            sum_lines.append(f"{h}  {rel}\n")
        with open(os.path.join(out_root, "SHA256SUMS"), "w", encoding="utf-8") as f:
            f.writelines(sum_lines)
    finally:
        if temp_priv and os.path.exists(temp_priv):
            os.unlink(temp_priv)


def verify_repo(out_root: str) -> None:
    pubkey_path = os.path.join(out_root, KEY_NAME)
    arch_dir = os.path.join(out_root, ARCH)
    idx_path = os.path.join(arch_dir, "APKINDEX.tar.gz")

    if not os.path.isfile(pubkey_path):
        raise RuntimeError(f"missing {pubkey_path}")

    # 1. Verify SHA256SUMS
    sums_path = os.path.join(out_root, "SHA256SUMS")
    if os.path.isfile(sums_path):
        for line in open(sums_path, "r", encoding="utf-8"):
            line = line.strip()
            if not line:
                continue
            exp, rel = line.split(None, 1)
            got = hashlib.sha256(open(os.path.join(out_root, rel), "rb").read()).hexdigest()
            if got != exp:
                raise RuntimeError(f"SHA-256 mismatch for {rel}: {got} != {exp}")

    # 2. Verify APKINDEX.tar.gz RSA signature (and no trailing EOF zero block in Stream 0)
    idx_streams = split_gzip_streams(open(idx_path, "rb").read())
    if len(idx_streams) != 2:
        raise RuntimeError(f"APKINDEX.tar.gz expected 2 gzip streams, got {len(idx_streams)}")
    if len(idx_streams[0][1]) >= 512 and idx_streams[0][1][-512:] == b"\x00" * 512:
        raise RuntimeError("APKINDEX.tar.gz Stream 0 must omit trailing 512-byte EOF blocks")
    tf0 = tarfile.open(fileobj=io.BytesIO(idx_streams[0][1]), mode="r:")
    sig_m = tf0.getmembers()[0]
    if sig_m.name != f".SIGN.RSA.{KEY_NAME}":
        raise RuntimeError(f"unexpected index signature name {sig_m.name}")
    sig_bytes = tf0.extractfile(sig_m).read()
    if not rsa_verify_sha1(pubkey_path, idx_streams[1][0], sig_bytes):
        raise RuntimeError("APKINDEX.tar.gz RSA signature verification FAILED")

    tf1 = tarfile.open(fileobj=io.BytesIO(idx_streams[1][1]), mode="r:")
    idx_txt = tf1.extractfile("APKINDEX").read().decode("utf-8")

    # 3. Verify every package listed in APKINDEX
    pkg_count = 0
    for block in idx_txt.strip().split("\n\n"):
        kv = {}
        for line in block.splitlines():
            k, _, v = line.partition(":")
            kv[k] = v
        if "P" not in kv:
            continue
        pkg_count += 1
        apk_path = os.path.join(arch_dir, f"{kv['P']}-{kv['V']}.apk")
        raw = open(apk_path, "rb").read()
        if str(len(raw)) != kv["S"]:
            raise RuntimeError(f"{apk_path}: size {len(raw)} != S:{kv['S']}")
        streams = split_gzip_streams(raw)
        if len(streams) != 3:
            raise RuntimeError(f"{apk_path}: expected 3 gzip streams, got {len(streams)}")
        for s_idx in (0, 1):
            if len(streams[s_idx][1]) >= 512 and streams[s_idx][1][-512:] == b"\x00" * 512:
                raise RuntimeError(f"{apk_path}: Stream {s_idx} must omit trailing 512-byte EOF blocks")

        # RSA signature over Stream 1
        ptf0 = tarfile.open(fileobj=io.BytesIO(streams[0][1]), mode="r:")
        psig_m = ptf0.getmembers()[0]
        psig_bytes = ptf0.extractfile(psig_m).read()
        if not rsa_verify_sha1(pubkey_path, streams[1][0], psig_bytes):
            raise RuntimeError(f"{apk_path}: RSA signature verification FAILED")

        # Control Q1 checksum matches APKINDEX C:
        got_c = "Q1" + base64.b64encode(hashlib.sha1(streams[1][0]).digest()).decode("ascii")
        if got_c != kv["C"]:
            raise RuntimeError(f"{apk_path}: C mismatch {got_c} != {kv['C']}")

        # datahash in .PKGINFO matches sha256(Stream 2)
        ptf1 = tarfile.open(fileobj=io.BytesIO(streams[1][1]), mode="r:")
        pkginfo = ptf1.extractfile(".PKGINFO").read().decode("utf-8")
        dh = ""
        for ln in pkginfo.splitlines():
            if ln.startswith("datahash = "):
                dh = ln.split(" = ", 1)[1].strip()
        exp_dh = hashlib.sha256(streams[2][0]).hexdigest()
        if dh != exp_dh:
            raise RuntimeError(f"{apk_path}: datahash mismatch {dh} != {exp_dh}")

    if pkg_count == 0:
        raise RuntimeError("APKINDEX contains 0 packages")
    print(f"apk-repo verify ok: {pkg_count} signed armhf packages in {out_root}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", help="JSON package spec list")
    ap.add_argument("--out", required=True, help="Output repo root directory")
    ap.add_argument("--key", default=None, help="Optional RSA private key PEM (else ephemeral)")
    ap.add_argument("--builddate", type=int, default=int(os.environ.get("SOURCE_DATE_EPOCH", "1765000000")))
    ap.add_argument("--verify", action="store_true", help="Verify an existing repo instead of building")
    args = ap.parse_args()

    if args.verify:
        verify_repo(args.out)
        return 0
    if not args.manifest:
        ap.error("--manifest is required when not using --verify")
    build_repo(args.manifest, args.out, args.key, args.builddate)
    verify_repo(args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
