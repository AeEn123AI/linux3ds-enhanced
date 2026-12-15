# Distros on Nintendo 3DS (`linux3ds-enhanced`)

This document records the architecture verification for **Alpine Linux `armhf`** on the Nintendo 3DS's ARM11 MPCore CPU, how the loop-mounted ext4 rootfs and local `.apk` repository work, and why **Raspberry Pi OS 32-bit** and **Debian `armel`** were researched and deliberately *not* added to the launcher.

---

## 1. Nintendo 3DS CPU & Hardware Baseline

| Console | CPU | Architecture / ISA | FPU | RAM | Storage |
|---|---|---|---|---|---|
| Old 3DS / Old 3DS XL / 2DS | Dual-core ARM11 MPCore @ 268 MHz | **ARMv6K** (ARM + Thumb-1, `LDREX`/`STREX`, `TPIDRURO`; **no** Thumb-2, **no** NEON, **no** TrustZone `SMC`) | **VFPv2** (hard-float capable) | 128 MB | FAT32 SD card (4 GiB max file size) |
| New 3DS / New 3DS XL / New 2DS XL | Quad-core ARM11 MPCore @ 804 MHz | **ARMv6K** (same ISA as Old 3DS; no Thumb-2, no NEON) | **VFPv2** | 256 MB | FAT32 microSD card (4 GiB max file size) |

Key constraints any userland distro must satisfy:
1. **Strict ARMv6 + VFPv2 hard-float (or soft-float) codegen:** zero ARMv7-A instructions (`movw`/`movt`, `dmb ish`, Thumb-2 32-bit encodings, VFPv3-D16/D32, NEON).
2. **Low RAM overhead:** must boot and run cleanly in 128 MB (Old 3DS console) and 256 MB (New 3DS desktop with Xvfb + `ctr-xbridge`).
3. **Our kernel stays ours:** Nintendo 3DS has no mainline upstream distro kernel (`Linux 7.3.7` + 3DS/AR6014/NAND-guard patches stay in `/linux/zImage` + DTBs; the distro provides userland only).
4. **No SD repartitioning, zero NAND writes:** rootfs lives in a partition-free ext4 image file (`/linux/alpine/rootfs.img`) loop-mounted from the existing FAT32 SD card.

---

## 2. Alpine Linux `armhf` Verification (VERIFIED COMPATIBLE)

### Upstream toolchain configuration

Verified directly from Alpine Linux `aports` (`3.25-stable`, `main/gcc/APKBUILD`, line 295):

```sh
armv6-*-*-*eabihf) _arch_configure="--with-arch=armv6kz --with-tune=arm1176jzf-s --with-fpu=vfpv2 --with-float=hard --with-abi=aapcs-linux";;
```

Compare with Alpine's `armv7` port (line 296):

```sh
armv7-*-*-*eabihf) _arch_configure="--with-arch=armv7-a --with-tune=generic-armv7-a --with-fpu=vfpv3-d16 --with-float=hard --with-abi=aapcs-linux --with-mode=thumb";;
```

Key findings:
- **`-march=armv6kz` vs 3DS ARMv6K:** The `Z` suffix enables the TrustZone Security Extensions (only the privileged `SMC` instruction). GCC never emits `SMC` for userspace code; the userspace instruction set of `armv6kz` is identical to `armv6k` (ARM11 MPCore).
- **ARM mode (not Thumb-2):** Unlike `armv7`, Alpine `armhf` does **not** pass `--with-mode=thumb`. Binaries use standard 32-bit ARM instructions (with Thumb-1 interworking only).
- **VFPv2 hard-float (`-mfpu=vfpv2 -mfloat-abi=hard`):** Matches the 3DS ARM11 MPCore's VFPv2 unit and matches our existing Buildroot `armv6-eabihf-musl` toolchain (`BR2_arm11mpcore=y`, `BR2_ARM_EABIHF=y`, `BR2_ARM_FPU_VFPV2=y`).

### ELF binary inspection (`readelf -h -A`)

