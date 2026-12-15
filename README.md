# linux3ds-enhanced

Linux running directly on the Nintendo 3DS (no Horizon), on a current kernel
(**Linux 7.3.7**), with working WiFi, a userspace touch keyboard, a light
desktop / web browser mode and a **single-CIA HOME Menu launcher**, and with
the console's NAND locked away from everything that runs.

<p align="center">
  <img src="docs/screenshots/real-n3ds-xfce.jpg" width="420"
       alt="A New 3DS XL running the XFCE desktop: a terminal showing uname -a and NetSurf showing example.com on the top screen, the touch keyboard on the bottom screen">
  <br>
  <em>A real New 3DS XL running v0.4.1 (chainload boot): XFCE with a terminal and NetSurf over WiFi on the top screen, the touch keyboard on the bottom.</em>
</p>

> [!WARNING]
> **Seamless boot (BOOT LINUX in the HOME Menu app) is not working yet** (black top screen, noise on the bottom one).
> Use the chainloader menu instead: hold **START** while powering on and pick `linux3ds_enhanced`.

(Formerly *linux3ds-wifi*. The SD layout is unchanged: everything still lives
in `/linux`; only the Luma payload was renamed to `linux3ds_enhanced.firm`,
and the launcher removes the old `linux3ds_wifi.firm` copy automatically.)

* Research and design notes: [WIFI.md](WIFI.md)
* Distro picker, Alpine `armhf` / ARM11 verification, & RPi OS / Debian notes: [docs/DISTROS.md](docs/DISTROS.md)
* Security & NAND-safety audit reading guide: [docs/AUDIT.md](docs/AUDIT.md)
* Hardware test guide (also shipped in both release zips): [docs/HW_TEST.md](docs/HW_TEST.md)
* Synthetic AGB_FIRM firmlaunch wrapper notes: [agb_wrapper/README.md](agb_wrapper/README.md)
* Launcher screenshots (`azahar_*.png` captured in Azahar; `menu_*.png` full 400×480 dual-screen renders from `ui_menu.c`): [docs/screenshots/](docs/screenshots/)
* Later phases: [ROADMAP.md](ROADMAP.md)
* CI and how release zips are built and verified: [docs/CI.md](docs/CI.md)

## Boot modes & Distros

In the launcher's first-run setup (and anytime via *Boot → Linux Distro* or
*Tools → Distro Picker*), you can pick:

* **Minimal (Buildroot, default, offline):** built-in initramfs + squashfs,
  works with zero internet access.
* **Alpine Linux (`armhf`, ~8 MB HTTPS download):** real writable 1024 MiB ext4
  rootfs image (`/linux/alpine/rootfs.img`, loop-mounted, never repartitions
  the SD card), `apk` package manager, OpenRC services, and our bundled signed
  local 3DS APK repo (`linux3ds-kernel-modules`, `linux3ds-base`,
  `linux3ds-osk`, `linux3ds-desktop`) so `apk upgrade` never clobbers 3DS
  support. Boots to a normal shell login; install an optional desktop anytime
  over Linux WiFi with `l3ds-desktop icewm` or `l3ds-desktop xfce` (New 3DS),
  check with `l3ds-desktop status`, or return to shell-only with
  `l3ds-desktop remove`. Clock syncs from Horizon's read-only User Time Offset
  (`/linux/clock.txt`, never writing to the raw MCU RTC) and over NTP once WiFi
  connects; Linux keeps UTC internally (change display timezone via launcher
  *Boot → Timezone*, `TIMEZONE=` in `config.txt`, or `l3ds-clock tz <TZ>`).
  See [docs/DISTROS.md](docs/DISTROS.md) and [docs/AUDIT.md](docs/AUDIT.md).

Boot modes (Minimal and Alpine):

* **Console** (default): Linux text console on the top screen, userspace
  touch keyboard (`ctr-osk`) on the bottom screen.
* **Browser**: NetSurf (framebuffer frontend, unpatched) on the top screen
  via our own libnsfb fbdev/evdev surface (`tools/nsfb-linux`, plain
  keyboard + mouse input). Shipped as `/linux/desktop.sqfs`, overlaid on
  `/usr` only in this mode.
* **Desktop (XFCE)** and **Desktop (IceWM)** (New 3DS only): Xfce 4.20 or
  IceWM 4.1 on Xvfb at the true 400x240 aspect, shown on the top screen by
  `tools/ctr-xbridge` (XDAMAGE copy, rotation, 2x pixels for the 800x240
  wide mode, keyboards and mice via XTEST). Shipped as `/linux/xfce.sqfs`,
  mounted on top of `desktop.sqfs` only in this mode. Old 3DS falls back to
  the browser.

