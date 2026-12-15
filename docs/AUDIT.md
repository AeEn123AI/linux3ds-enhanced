# Security & Safety Audit Guide (`linux3ds-enhanced`)

This guide gives a structured reading order for auditing `linux3ds-enhanced` before placing personal credentials (such as SSH keys or WiFi passphrases) on an installed distro. **Security- and safety-critical components are listed first**, with exact file paths, rough line counts, what each file can access, and how to re-verify every invariant locally.

---

## Trust & Safety Model in Brief

1. **System NAND (eMMC) and SPI NVRAM are never written** by the CIA launcher, the ARM9 boot loader, `arm9linuxfw`, or the Linux kernel.
2. **Boot files are never modified:** `/boot.firm`, `boot9strap`, `FIRM0`/`FIRM1`, and `/luma/config.ini` are never written.
3. **No SD repartitioning:** Downloaded distros live inside a single partition-free ext4 image file (`/linux/alpine/rootfs.img`) loop-mounted from the existing FAT32 SD card.
4. **End-to-end cryptographic verification for distro downloads:** HTTPS only (TLS >= 1.2 via `3ds-curl` + `3ds-mbedtls`), real certificate verification against a bundled Mozilla/Debian CA list (`CURLOPT_SSL_VERIFYPEER=1`, `CURLOPT_SSL_VERIFYHOST=2`), real 3DS hardware RNG (`sslcInit(0)` fail-closed), SHA-256 of every staged file, and official Alpine RSA-4096 signature verification of `APKINDEX.tar.gz` and every `.apk` package (verified both in the launcher and again by Alpine's `/sbin/apk` without `--allow-untrusted`).
5. **Secrets stay out of logs:** WiFi passphrases/PSKs, proxy credentials, and `ROOT_PASSWORD` are redacted in launcher logs and Linux logs; verified WPA/WPA2 slots are exported as raw 64-hex PBKDF2 PSKs rather than plaintext passphrases.

---

## Recommended Reading Order (Security-Critical First)

### Stage 1 — NAND & NVRAM Hardware Isolation (Kernel + ARM9)

Audit these first: they guarantee Linux and the boot loader physically cannot write the 3DS eMMC (NAND) or SPI NVRAM flash, even if userspace is compromised.

| # | File | ~Lines | What to verify |
|---|---|---:|---|
| 1 | [`patches/linux/0001-nintendo3ds-add-CTR_NAND_GUARD.patch`](../patches/linux/0001-nintendo3ds-add-CTR_NAND_GUARD.patch) | 73 | Refuses to bind `ctr_sdhc` to ARM9 SD/MMC addresses `0x10006000`–`0x10007FFF` (eMMC); makes `CONFIG_CTR_PXI` depend on `!CTR_NAND_GUARD`. |
| 2 | [`patches/linux/0002-ARM-dts-nintendo3ds-keep-the-NVRAM-flash-disabled.patch`](../patches/linux/0002-ARM-dts-nintendo3ds-keep-the-NVRAM-flash-disabled.patch) | 36 | Sets `status = "disabled"` on `jedec,spi-nor` (`nvram@1`) so system settings/WiFi NVRAM is never bound. |
| 3 | [`configs/linux3ds-wifi.fragment`](../configs/linux3ds-wifi.fragment) | 113 | Disables `CTR_PXI`, `DEVMEM`, `MTD`, `I2C_CHARDEV`, `UIO`; enables `CTR_NAND_GUARD=y`, `EXT4_FS=y`, `BLK_DEV_LOOP=y`. |
| 4 | [`patches/arm9linuxfw/0001-pxicmd-deny-by-default-NAND-guard.patch`](../patches/arm9linuxfw/0001-pxicmd-deny-by-default-NAND-guard.patch) | 126 | Replaces upstream's arbitrary ARM9 MMIO write service with a deny-by-default empty allowlist (`pxicmd_write_allow`), blocks reads of `0x10006000–0x10008000`, and embeds tag `A9LFW-NAND-GUARD-v1`. |
| 5 | [`patches/firm_linux_loader/0001-Make-the-loader-read-only-and-drop-NAND-sector-I-O.patch`](../patches/firm_linux_loader/0001-Make-the-loader-read-only-and-drop-NAND-sector-I-O.patch) | 645 | Compiles FatFs with `_FS_READONLY=1` / `_USE_WRITE=0` and strips `sdmmc_nand_readsectors`/`writesectors` and `sdmmc_sdcard_writesectors`. |
| 6 | [`patches/linux/0005-nintendo3ds-add-atomic-MCU-reboot-and-poweroff-handl.patch`](../patches/linux/0005-nintendo3ds-add-atomic-MCU-reboot-and-poweroff-handl.patch) | 358 | Minimal polled I2C writes strictly to MCU power/reset register (`0x20`) and panic/oops LED. |

*(The remaining kernel/loader patches — `patches/linux/0003..0004`, `0006..0009` and `patches/firm_linux_loader/0002..0005` — cover out-of-tree build fix, SDIO debug tracing, evdev touch/buttons, and seamless-boot diagnostics; seamless boot is currently disabled by default.)*

---

### Stage 2 — Automated NAND Safety Gate & CIA Permissions

| # | File | ~Lines | What to verify |
|---|---|---:|---|
| 7 | [`scripts/check-safety.sh`](../scripts/check-safety.sh) | 292 | Build-failing gate enforced in CI and every local build: checks kernel `.config`, decompiled DTBs, `arm9linuxfw.bin` guard tag, loader ELF symbols, launcher ELF forbidden NAND/CFG/AM/FSPXI symbols, launcher source regex scan, `cia.rsf` permissions, AGB wrappers, and both zip layouts. |
| 8 | [`launcher/assets/cia.rsf`](../launcher/assets/cia.rsf) | 164 | ExHeader permissions: grants `DirectSdmc` and read-only system content access (`CategorySystemApplication`, `CategoryFileSystemTool`, `CategorySystemSettings`); **zero** `CtrNandRw`, `CtrNandRoWrite`, `TwlNandData`, or raw NAND mounts. Network services added for downloader: `soc:U` (sockets) and `ssl:C` (hardware RNG for mbedTLS). |

---

### Stage 3 — Launcher Firmlaunch, SD Writes, NWM & WiFi Read-Only Access

| # | File | ~Lines | What to verify |
|---|---|---:|---|
| 9 | [`launcher/source/sd_install.c`](../launcher/source/sd_install.c) | 537 | Strict SD destination allowlist (`l3ds_sd_path_allowed`: only `linux/*`, `luma/payloads/*.firm` excluding `GodMode9.firm`, `gm9/scripts/*.gm9`; rejects `..` and `\`). Atomic `.tmp` + `fsync` + SHA-256 verify + rename. |
| 10 | [`launcher/source/luma_launch.c`](../launcher/source/luma_launch.c) | 632 | Verifies exact Luma3DS release + commit + SD mode, reads (never writes) `/luma/config.ini`, backs up foreign `/luma/agb.firm` (SHA-256 verified) before installing temporary wrapper, rolls back on failure, recovers on next startup. |
| 11 | [`agb_wrapper/validate_agb_wrapper.py`](../agb_wrapper/validate_agb_wrapper.py) | 499 | Simulates Luma3DS v13.3.3/v13.4/v13.5 `patchAgbFirm()` against the synthetic AGB wrapper and verifies payload integrity. |
| 12 | [`launcher/source/dtb_patch.c`](../launcher/source/dtb_patch.c) | 395 | Bounds-checked FDT v17 parser that modifies **only** `/chosen/bootargs`, keeping every hardware node, initrd range, and `status = "disabled"` property byte-identical. |
| 13 | [`launcher/source/nwm_fw.c`](../launcher/source/nwm_fw.c) | 1183 | Read-only extraction of console's own NWM WiFi module (`FS_OPEN_READ` only, 15 s timeout, literal-pool + AR6014FW container validation). |
| 14 | [`launcher/source/wifi_cfg.c`](../launcher/source/wifi_cfg.c) & [`clock_sync.c`](../launcher/source/clock_sync.c) | 866 + 117 | Read-only 3DS CFG parsers: WiFi slots (`0x00080000`–`0x00080002`, PBKDF2-HMAC-SHA1 PSK, secret redaction, `l3ds_memzero`) and read-only Horizon clock + User Time Offset (`osGetTime()` + `CFGU_GetConfigInfoBlk2` block `0x00030001` → atomic `/linux/clock.txt`). |
| 15 | [`launcher/source/crypto_util.c`](../launcher/source/crypto_util.c) | 357 | Self-contained SHA-256, SHA-1, HMAC-SHA1, PBKDF2-HMAC-SHA1, CRC-16/ARC, and volatile `l3ds_memzero`. |

---

### Stage 4 — Distro Downloader, TLS Verification & Alpine Signature Checks (NEW)

Audit these carefully before trusting downloaded packages on your 3DS:

| # | File | ~Lines | What to verify |
|---|---|---:|---|
| 16 | [`launcher/source/net_dl.c`](../launcher/source/net_dl.c) | 809 | `l3ds_net_init`: checks WiFi (`acInit`), **fail-closed `sslcInit(0)`** (so `3ds-mbedtls` `mbedtls_hardware_poll` has real hardware RNG!), `socInit`, `curl_global_init`. `curl_fetch_3ds`: enforces **HTTPS only** (`CURLOPT_PROTOCOLS_STR="https"`, `CURLOPT_REDIR_PROTOCOLS_STR="https"`), **`CURLOPT_SSL_VERIFYPEER=1L`**, **`CURLOPT_SSL_VERIFYHOST=2L`**, `CURL_SSLVERSION_TLSv1_2`, bundled `CURLOPT_CAINFO` (`romfs:/ssl/cacert.pem`). Downloads to `.part`, handles HTTP 206 resume / 200 restart / 416 retry, verifies SHA-256 + Alpine RSA signatures before promoting. |
| 17 | [`launcher/include/net_dl.h`](../launcher/include/net_dl.h) | 127 | Downloader API, progress struct, and injectable transport interface used by ASan/UBSan host unit tests. |
| 18 | [`launcher/source/distro.c`](../launcher/source/distro.c) | 2020 | Two-option distro catalog (Minimal offline vs Alpine ~8 MB HTTPS; legacy IceWM/XFCE keys map safely to Alpine), strict HTTPS mirror/branch/filename validators, `latest-releases.yaml` parser, 64-bit SD free-space check (`statvfs` + 3584 MiB FAT32 cap), streaming APKv2 gzip splitter + **RSA PKCS#1 v1.5 signature verifier** (`mbedtls_pk_verify` on 3DS / OpenSSL on host) checking `.SIGN.RSA.*` against `romfs:/keys/*.rsa.pub`, `C:Q1` control SHA-1 check, `.PKGINFO` `datahash` Stream 2 SHA-256 check, streaming `main` `APKINDEX` dependency + `install_if` solver, and atomic `stage/SHA256SUMS` + `stage/install.conf` writer. |
| 19 | [`launcher/include/distro.h`](../launcher/include/distro.h) | 181 | Distro metadata types, verification functions, and staging status API. |
| 20 | [`alpine/keys/`](../alpine/keys/) | 2 files | Official Alpine Linux `armhf` release signing public keys (`alpine-devel@lists.alpinelinux.org-616a9724.rsa.pub` and `524d27bb.rsa.pub`), SHA-256 cross-checked against upstream `aports/3.25-stable/main/alpine-keys/`. |

---

### Stage 5 — First-Boot Ext4 Installer, Offline Image Grow, `l3ds-desktop`, Local APK Repo & Services

| # | File | ~Lines | What to verify |
|---|---|---:|---|
| 21 | [`rootfs/br2-external/board/linux3ds/overlay/init`](../rootfs/br2-external/board/linux3ds/overlay/init) | 157 | PID 1 initramfs entrypoint. Leaves seamless boots and Minimal offline boots untouched (read-only peek at `config.txt`); for `DISTRO=alpine`, runs provisioner if staged, runs `l3ds-alpine-grow` offline if `grow.conf` is pending, runs `e2fsck -p`, loop-mounts `/linux/alpine/rootfs.img`, moves `/mnt/sd` and `/dev`, and `switch_root`s into Alpine `/sbin/init`. Falls back to Minimal on any error. |
| 22 | [`rootfs/br2-external/board/linux3ds/overlay/usr/sbin/l3ds-alpine-provision`](../rootfs/br2-external/board/linux3ds/overlay/usr/sbin/l3ds-alpine-provision) | 338 | Parses `install.conf` without `eval`, rejects path traversal (`..`, leading `/`), clamps `IMG_MB` to `256..3584` (default `1024`), enforces `https://` mirror, checks `df` free space, runs `sha256sum -c SHA256SUMS` on both staged Alpine files and bundled `l3ds-repo`, formats ext4 (`mke2fs -t ext4`), extracts `minirootfs.tar.gz`, installs `linux3ds@local.rsa.pub` + `/var/lib/linux3ds-repo`, and runs `chroot /sbin/apk add --no-network` (**no `--allow-untrusted`** — enforces RSA signatures on every Alpine and 3DS package). |
| 23 | [`rootfs/br2-external/board/linux3ds/overlay/usr/sbin/l3ds-alpine-grow`](../rootfs/br2-external/board/linux3ds/overlay/usr/sbin/l3ds-alpine-grow) | 112 | Offline ext4 image grower triggered by `/linux/alpine/grow.conf` before loop-mounting. Clears `grow.conf` immediately (no boot loops), rejects symlinks, traversal, or paths outside `/mnt/sd/linux/`, clamps `GROW_MB` to `256..3584`, checks SD free space, runs `e2fsck -f -p` before and after appending zeros strictly to `rootfs.img` and running `resize2fs`. Never repartitions or writes NAND. |
| 24 | [`alpine/scripts/l3ds-desktop`](../alpine/scripts/l3ds-desktop) & [`alpine/profile/l3ds-desktop-hint.sh`](../alpine/profile/l3ds-desktop-hint.sh) | 646 + 11 | In-Alpine desktop installer (`xfce`, `icewm`, `status`, `remove`, `grow <MB>`) and ash login hint. Checks RAM (New 3DS 256 MB gate), rootfs free space/inodes, and network; runs `apk update && apk add` strictly **without `--allow-untrusted`** in 3 resumable virtual stages (`.l3ds-desktop-x11`, `.l3ds-desktop-apps`, `.l3ds-desktop-wm`); enables OpenRC `l3ds-ui`/`dbus` via `/etc/linux3ds-desktop`; `grow` only writes `grow.conf` for offline initramfs resize. |
| 25 | [`scripts/build-apk-repo.py`](../scripts/build-apk-repo.py) & [`scripts/build-apk-repo.sh`](../scripts/build-apk-repo.sh) | 435 + 142 | Builds and RSA-signs the 4 local 3DS `.apk` packages (`linux3ds-kernel-modules`, `linux3ds-base`, `linux3ds-osk`, `linux3ds-desktop`) and `APKINDEX.tar.gz`. Uses an ephemeral RSA-2048 private key discarded immediately after signing (unless `L3DS_APK_KEY` is supplied by the builder); only the public key `linux3ds@local.rsa.pub` leaves the build. |
| 26 | [`alpine/openrc/`](../alpine/openrc/) (`l3ds-sd`, `l3ds-osk`, `l3ds-powerd`, `l3ds-wifi`, `l3ds-ssh`, `l3ds-ui`) | ~360 total | OpenRC service scripts installed by `linux3ds-base`. Check `l3ds-ssh` (persists Dropbear host key in `/mnt/sd/linux/ssh/`, loads `/mnt/sd/linux/authorized_keys`, never passes `-B` empty-password login), `l3ds-wifi` (never logs passphrases, redacts scan/wpa logs), and `l3ds-ui` (honors `/etc/linux3ds-desktop`). |
| 27 | [`rootfs/br2-external/board/linux3ds/overlay/usr/sbin/wifi`](../rootfs/br2-external/board/linux3ds/overlay/usr/sbin/wifi), [`l3ds-clock`](../rootfs/br2-external/board/linux3ds/overlay/usr/sbin/l3ds-clock) & [`redact`](../rootfs/br2-external/board/linux3ds/overlay/usr/lib/linux3ds/redact) | 322 + 379 + 45 | WiFi bring-up, AR6014 firmware extraction into RAM only (never written to SD), log redaction filter, and `l3ds-clock` (applies Horizon's read-only `/linux/clock.txt` offset to Linux's UTC system clock, syncs NTP via BusyBox `ntpd`, manages display `TZ`, and **never** calls `hwclock -w` / never writes raw MCU RTC). |

---

### Stage 6 — Settings, UI, and Input/Display Daemons (Lower Risk)

| # | File | ~Lines | Role |
|---|---|---:|---|
| 28 | [`launcher/source/settings.c`](../launcher/source/settings.c) & [`main.c`](../launcher/source/main.c) | 637 + 308 | `launcher.ini` / `config.txt` persistence (never writes WiFi or root passwords to `launcher.ini` or `launcher.log`; wipes secret buffers before exit; maps legacy IceWM/XFCE distro keys to Alpine). |
| 29 | [`launcher/source/ui_menu.c`](../launcher/source/ui_menu.c) & [`ui_draw.c`](../launcher/source/ui_draw.c) | 2260 + 327 | Touch/button UI, first-run 2-option Distro Picker, download progress screen, redacted log viewer. |
| 30 | [`tools/ctr-osk/`](../tools/ctr-osk/) & [`tools/ctr-xbridge/`](../tools/ctr-xbridge/) | ~2200 total | Bottom-screen touch keyboard/trackpad (`uinput`), circle-pad mouse, power button daemon, and Xvfb→fb0 display bridge. |
| 31 | [`scripts/fetch-sources.sh`](../scripts/fetch-sources.sh) & [`scripts/build-launcher.sh`](../scripts/build-launcher.sh) | 72 + 144 | Pinned upstream commits/tags, bundled CA certificate copy (`/etc/ssl/certs/ca-certificates.crt` → `romfs:/ssl/cacert.pem`), and SHA-256 RomFS manifest generation. |

---

## Quick Verification Commands for Your Audit

```bash
# 1. Run all host unit tests (ASan/UBSan: crypto, WiFi redaction, downloader, RSA/SHA256, ext4, TLS gate)
ci/unit-tests.sh

# 2. Verify no launcher code disables TLS certificate or hostname verification
grep -rn "CURLOPT_SSL_VERIFY" launcher/source/

# 3. Verify Alpine signing public keys match upstream Alpine 3.25 aports
sha256sum alpine/keys/*.rsa.pub
# Expected:
# 10877cce0a935e46ad88cb79e174a2491680508eccda08e92bf04fb9bf37fbc1  alpine/keys/alpine-devel@lists.alpinelinux.org-616a9724.rsa.pub
# 1bb2a846c0ea4ca9d0e7862f970863857fc33c32f5506098c636a62a726a847b  alpine/keys/alpine-devel@lists.alpinelinux.org-524d27bb.rsa.pub

# 4. Run the NAND safety gate on launcher ELF, source, and RSF
scripts/check-safety.sh launcher launcher/linux3ds_launcher.elf launcher/source launcher/assets/cia.rsf

# 5. Inspect built CIA permissions (must show zero NAND write permissions)
ctrtool --contents=/dev/null package/cia/linux3ds-enhanced.cia
```

## Notes Before Storing Personal SSH Keys on Alpine

- Your ext4 rootfs (`/linux/alpine/rootfs.img`) is stored **unencrypted** on the removable FAT32 SD card. Anyone who physically pulls the SD card can mount `rootfs.img` on a PC and read `/root/.ssh/`. Use a dedicated passphrase-protected SSH key (or hardware-backed / scoped deploy key) rather than an unencrypted master key.
- Dropbear SSH disables empty-password logins by default; set a strong `ROOT_PASSWORD` or leave `ROOT_PASSWORD=` empty and rely solely on `/linux/authorized_keys` (public-key auth only).
- After booting Alpine, verify `apk audit --system` and `cat /etc/apk/repositories` (should contain only `/var/lib/linux3ds-repo` and `https://dl-cdn.alpinelinux.org/alpine/v3.25/{main,community}`).