Inspected directly on official Alpine **v3.25.0 `armhf`** binaries downloaded from `https://dl-cdn.alpinelinux.org/alpine/v3.25/` (`alpine-minirootfs-3.25.0-armhf.tar.gz`, `iw-6.17-r0.apk`, `wpa_supplicant-2.12.2-r0.apk`, `xvfb-21.1.26-r0.apk`, `icewm-4.1.0-r0.apk`, `xfwm4-4.20.0-r1.apk`):

```text
Flags:                   0x5000400, Version5 EABI, hard-float ABI
Tag_CPU_name:            "6KZ"
Tag_CPU_arch:            v6KZ
Tag_ARM_ISA_use:         Yes
Tag_THUMB_ISA_use:       Thumb-1
Tag_FP_arch:             VFPv2
Tag_ABI_VFP_args:        VFP registers
Tag_CPU_unaligned_access: v6
```

- **Note on `ld-musl-armhf.so.1`:** `readelf -A` reports `Tag_THUMB_ISA_use: Thumb-2` on `ld-musl-armhf.so.1` because musl's `src/thread/arm/atomics.s` uses `.arch armv7-a` to assemble runtime-dispatched `__a_cas_v7` / `__a_barrier_v7` helpers alongside `__a_cas_v6`. At runtime musl inspects `AT_HWCAP` and on ARMv6K selects the ARMv6 `ldrex`/`strex` + CP15 barrier path (`__a_cas_v6`); the ARMv7 instructions are never executed on ARM11.
- **Caveat for third-party community packages:** Almost all C/C++ packages in Alpine `main` (6,061 pkgs) and `community` (19,004 pkgs) respect GCC defaults, including `openrc`, `wpa_supplicant`, `iw`, `dropbear`, `openssh`, `xvfb`, `icewm`, `xfwm4`, `xfce4-panel`, `xfdesktop`, `thunar`, `xterm`, `netsurf`, `python3`, `git`, `vim`. Occasional upstream JIT/Rust/assembly packages in `community` can assume ARMv7; stick to standard `main`/desktop packages or check `readelf -A` if a newly installed binary hits `SIGILL`.

### Measured Alpine 3.25 `armhf` sizes, launcher vs in-Alpine desktop install & QEMU verification

Downloading large desktop packages through Horizon's WiFi stack in the CIA launcher is slow, while AR6014 WiFi inside Linux works cleanly and natively. Therefore:

- **The CIA launcher Distro Picker offers only two options:**
  1. **Minimal (Buildroot)** — default, 100% offline, identical to v0.4.2.
  2. **Alpine Linux** — downloads only the base `armhf` minirootfs + 26 core packages (~7.6 MB over HTTPS) plus our bundled local signed 3DS APK repo, creates a partition-free **1024 MiB** ext4 image (`/linux/alpine/rootfs.img`), and boots to a normal shell login.
- **Optional desktop environments (IceWM or XFCE) install later from inside Alpine** using `l3ds-desktop icewm` or `l3ds-desktop xfce` over Linux WiFi via Alpine's own `apk` (with RSA-4096 signature checks enabled; never `--allow-untrusted`). While no desktop is installed, interactive `ash` logins print a short hint via `/etc/profile.d/l3ds-desktop-hint.sh`:
  `Want a desktop? Run: l3ds-desktop xfce   (or: l3ds-desktop icewm)`

Measured against live Alpine `v3.25` `armhf` (`main` + `community` `APKINDEX.tar.gz`, including `install_if` triggers, Dec 2026) and verified end-to-end on QEMU `realview-eb-mpcore` (ARM11 MPCore, ARMv6K + VFPv2, 256 MB RAM) via `test/qemu/run-alpine-test.sh` (30/30 checks passing across 2 boots: RSA-verified `apk add --no-network`, loop-mounted ext4 `switch_root`, ash login notice, `l3ds-clock` Horizon `-3600s` offset + timezone + `ntpd` + `hwclock` disabled, `l3ds-desktop` RAM/space/WiFi checks, safe offline `l3ds-desktop grow` via `l3ds-alpine-grow`, RSA-verified desktop install & OpenRC enablement, idempotent re-run, `l3ds-desktop remove`, persistence across grow+reboot, and `apk upgrade --no-network --simulate` keeping all `linux3ds-*` packages intact):

