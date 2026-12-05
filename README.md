# linux3ds-wifi

WiFi for Linux running directly on the Nintendo 3DS (no Horizon), on a
current kernel (**Linux 7.3.7**), with the console's NAND locked away from
everything that runs.

* Research and design notes: [WIFI.md](WIFI.md)
* Hardware test guide (also shipped on the SD card): [docs/HW_TEST.md](docs/HW_TEST.md)
* Later phases: [ROADMAP.md](ROADMAP.md)

## What this is built from

| part | source | our changes |
|---|---|---|
| kernel | Linux **v7.3.7** + the 81 3DS/WiFi commits of [Peugeot205GTI/linux-3DS](https://github.com/Peugeot205GTI/linux-3DS) (7.2-based, AR6014 WiFi by techflashYT), cherry-picked without conflicts | `patches/linux/`: NAND guard, NVRAM disabled, O= build fix, per-controller SDIO tracing |
| loader | [Peugeot205GTI/firm_linux_loader](https://github.com/Peugeot205GTI/firm_linux_loader) | read-only FatFs, NAND sector I/O removed |
| ARM9 side | [Peugeot205GTI/arm9linuxfw](https://github.com/Peugeot205GTI/arm9linuxfw) | deny-by-default register access (was: any register writable) |
| userland | buildroot 2026.11, `rootfs/br2-external` | initramfs with iw, wpa_supplicant, udhcpc, dropbear and an automatic, SD-logged WiFi test |
| firmware | the user's own NWM module (GodMode9 dump) | `tools/ar6014-fwextract`, run on the 3DS at boot, output kept in RAM |

## Build

Debian 12 host. Needs `gcc-arm-linux-gnueabi gcc-arm-none-eabi
libnewlib-arm-none-eabi device-tree-compiler bc bison flex libssl-dev
libelf-dev cpio rsync zip`. Tests also need `qemu-system-arm mtools`.

```
scripts/fetch-sources.sh      # sources into ~/linux3ds-src (pinned + patches/)
scripts/build-kernel.sh       # zImage, DTBs, modules  -> ~/linux3ds-build
scripts/build-rootfs.sh       # initramfs (buildroot)
scripts/build-boot.sh         # Luma payload + arm9linuxfw
scripts/make-package.sh       # package/linux3ds-wifi-sd.zip
```

Every step runs `scripts/check-safety.sh`, which **fails the build** if
anything could reach the eMMC (NAND) or the NVRAM flash. See WIFI.md section 6.

## Tests

```
python3 tools/ar6014-fwextract/test_fwextract.py <host-built extractor> [extract_wifi.py]
test/qemu/build-qemu-kernel.sh && test/qemu/build-hostapd.sh
test/qemu/run-test.sh
```

* `test_fwextract.py`: synthetic NCCH files (both NWM pool layouts,
  plain and LZ `.code`, malformed inputs). Output is byte-identical to
  3dslinux.org's `extract_wifi.py`.
* `run-test.sh`: boots the real initramfs on QEMU's ARM11 MPCore machine
  (realview-eb-mpcore) three times with an SD card image. Boots 1-2 check
  SD logging, config parsing, on-device extraction and the no-WiFi-hardware
  path. Boot 3 uses mac80211_hwsim with a fake WPA2 AP in its own network
  namespace and checks scan, log redaction, association, DHCP, ping and ssh.

What these tests can't cover (no emulator models it): the 3DS SD/SDIO
controllers, the AR6014 itself, and the 3DS machine code on 7.3.7. That needs
real hardware: [docs/HW_TEST.md](docs/HW_TEST.md).