Input in Browser and Desktop mode is the same and generic: the **circle pad
is a mouse** (`ctr-mouse`, a uinput mouse: A = left click, B = right click,
X/Y = wheel, L + circle pad = scroll), the **bottom screen is the keyboard**
(`ctr-osk`), and its optional **trackpad** (Pad key or SELECT) is a second
mouse. A short press of **POWER** shuts down cleanly (`ctr-powerd`; on the
desktops it opens a Power dialog); holding POWER still forces power off.

**Seamless boot status (v0.4.2):** not working yet, so the launcher's BOOT
LINUX button says *not working, use START+POWER* and only does a test run that
records a trace. The v0.4.1 hardware trace showed three separate problems:
core 1 never started (fixed: the loader's diagnostics block overwrote
Horizon's core-1 park code), the WiFi chip was powered off by Horizon (fixed:
re-powered on seamless boots), and dark screens (still open: v0.4.2 uses
open_agb_firm's exact LCD power-up order and records read-backs of every step).
Use `START+POWER` → `linux3ds_enhanced`. See [docs/HW_TEST.md](docs/HW_TEST.md).

**Notification LED:** a kernel panic makes it blink red fast, an oops blinks
orange slowly, on every boot mode (table in [docs/HW_TEST.md](docs/HW_TEST.md)).

## What this is built from

| part | source | our changes |
|---|---|---|
| kernel | Linux **v7.3.7** + the 81 3DS/WiFi commits of [Peugeot205GTI/linux-3DS](https://github.com/Peugeot205GTI/linux-3DS) (7.2-based, AR6014 WiFi by techflashYT), cherry-picked without conflicts | `patches/linux/`: NAND guard, NVRAM disabled, O= build fix, per-controller SDIO tracing, seamless-boot trace/watcher, panic/oops LED |
| loader | [Peugeot205GTI/firm_linux_loader](https://github.com/Peugeot205GTI/firm_linux_loader) | read-only FatFs, NAND sector I/O removed |
| ARM9 side | [Peugeot205GTI/arm9linuxfw](https://github.com/Peugeot205GTI/arm9linuxfw) | deny-by-default register access (was: any register writable) |
| userland | buildroot 2026.11, `rootfs/br2-external` | initramfs with `iw`, `wpa_supplicant`, `udhcpc`, `dropbear`, auto SD-logged WiFi test, static IP/DNS/MTU/proxy profile support, temp `/luma/agb.firm` auto-cleanup, `home` (reboot to HOME) / `bye` helpers, `ctr-osk` keyboard/trackpad, `ctr-mouse` (circle pad mouse), `ctr-powerd` (power button) |
| firmware | the user's own NWM module (GodMode9 script, or the launcher's read-only auto-dump, which is still unconfirmed on hardware) | `tools/ar6014-fwextract` (on-device RAM extraction) + matching validator in `launcher/source/nwm_fw.c` |
| CIA launcher | `launcher/` (libctru, Title ID `000400000F4C3300`) + `agb_wrapper/` (adapted from [Igor-Domin/open_agb_firm](https://github.com/Igor-Domin/open_agb_firm)) | first-run RomFS→SD installer, read-only NWM dump, read-only 3DS CFG WiFi slot auto-import (Open/WEP/WPA/WPA2, priorities, static IP/DNS/MTU/proxy), touch+button settings UI & redacted log viewer, seamless Luma3DS firmlaunch (v13.3.3 / v13.4 / v13.5) |

## Build

Debian 12 host. Needs `gcc-arm-linux-gnueabi gcc-arm-none-eabi
libnewlib-arm-none-eabi device-tree-compiler bc bison flex libssl-dev
libelf-dev cpio rsync zip`. CIA build also needs devkitPro/devkitARM + libctru
(`/opt/devkitpro`), Project_CTR `makerom`, and `bannertool`. Tests also need
`qemu-system-arm mtools` (and optional Azahar flatpak for emulator UI checks).

```
scripts/fetch-sources.sh      # sources into ~/linux3ds-src (pinned + patches/)
scripts/build-kernel.sh       # zImage, DTBs, modules  -> ~/linux3ds-build
scripts/build-rootfs.sh       # initramfs (buildroot)
scripts/build-boot.sh         # Luma payload + arm9linuxfw
scripts/make-package.sh       # package/linux3ds-enhanced-sd.zip  (manual fallback)
scripts/build-launcher.sh     # package/linux3ds-enhanced-cia.zip (seamless CIA)
```

Release zips are built by GitHub Actions from the same scripts (Debian 12 and
devkitARM containers, pinned sources); see [docs/CI.md](docs/CI.md). Host unit
tests: `ci/unit-tests.sh`.

Every step runs `scripts/check-safety.sh`, which **fails the build** if
anything could reach the eMMC (NAND) or NVRAM flash — including launcher ELF
symbol checks, source scans, and `cia.rsf` ExHeader permission checks (`0x1085`,
zero NAND write permissions). See [WIFI.md](WIFI.md) section 6.

## Tests

```
python3 -m unittest discover -s agb_wrapper -v
make -C launcher/tests test
make -C tools/ctr-osk test            # keyboard, trackpad, circle pad mouse
tools/nsfb-linux/run-host-test.sh <netsurf-all-3.10 source dir>
test/qemu/run-browser-test.sh
tools/ctr-xbridge/run-host-test.sh
test/qemu/run-desktop-test.sh xfce     # and: icewm
python3 tools/ar6014-fwextract/test_fwextract.py <host-built extractor> [extract_wifi.py]
test/qemu/build-qemu-kernel.sh && test/qemu/build-hostapd.sh
test/qemu/run-test.sh
test/qemu/run-alpine-test.sh
python3 test/test_apk_and_ext4.py -v
```

* `agb_wrapper/test_wrapper.py`: validates the synthetic `agb_o3ds.firm` and
  `agb_n3ds.firm` wrappers against Luma3DS v13.3.3, v13.4, and v13.5 across all
  `SHOWGBABOOT` × `PATCHUNITINFO` combinations, trampoline disassembly, and
  tampering rejection.
* `launcher/tests/test_core.c`: ASan/UBSan host unit tests for SHA-256/SHA-1,
  PBKDF2-HMAC-SHA1, CRC-16/ARC, 3dbrew `0xC00` CFG WiFi slot parsing (Open, WEP,
  WPA/WPA2, WPS secondary struct, escaping, non-ASCII hex SSID, priority, static
  IP/DNS/MTU, proxy), secret redaction, Luma version/config checks, atomic
  `agb.firm` backup/rollback/recovery, real DTB `/chosen/bootargs` patching,
  NWM NCCH build+validation, versioned SD install, INI roundtrip, and uninstall.
* `launcher/tests/make_fake_sdmc.py`: populates synthetic CFG slot blocks, fake
  logs, and optional synthetic `nwm.app` to run the real CIA in Azahar.
* `test_fwextract.py`: synthetic NCCH files (both NWM pool layouts, plain and
  LZ `.code`, malformed inputs).
* `run-desktop-test.sh`: boots the real initramfs + both squashfs images on
  QEMU (256 MB like a New 3DS) with UI_MODE=xfce or icewm, opens a terminal,
  Thunar and NetSurf, and records startup time, RAM and 400x240 screenshots.
* `run-test.sh`: boots the real initramfs on QEMU `realview-eb-mpcore` three
  times (including `mac80211_hwsim` fake WPA2 AP, redaction, DHCP, ping, SSH).
* `run-alpine-test.sh`: verifies official Alpine 3.25 `armhf` RSA signatures
  and deps, builds our signed local 3DS APK repo, and boots QEMU ARM11 MPCore
  twice (first-boot ext4 provisioning + OpenRC + login notice + `l3ds-clock`
  Horizon `-3600s` offset/timezone/NTP + `l3ds-desktop` checks/install/remove +
  safe offline `l3ds-alpine-grow` + `apk upgrade --simulate`
  + persistence across grow & reboot).

What cannot be tested without real hardware: the 3DS SD/SDIO controllers,
AR6014 bring-up on 7.3.7, retail Process9 NWM read-only permissions, and the
Luma3DS `PMAPP_LaunchFIRMSetParams(0x00000202)` firmlaunch transition itself.
See [docs/HW_TEST.md](docs/HW_TEST.md).

## Licence and credits

GPL-2.0 (see `LICENSE`), the same as the Linux kernel these patches apply to. Everything here was written by AI (Claude and Gemini agents) for [AeEn123](https://github.com/AeEn123) and tested on his New 3DS XL. It builds on [Peugeot205GTI/linux-3DS](https://github.com/Peugeot205GTI/linux-3DS), the linux-3ds project and Luma3DS / open_agb_firm. No Nintendo firmware is included: the WiFi firmware is dumped read-only from your own console at runtime.

The CIA's HOME Menu banner is a swaying 3D Tux made from the official Tux logo: originally drawn by Larry Ewing (lewing@isc.tamu.edu) with The GIMP, re-illustrated in vector by Garrett LeSage and refined by IFo Hancroft ([garrett/Tux](https://github.com/garrett/Tux), CC0). See [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and [launcher/banner/README.md](launcher/banner/README.md).