| Component / Option | Where installed | Packages | Download size | Installed size in ext4 | Default ext4 image / free space needed | RAM | 3DS Support |
|---|---|---:|---:|---:|---|---|---|
| **Minimal (Buildroot)** | Launcher (bundled) | bundled | 0 MB (offline) | ~35 MB on SD | N/A (initramfs + sqfs) | 128 MB+ (Desktop: N3DS 256 MB) | Old & New 3DS |
| **Alpine Linux** (base shell) | Launcher (HTTPS) | 26 pkgs + 3 local 3DS `.apk`s | ~7.6 MB (~3.3 MB minirootfs + 3.74 MB `.apk`s + 0.5 MB index) | ~17 MB (43 pkgs total) | **1024 MB** ext4 (~943 MB free) | 128 MB+ (**6 MB used / 229 MB avail** idle in QEMU ARM11) | Old & New 3DS |
| **`l3ds-desktop icewm`** | Inside Alpine (`apk`) | 157 pkgs + `linux3ds-desktop` | ~118 MB (incl. `xvfb` → `mesa` → `llvm23-libs`) | ~312 MB (beyond base) | >= 370 MB free in `/` | 256 MB rec. (New 3DS; `--force` for O3DS) | New 3DS rec. |
| **`l3ds-desktop xfce`** | Inside Alpine (`apk`) | 157 pkgs + `linux3ds-desktop` | ~119 MB (incl. `xvfb` + Xfce 4.20 + Adwaita + `mesa`/`llvm23-libs`) | ~331 MB (beyond base) | >= 390 MB free in `/` | 256 MB (New 3DS / New 2DS only) | New 3DS / New 2DS only |

*Why are Alpine IceWM/XFCE ~118–119 MB downloads while Minimal's `xfce.sqfs` is ~24 MB?* In upstream Alpine 3.25, `xvfb` depends on `mesa-egl` → `mesa` → `llvm23-libs` (60.6 MB compressed / 171 MB installed). Keeping upstream Alpine's unmodified signed packages means `apk upgrade` works cleanly with zero custom forks; installing them from inside Alpine via `l3ds-desktop` uses native Linux WiFi + `apk` in 3 resumable virtual stages (`.l3ds-desktop-x11`, `.l3ds-desktop-apps`, `.l3ds-desktop-wm`), so a dropped WiFi connection can simply be resumed by re-running `l3ds-desktop icewm` / `l3ds-desktop xfce`.

### Managing the Alpine desktop & growing `rootfs.img`

