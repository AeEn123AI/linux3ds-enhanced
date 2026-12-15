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
GROWER = os.path.join(
    REPO, "rootfs", "br2-external", "board", "linux3ds", "overlay",
    "usr", "sbin", "l3ds-alpine-grow"
)
DESKTOP_SCRIPT = os.path.join(REPO, "alpine", "scripts", "l3ds-desktop")
HINT_SCRIPT = os.path.join(REPO, "alpine", "profile", "l3ds-desktop-hint.sh")
CLOCK_SCRIPT = os.path.join(
    REPO, "rootfs", "br2-external", "board", "linux3ds", "overlay",
    "usr", "sbin", "l3ds-clock"
)
TZ_PROFILE_SCRIPT = os.path.join(
    REPO, "rootfs", "br2-external", "board", "linux3ds", "overlay",
    "etc", "profile.d", "l3ds-tz.sh"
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

    def test_alpine_scripts_never_allow_untrusted_apk(self):
        for path in (PROVISIONER, DESKTOP_SCRIPT):
            with open(path, encoding="utf-8") as f:
                lines = [ln for ln in f if not ln.lstrip().startswith("#")]
            code = "\n".join(lines)
            self.assertNotIn("--allow-untrusted", code, f"{path} uses --allow-untrusted!")

    def test_grow_script_resizes_ext4_and_rejects_unsafe_inputs(self):
        mke2fs = shutil.which("mke2fs") or shutil.which("mkfs.ext4") or "/sbin/mke2fs"
        e2fsck = shutil.which("e2fsck") or "/sbin/e2fsck"
        resize2fs = shutil.which("resize2fs") or "/sbin/resize2fs"
        if not all(os.path.exists(b) for b in (mke2fs, e2fsck, resize2fs)):
            self.skipTest("mke2fs/e2fsck/resize2fs not installed on host")

        sd = tempfile.mkdtemp(dir=self.tmp)
        alpine_dir = os.path.join(sd, "linux", "alpine")
        os.makedirs(alpine_dir)
        img = os.path.join(alpine_dir, "rootfs.img")
        grow_conf = os.path.join(alpine_dir, "grow.conf")

        # Create a 20 MiB ext4 image (note: l3ds-alpine-grow enforces target >= 256 MiB
        # for real SD safety, so we test rejection of unsafe sizes & paths, and a real
        # 20 -> 260 MiB grow ONLY if host /tmp has >= 512 MiB free).
        with open(img, "wb") as f:
            f.truncate(20 * 1024 * 1024)
        subprocess.run(
            [mke2fs, "-t", "ext4", "-L", "alpine3ds", "-O", "^64bit", "-m", "1", "-F", img],
            check=True, capture_output=True,
        )

        # 1. Rejects path outside $SD/linux/
        with open(grow_conf, "w") as f:
            f.write("GROW_MB=512\n")
        r = subprocess.run(["sh", GROWER, sd, os.path.join(sd, "boot.firm")],
                           capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertFalse(os.path.exists(grow_conf), "grow.conf must be cleared on failure")

        # 2. Rejects > 3584 MiB (FAT32 cap)
        with open(grow_conf, "w") as f:
            f.write("GROW_MB=4096\n")
        r = subprocess.run(["sh", GROWER, sd, img], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)

        # 3. Rejects symlink image target
        sym = os.path.join(alpine_dir, "link.img")
        os.symlink(img, sym)
        with open(grow_conf, "w") as f:
            f.write("GROW_MB=512\n")
        r = subprocess.run(["sh", GROWER, sd, sym], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        os.unlink(sym)

        # 4. Real grow: 20 MiB -> 256 MiB (if /tmp has >= 512 MiB free)
        st_vfs = os.statvfs(self.tmp)
        if st_vfs.f_bavail * st_vfs.f_frsize >= 512 * 1024 * 1024:
            env = os.environ.copy()
            env["PATH"] = "/sbin:/usr/sbin:" + env.get("PATH", "")
            with open(grow_conf, "w") as f:
                f.write("GROW_MB=256\n")
            r = subprocess.run(["sh", GROWER, sd, img], env=env, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(os.path.getsize(img), 256 * 1024 * 1024)
            self.assertFalse(os.path.exists(grow_conf))
            r_chk = subprocess.run([e2fsck, "-fn", img], capture_output=True, text=True)
            self.assertEqual(r_chk.returncode, 0, r_chk.stdout + r_chk.stderr)

    def test_login_hint_profile_script(self):
        # Non-interactive shell must emit nothing
        r_nonint = subprocess.run(
            ["sh", "-c", f". '{HINT_SCRIPT}'"],
            capture_output=True, text=True, check=True,
        )
        self.assertEqual(r_nonint.stdout, "")
        # Verify the script contains the expected l3ds-desktop xfce/icewm notice
        with open(HINT_SCRIPT, encoding="utf-8") as f:
            body = f.read()
        self.assertIn("l3ds-desktop xfce", body)
        self.assertIn("l3ds-desktop icewm", body)
        self.assertIn("/etc/linux3ds-desktop", body)

    def test_l3ds_clock_offset_timezone_and_safety(self):
        # 1. Static guard: l3ds-clock must NEVER write to the raw hardware RTC (hwclock)
        with open(CLOCK_SCRIPT, encoding="utf-8") as f:
            code = "\n".join(ln for ln in f.read().splitlines()
                             if not ln.lstrip().startswith("#"))
        self.assertNotIn("hwclock", code)
        # Shell syntax check on both clock scripts
        for p in (CLOCK_SCRIPT, TZ_PROFILE_SCRIPT):
            r = subprocess.run(["sh", "-n", p], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f"sh -n failed for {p}: {r.stderr}")

        sd = tempfile.mkdtemp(dir=self.tmp)
        sdl = os.path.join(sd, "linux")
        os.makedirs(sdl)
        state = tempfile.mkdtemp(dir=self.tmp)
        etc_tz = os.path.join(self.tmp, "linux3ds-tz")
        clock_file = os.path.join(sdl, "clock.txt")
        cfg_file = os.path.join(sdl, "config.txt")
        ini_file = os.path.join(sdl, "launcher.ini")

        with open(cfg_file, "w") as f:
            f.write("TIMEZONE=UTC\nNTP_ENABLE=1\n")
        with open(ini_file, "w") as f:
            f.write("[clock]\ntimezone=UTC\nntp_enable=1\n")
        # Alfie's UK scenario: raw MCU RTC 1h ahead (16:30), CFG offset = -3600s -> 15:30 UTC
        with open(clock_file, "w") as f:
            f.write("HORIZON_EPOCH=1765812600\nRTC_OFFSET_SEC=-3600\nRTC_OFFSET_VALID=1\n")

        base_env = os.environ.copy()
        base_env.update({
            "L3DS_SD": sd,
            "L3DS_STATE": state,
            "L3DS_ETC_TZ": etc_tz,
            "L3DS_DRY_RUN": "1",
            "L3DS_FAKE_NOW": "1765816200",
        })
        r = subprocess.run(["sh", CLOCK_SCRIPT, "boot"], env=base_env,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        applied_path = os.path.join(state, "clock_boot_applied")
        with open(applied_path) as f:
            applied = f.read()
        self.assertIn("before=1765816200", applied)
        self.assertIn("after=1765812600", applied)
        self.assertIn("applied=1", applied)
        self.assertIn("reason=rtc_offset(-3600s)", applied)

        # 2. Idempotency: re-running boot must NOT double-apply -3600s
        r2 = subprocess.run(["sh", CLOCK_SCRIPT, "boot"], env=base_env,
                            capture_output=True, text=True)
        self.assertEqual(r2.returncode, 0, r2.stderr)
        with open(applied_path) as f:
            self.assertEqual(f.read(), applied)

        # 3. UK summer BST (2026-07-15 16:30 BST wall clock -> 15:30 UTC internal clock)
        os.unlink(applied_path)
        with open(cfg_file, "w") as f:
            f.write("TIMEZONE=uk\nNTP_ENABLE=1\n")
        with open(clock_file, "w") as f:
            f.write("HORIZON_EPOCH=1784133000\nRTC_OFFSET_SEC=0\nRTC_OFFSET_VALID=1\n")
        env_bst = dict(base_env, L3DS_FAKE_NOW="1784133000", L3DS_ZONEINFO="/nonexistent")
        r3 = subprocess.run(["sh", CLOCK_SCRIPT, "boot"], env=env_bst,
                            capture_output=True, text=True)
        self.assertEqual(r3.returncode, 0, r3.stderr)
        with open(applied_path) as f:
            bst_txt = f.read()
        self.assertIn("tz=GMT0BST,M3.5.0/1,M10.5.0", bst_txt)
        self.assertIn("after=1784129400", bst_txt)  # 15:30 UTC = 16:30 BST

        # 4. Dead battery RTC reset to year 2000 clamps up to HORIZON_EPOCH floor
        os.unlink(applied_path)
        with open(cfg_file, "w") as f:
            f.write("TIMEZONE=UTC\n")
        with open(clock_file, "w") as f:
            f.write("HORIZON_EPOCH=1765812600\nRTC_OFFSET_SEC=0\nRTC_OFFSET_VALID=1\n")
        env_dead = dict(base_env, L3DS_FAKE_NOW="946684805")
        r4 = subprocess.run(["sh", CLOCK_SCRIPT, "boot"], env=env_dead,
                            capture_output=True, text=True)
        self.assertEqual(r4.returncode, 0, r4.stderr)
        with open(applied_path) as f:
            dead_txt = f.read()
        self.assertIn("after=1765812600", dead_txt)
        self.assertIn("reason=horizon_floor", dead_txt)

        # 5. l3ds-clock tz uk / reset updates tz.env, etc_tz, config.txt, and launcher.ini
        def _read(p):
            with open(p, encoding="utf-8") as fh:
                return fh.read()

        r5 = subprocess.run(["sh", CLOCK_SCRIPT, "tz", "uk"], env=env_bst,
                            capture_output=True, text=True)
        self.assertEqual(r5.returncode, 0, r5.stdout + r5.stderr)
        self.assertIn("GMT0BST,M3.5.0/1,M10.5.0", _read(os.path.join(state, "tz.env")))
        self.assertEqual(_read(etc_tz).strip(), "GMT0BST,M3.5.0/1,M10.5.0")
        self.assertIn("TIMEZONE=GMT0BST,M3.5.0/1,M10.5.0", _read(cfg_file))
        self.assertIn("timezone=GMT0BST,M3.5.0/1,M10.5.0", _read(ini_file))

        r6 = subprocess.run(["sh", CLOCK_SCRIPT, "tz", "reset"], env=env_bst,
                            capture_output=True, text=True)
        self.assertEqual(r6.returncode, 0, r6.stdout + r6.stderr)
        self.assertFalse(os.path.exists(etc_tz))
        self.assertIn("export TZ='UTC'", _read(os.path.join(state, "tz.env")))
        self.assertIn("TIMEZONE=UTC", _read(cfg_file))


if __name__ == "__main__":
    unittest.main()
