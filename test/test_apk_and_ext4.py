#!/usr/bin/env python3
"""Host unit tests for:
  1. Local signed Alpine APKv2 repository builder + tamper rejection
  2. Partition-free ext4 image creation (mke2fs -t ext4) & e2fsck verification
  3. Alpine provisioner input validation (path traversal, FAT32 size cap, HTTPS-only)
  4. Static TLS verification gate (CURLOPT_SSL_VERIFYPEER / VERIFYHOST never 0)
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
APK_BUILDER = os.path.join(REPO, "scripts", "build-apk-repo.py")
PROVISIONER = os.path.join(
    REPO, "rootfs", "br2-external", "board", "linux3ds", "overlay",
    "usr", "sbin", "l3ds-alpine-provision"
)


class TestApkRepoAndExt4(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="l3ds-apk-ext4-")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_apk_repo_build_verify_and_tamper_rejection(self):
        pkg_root = os.path.join(self.tmp, "pkg_root")
        os.makedirs(os.path.join(pkg_root, "usr", "sbin"))
        os.makedirs(os.path.join(pkg_root, "etc", "init.d"))
        with open(os.path.join(pkg_root, "usr", "sbin", "ctr-osk"), "wb") as f:
            f.write(b"#!/bin/sh\necho ctr-osk\n")
        os.chmod(os.path.join(pkg_root, "usr", "sbin", "ctr-osk"), 0o755)
        with open(os.path.join(pkg_root, "etc", "init.d", "l3ds-osk"), "wb") as f:
            f.write(b"#!/sbin/openrc-run\n")
        os.chmod(os.path.join(pkg_root, "etc", "init.d", "l3ds-osk"), 0o755)

        manifest = os.path.join(self.tmp, "manifest.json")
        with open(manifest, "w") as f:
            json.dump([{
                "pkgname": "linux3ds-osk",
                "pkgver": "0.4.2-r0",
                "pkgdesc": "test osk package",
                "depends": ["so:libc.musl-armhf.so.1"],
                "provides": ["cmd:ctr-osk=0.4.2-r0"],
                "root": pkg_root,
            }], f)

        out = os.path.join(self.tmp, "repo")
        subprocess.run(
            ["python3", APK_BUILDER, "--manifest", manifest, "--out", out],
            check=True, capture_output=True,
        )
        # Verify clean pass
        subprocess.run(
            ["python3", APK_BUILDER, "--verify", "--out", out],
            check=True, capture_output=True,
        )
        # Ensure private key was NOT left in output dir
        for root, _, files in os.walk(out):
            for fn in files:
                self.assertFalse(fn.endswith(".rsa"), f"private key leaked: {fn}")

        # Tamper .apk payload and verify rejection
        apk = os.path.join(out, "armhf", "linux3ds-osk-0.4.2-r0.apk")
        with open(apk, "rb") as f:
            orig = f.read()
        tampered = bytearray(orig)
        tampered[-1] ^= 0x01
        with open(apk, "wb") as f:
            f.write(tampered)
        r = subprocess.run(
            ["python3", APK_BUILDER, "--verify", "--out", out],
            capture_output=True,
        )
        self.assertNotEqual(r.returncode, 0, "tampered .apk must fail verification")

    def test_ext4_image_creation_and_fsck(self):
        mke2fs = shutil.which("mke2fs") or shutil.which("mkfs.ext4") or "/sbin/mke2fs"
        e2fsck = shutil.which("e2fsck") or "/sbin/e2fsck"
        if not (os.path.exists(mke2fs) and os.path.exists(e2fsck)):
            self.skipTest("mke2fs/e2fsck not installed on host")

        img = os.path.join(self.tmp, "rootfs.img")
        # Allocate a 16 MiB partition-free ext4 image using exact provisioner flags
        with open(img, "wb") as f:
            f.truncate(16 * 1024 * 1024)
        r = subprocess.run(
            [mke2fs, "-t", "ext4", "-L", "alpine3ds", "-O", "^64bit", "-m", "1", "-F", img],
            capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 0, r.stderr)

        # Verify ext4 magic (0xEF53 at offset 0x438 in superblock)
        with open(img, "rb") as f:
            f.seek(0x400 + 0x38)
            magic = f.read(2)
        self.assertEqual(magic, b"\x53\xef", "missing ext4 superblock magic")

        # Verify clean e2fsck -fn
        r2 = subprocess.run([e2fsck, "-fn", img], capture_output=True, text=True)
        self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)

    def test_provisioner_rejects_unsafe_configs(self):
        def run_prov(conf_text):
            sd = tempfile.mkdtemp(dir=self.tmp)
            stage = os.path.join(sd, "linux", "alpine", "stage")
            os.makedirs(stage)
            with open(os.path.join(stage, "install.conf"), "w") as f:
                f.write(conf_text)
            return subprocess.run(
                ["sh", PROVISIONER, sd], capture_output=True, text=True
            )

        # 1. Path traversal in IMG_REL
        r = run_prov("IMG_REL=../../boot.firm\nIMG_MB=512\nALPINE_BRANCH=v3.25\nMIRROR=https://dl-cdn.alpinelinux.org/alpine\n")
        self.assertNotEqual(r.returncode, 0)
        # 2. Exceeds FAT32 4 GiB limit
        r = run_prov("IMG_REL=alpine/rootfs.img\nIMG_MB=4096\nALPINE_BRANCH=v3.25\nMIRROR=https://dl-cdn.alpinelinux.org/alpine\n")
        self.assertNotEqual(r.returncode, 0)
        # 3. Non-HTTPS mirror
        r = run_prov("IMG_REL=alpine/rootfs.img\nIMG_MB=512\nALPINE_BRANCH=v3.25\nMIRROR=http://evil.example/alpine\n")
        self.assertNotEqual(r.returncode, 0)

    def test_launcher_never_disables_tls_verification(self):
        src_dir = os.path.join(REPO, "launcher", "source")
        for fn in sorted(os.listdir(src_dir)):
            if not fn.endswith((".c", ".h")):
                continue
            with open(os.path.join(src_dir, fn), encoding="utf-8") as f:
                txt = f.read()
            txt = re.sub(r"/\*.*?\*/", " ", txt, flags=re.S)
            txt = re.sub(r"//[^\n]*", " ", txt)
            self.assertIsNone(
                re.search(r"CURLOPT_SSL_VERIFYPEER\s*,\s*0", txt),
                f"{fn} disables CURLOPT_SSL_VERIFYPEER!",
            )
            self.assertIsNone(
                re.search(r"CURLOPT_SSL_VERIFYHOST\s*,\s*0", txt),
                f"{fn} disables CURLOPT_SSL_VERIFYHOST!",
            )


if __name__ == "__main__":
    unittest.main()