- `l3ds-desktop icewm` / `l3ds-desktop xfce` — verifies RAM (New 3DS 256 MB check), free space & inodes in `/`, and WiFi connectivity (with clear `wifi status` / `wifi up` instructions if offline), shows sizes, runs `apk update && apk add` with RSA signatures enabled, installs `linux3ds-desktop` (`ctr-xbridge`, `l3ds-power-dialog`, `/usr/bin/desktop`, 400×240 configs), writes `/etc/linux3ds-desktop`, enables OpenRC `dbus` and `l3ds-ui`, and hides the login notice.
- `l3ds-desktop status` — prints the configured boot desktop, installed components, OpenRC service state, console RAM, rootfs free space/inodes, and SD image size.
- `l3ds-desktop remove` — disables `l3ds-ui`, removes desktop virtual packages and `/etc/linux3ds-desktop` (preserving user-installed packages and `linux3ds-base`/`linux3ds-osk`/`linux3ds-kernel-modules`), and restores the shell login notice.
- `l3ds-desktop grow <MB>` — if an older or smaller ext4 image (e.g. 512 MiB) lacks space for a desktop, schedules a safe offline resize (up to 3584 MiB, safely under FAT32's 4 GiB limit) via `/mnt/sd/linux/alpine/grow.conf`. On the next boot, before loop-mounting, initramfs runs `l3ds-alpine-grow`: `e2fsck -f -p` → append zeros strictly to `/linux/alpine/rootfs.img` → `resize2fs` → `e2fsck -f -p`. Nothing outside the image file is touched and nothing is repartitioned.

### How our 3DS bits survive `apk upgrade`

All 3DS-specific userland components are packaged as genuine, RSA-signed APKv2 packages in a bundled local repository (`/var/lib/linux3ds-repo/armhf/`) with its own public signing key installed at `/etc/apk/keys/linux3ds@local.rsa.pub` and listed first in `/etc/apk/repositories`:

- `linux3ds-kernel-modules` — our Linux 7.3.7 kernel modules (`/lib/modules/<krel>/`)
- `linux3ds-base` — `common.sh`, `redact`, `udhcpc.script`, `ar6014-fwextract`, `wifi`, `wifi-test`, `l3ds-clock`, `power-button`, `bye`, `home`, `l3ds-desktop`, `/etc/profile.d/l3ds-desktop-hint.sh`, `/etc/profile.d/l3ds-tz.sh`, and OpenRC services (`l3ds-sd`, `l3ds-osk`, `l3ds-powerd`, `l3ds-wifi`, `l3ds-ssh`, `l3ds-ui`)
- `linux3ds-osk` — `ctr-osk`, `ctr-mouse`, `ctr-powerd`
- `linux3ds-desktop` — `ctr-xbridge`, `l3ds-power-dialog`, `/usr/bin/desktop`, `/usr/bin/browser-x`, 400×240 Xfce/IceWM defaults, and compact L3DS GTK3 theme

Zero files overlap with upstream Alpine packages (even our udhcpc script lives at `/usr/lib/linux3ds/udhcpc.script` to avoid clobbering BusyBox's `/usr/share/udhcpc/default.script`), so `apk update && apk upgrade` never clobbers or removes any 3DS daemon, service, or kernel module.

### Clock, Horizon RTC offset, NTP & Timezone (`l3ds-clock`)

- **Why the clock could be 1 hour off on real hardware:** Linux's `3dsmcu-rtc` driver reads the raw 3DS MCU RTC registers (`0x30..0x36`). Horizon OS never rewrites those raw hardware registers when you change the clock in System Settings (for example, UK BST ↔ GMT); instead Horizon stores a signed 64-bit millisecond **User Time Offset** (`displayed - raw_rtc`) in NAND config block `0x00030001`.
- **How `linux3ds-enhanced` fixes it (strictly read-only on NAND/RTC):**
  1. The CIA launcher reads `osGetTime()` and CFG block `0x00030001` strictly **read-only** (`cfg:u` `CFGU_GetConfigInfoBlk2`) and saves `/linux/clock.txt` (`HORIZON_EPOCH`, `RTC_OFFSET_SEC`, `RTC_OFFSET_VALID`).
  2. Early in boot (`l3ds-sd` on Alpine, `S05sd` on Minimal), `/usr/sbin/l3ds-clock boot` applies `RTC_OFFSET_SEC` (and `HORIZON_EPOCH` floor if the raw RTC lost power) to Linux's **kernel system clock only** — never writing back to `/dev/rtc0` (`hwclock -w` is never called and OpenRC `hwclock` stays disabled so Horizon OS and 3DS games' anti-time-travel checks stay untouched).
  3. Once WiFi connects (`wifi up` / `wifi-test`), `l3ds-clock ntp --bg` syncs with NTP via BusyBox `ntpd` (`pool.ntp.org`, `time.cloudflare.com`; controllable via `NTP_ENABLE=1|0` and `NTP_SERVERS` in `config.txt`).
- **Timezone (UTC default):** Linux keeps **UTC** internally. Change the display timezone via *Boot → Timezone* in the launcher (`X` for custom), by editing `TIMEZONE=` in `/linux/config.txt`, or inside Linux with `l3ds-clock tz <TZ>` (e.g. `l3ds-clock tz uk`, `l3ds-clock tz list`, `l3ds-clock tz reset`). Built-in aliases map to POSIX TZ strings (e.g. `GMT0BST,M3.5.0/1,M10.5.0`) that work natively in musl with zero extra packages, or to IANA names when `tzdata` is installed on Alpine (`apk add tzdata`).

---

## 3. Research Only: Raspberry Pi OS 32-bit & Debian `armel` (Not Added)

We evaluated both distributions against the 3DS's ARMv6K + 128/256 MB RAM + FAT32 SD constraints and chose **not** to add them to the launcher:

### Debian `armel` (32-bit soft-float ARM EABI)

1. **Architecture deprecated and dropped upstream:**
   - **Debian 13 ("Trixie")** demoted `armel` to upgrade-only final-release status with **no official Debian installer** and kernel support narrowed solely to Raspberry Pi 1/Zero.
   - **Debian 14 ("Forky") / unstable** **dropped `armel` completely**. Building a new distro option around an architecture at end-of-life with no future security updates is a dead end.
2. **Soft-float ABI penalty:** `armel` compiles for ARMv5TE soft-float (`-mfloat-abi=soft`), leaving the 3DS's VFPv2 FPU unused for floating-point math and graphics (GTK/Cairo/Xft/NetSurf).
3. **RAM & disk overhead:** glibc + systemd + apt metadata + dpkg database require ~600 MB–1.5 GB disk and significantly more RAM (~45–70 MB idle before X11) than musl + OpenRC + apk (~15 MB idle), squeezing 128 MB Old 3DS and 256 MB New 3DS hard.

### Raspberry Pi OS 32-bit (`armhf` / Raspbian)

1. **ISA compatibility:** Unlike upstream Debian `armhf` (which requires ARMv7-A + VFPv3-D16 and **crashes immediately with `SIGILL`** on ARM11), Raspbian/Raspberry Pi OS 32-bit *does* recompile Debian packages for ARMv6 + VFPv2 (to support Raspberry Pi 1 / Zero).
2. **Prohibitive download, disk, and RAM footprint for a 3DS:**
   - Even **Raspberry Pi OS Lite (Bookworm/Trixie 32-bit)** ships as a ~450–500 MB `.img.xz` expanding to **~2.0–2.5 GB** (and the Desktop image is ~1.1 GB compressed / ~4.5+ GB uncompressed, which **exceeds FAT32's 4 GiB single-file limit** for a loop-mounted image!).
   - Downloading 450 MB–1.1 GB over the 3DS's Horizon WiFi (~1 MB/s) would take 10–25 minutes and require ~3+ GB of temporary + unpacked SD space, and decompressing a multi-GB `.img.xz` on a 268/804 MHz ARM11 inside initramfs is impractical.
3. **Heavy systemd/NetworkManager runtime & Raspberry Pi assumptions:**
   - Bookworm/Trixie 32-bit Lite uses `systemd`, `systemd-journald`, `NetworkManager`/`netplan`, `dbus`, `apt`, and RPi-specific init hooks (`raspi-config`, `rpi-eeprom`, VC4/KMS expectations, `/boot/firmware` partition layout). Even on a 512 MB single-core 1 GHz Raspberry Pi Zero, boot times regularly exceed 2 minutes and desktop sessions (Pixel/Wayfire/Labwc) are officially discouraged on ARMv6. On a 128/256 MB 3DS with no GPU driver, systemd + glibc + apt leaves very little headroom compared to Alpine's musl + OpenRC (~15 MB idle RAM, ~7 MB base download, native `apk` repos).
4. **No lightweight official minirootfs + signed package bootstrap:** Unlike Alpine's 3.3 MB official `minirootfs.tar.gz` + RSA-signed `APKINDEX.tar.gz`, bootstrapping a minimal Raspbian userland on-device would require either shipping our own custom prebuilt image (breaking direct-from-upstream trust) or running `debootstrap` (Perl + dpkg + gpgv) inside the 3DS initramfs.

**Conclusion:** Alpine Linux `armhf` is the only actively maintained, security-supported, ARMv6+VFPv2 hard-float distribution that downloads directly from official upstream mirrors in a few megabytes, fits comfortably in 128/256 MB RAM, boots quickly with OpenRC, and verifies every package cryptographically on-device.
