# WiFi for Linux on the Nintendo 3DS: research notes (Phase 0)

Status as of 2026-12-05. Sources are linked inline. "Verified" means I read
the code or document myself. Anything unverified is marked as such.

## TL;DR

* The "Linux on 3DS" project has moved on a lot since xerpi's
  `linux_3ds`. The **current, most active tree is
  [Peugeot205GTI/linux-3DS](https://github.com/Peugeot205GTI/linux-3DS)**
  (the [3dslinux.org](http://3dslinux.org/) project). It's on **Linux 7.2**
  and **already has AR6014 WiFi** (ath6kl patches by techflashYT, Aug 2026).
  It also boots on New 3DS (SMP and clock fixes from Sep/Oct 2026).
* So the job changed from "write a driver" to: **forward-port to the current
  stable kernel (done: v7.3.7), lock NAND down, make it testable on Alfie's
  New 3DS XL with good logs, and do the firmware extraction on the device.**
* The WiFi chip is an **Atheros AR6014** (DWM-W028 module) on the 3DS's
  dedicated WiFi SDIO controller at **0x10122000**. Its firmware is embedded
  in the **NWM system module's `.code`** and has to come from the user's own
  console. That's handled here by a GodMode9 script plus an on-device
  extractor.
* No emulator can test the WiFi path end to end. See "Testing" below.

## 1. State of the Linux 3DS project

| tree | kernel | notes |
|---|---|---|
| [xerpi/linux_3ds](https://github.com/xerpi/linux_3ds) | 4.x era | original proof of concept, dead |
| [linux-3ds/linux](https://github.com/linux-3ds/linux) (org) | 5.11-rc1 | Wolfvak's rewrite (2021), last commit May 2024. Had an SDHC driver plus a "not-yet-working ath6kl entry" |
| [niazlv/linux](https://github.com/niazlv/linux) `nintendo3ds-hw` | 5.11-rc1 | Jul 2026, Old 3DS. Legacy AR6002-style staging driver for the AR6014: scans work, no association per its README. Its ARM9 firmware **exposes NAND to Linux** read-write via virtio |
| [Hayao0819/linux-3ds-tree](https://github.com/Hayao0819/linux-3ds-tree) | 7.1 | Jun/Jul 2026, boot console work |
| **[Peugeot205GTI/linux-3DS](https://github.com/Peugeot205GTI/linux-3DS)** | **7.2** | **most active.** Forward-port by techflashYT and Peugeot205GTI (Jun 2026), WiFi (Aug 2026), N3DS fixes (Sep/Oct 2026). Base of this project |

The [3dslinux.org](http://3dslinux.org/) front page (fetched 2026-12-05) lists
"New! Atheros AR6014 WiFi adapter" as working. It says New 3DS boots to a
TTY, and credits Techflash for WiFi. Its install guide extracts the WiFi
firmware with a GodMode9 script plus `extract_wifi.py` on a PC. I couldn't
find a detailed hardware test report for WiFi on **New** 3DS. The NWM page on
[3dbrew](https://www.3dbrew.org/wiki/NWM_Services) notes "Observed on a New
3DS: BMI target version 0x2300006F", which suggests someone got that far on
N3DS (unverified which project).

### Drivers in the 7.2/7.3 tree (verified by reading the code)

`arch/arm/mach-ctr` (machine, SMP bring-up, bottom-LCD helper) and
`drivers/platform/nintendo3ds/`:

* `ctr_sdhc`: TMIO-style SD/SDIO host. It's used for the **SD slot**
  (controller 3 mapped to ARM11 at 0x10100000) and the **WiFi SDIO bus**
  (0x10122000). It has DMA via the CDMA (PL330), and in-band SDIO IRQs on
  their own GIC line (techflash fixes).
* `ctr_i2c`, `ctr_spi`, `ctr_gpio`: buses and GPIO/IRQ controller.
* `mcu/*`: MCU (power-off, regulators for LCD/backlight, LED, RTC, charger,
  accelerometer).
* `tsc/touch.c`: touchscreen, circle pad and the in-kernel on-screen keyboard.
* `ctr_pxi`: virtio-over-PXI bridge to the ARM9. **Disabled** in the DT, and
  made unbuildable here (see Safety).
* Framebuffer: `simple-framebuffer` on VRAM, set up by the loader (top 800x240
  "wide" mode, RGB565).
* WiFi: `drivers/net/wireless/ath/ath6kl` with AR6014 support (+858 lines).

The ARMv6K/ARM11 MPCore support in mainline is fine: `ARCH_MULTI_V6`,
`CPU_V6K`, ARM11MP SCU/GIC/TWD are all still there in 7.3. The realview-eb
ARM11MP machine still builds and boots in QEMU (see `test/qemu`).

## 2. How it boots

1. Luma3DS chainloads a FIRM payload from `/luma/payloads/` (hold START for
   the chainloader menu when there is more than one payload).
2. **firm_linux_loader** (ARM9 + ARM11 FIRM,
   [Peugeot205GTI fork](https://github.com/Peugeot205GTI/firm_linux_loader))
   reads `linux/zImage`, `linux/nintendo3ds_{ctr,ktr}.dtb` (picked by console
   type), `linux/arm9linuxfw.bin` and optionally `linux/initramfs.cpio.gz` into
   FCRAM. It sets up the framebuffers, releases the ARM11 into the kernel, and
   jumps the ARM9 into arm9linuxfw.
3. **arm9linuxfw** ([Peugeot205GTI fork](https://github.com/Peugeot205GTI/arm9linuxfw))
   maps SD/MMC controller 3 to the ARM11 (`CFG9_SDMMCCTL` bit 8), powers the
   WiFi SDIO port (bit 2), turns on `CFG11_WIFICNT` (0x10140180) bit 0, and
   sets the WiFi enable GPIO (0x10147028 bit 0, "needed, else CMDTIMEOUT upon
   CMD5"). Then it sits in a PXI command loop.
4. The kernel boots with the DT. The initramfs location is fixed at
   0x27800000 (max 8 MiB).

## 3. The WiFi hardware

From [3dbrew NWM Services](https://www.3dbrew.org/wiki/NWM_Services) "Wi-Fi
chip and firmware", [3dbrew Hardware](https://www.3dbrew.org/wiki/Hardware),
the [CONFIG9](https://www.3dbrew.org/wiki/CONFIG9_Registers) /
[CONFIG11](https://www.3dbrew.org/wiki/CONFIG11_Registers) /
[GPIO](https://www.3dbrew.org/wiki/GPIO_Registers) /
[ARM11 interrupts](https://www.3dbrew.org/wiki/ARM11_Interrupts) pages, and
[GBATEK](https://problemkaputt.de/gbatek.htm) ("DSi Atheros Wifi",
"3DS Files - Module NWM"):

* **Chip:** Atheros AR6014 (AR6014G-AL1C), DWM-W028 module. It's an SDIO
  part with one I/O function, CIS manufacturer 0x0271, card ID 0x0201. BMI
  target version **0x2300006F**. Same family as the DSi's AR6002/AR6013, with
  an Xtensa CPU and the host interest area at 0x00520000 (GBATEK:
  "AR6014_HOST_INTEREST_ADDRESS = 00520000h ;3DS and New3DS").
* **Bus:** WiFi SDIO controller **0x10122000** (data FIFO 0x10322000), ARM11
  IRQs 0x40/0x41 (controller and DAT1 card IRQ), same TMIO IP as the SD
  controllers. Function 1 block size 128.
* **Power / enable:** `CFG9_SDMMCCTL` bit 2 = WiFi SDIO port power (1=off),
  `CFG11_WIFICNT` bit 0 = WiFi subsystem enable, GPIO 0x10147028 bit 0 =
  chip enable (held in reset while clear). There's also a "WiFi mode select"
  GPIO (CTR vs DS-mode WiFi), left at its default (CTR).
* **Protocol:** standard Atheros BMI (upload), then HTC (mailboxes), then
  WMI, i.e. what ath6kl speaks. There are quirks (3dbrew): a bare u16
  WMI command ID without `info1`, a 2-byte RX prefix, a different
  WMI_ADD_CIPHER_KEY layout, a 45-byte no-MAC variant, auth enum
  WPA2_PSK=5, and connect needs SET_PROBED_SSID + one-channel
  SET_CHANNEL_PARAMS + BSSID-pinned connect. The ath6kl AR6014 patch handles
  these (WMI rework, scan channel by channel, txrx prefix).
* **Firmware:** the chip has only a ROM. NWM uploads, on every boot, a stub
  (reads the calibration EEPROM), a dataset/patch "database" and one of three
  LZ-compressed main images (Type1 internet, Type4 +AP mode, Type5
  MAC-filter/GameID). They live in the NWM `.code`, referenced from an
  ARM11 literal pool starting with 0x00524C00, 0x000003ED.
  GBATEK warns that **Type1 from newer NWM versions seems to hang**, which is
  why the SAFE_MODE NWM (an old, fixed version) is used:
  * Old 3DS: `1:/title/00040130/00002d03/content/0000000v.app`
  * New 3DS: `1:/title/00040130/20002d03/content/0000000v.app`
  * normal NWM (fallback only): `00040130/00002d02`
* **Calibration / MAC:** read by the uploaded stub from the module's own
  EEPROM. Nothing host-side is needed (the board-data step of ath6kl is
  skipped for AR6014). 3dbrew also lists a "Wifi SPI Flash" on the module.
  The console NVRAM (SPI flash on the ARM11 SPI bus) holds the WiFi *slots*
  (saved networks), not calibration. We never bind it.

## 4. Has anyone attempted ath6kl on the 3DS?

Yes, several times. In order:

1. Wolfvak (linux-3ds, 2021): SDHC driver + "not-yet-working ath6kl entry";
   the SDIO ID was later removed.
2. [Octoblimp/Android-Eclair-3DS](https://github.com/Octoblimp/Android-Eclair-3DS):
   bare-metal Android with an ath6kl port, 2.4 GHz WPA/WPA2.
3. [TeamAuroraOS/AuroraOS](https://github.com/TeamAuroraOS/AuroraOS)
   (docs/wifi.md): a bare-metal driver; 3dbrew's NWM section is based on it.
4. niazlv (5.11): legacy staging driver, scanning only.
5. **techflashYT (7.2, Aug 2026)**: AR6014 in mainline-style ath6kl, firmware
   container `ath6k/AR6014/hw1.0/fw-ar6014.bin`. 3dslinux.org reports it
   working. This is what we use.

## 5. Firmware handling in this project

* Never downloaded. Alfie dumps the SAFE_MODE NWM `.app` from his own SysNAND
  with GodMode9 (`sd-template/gm9/scripts/linux3ds_dump_nwm.gm9`, read-only on
  NAND), and GodMode9 decrypts the copy on the SD card.
* At boot, `ar6014-fwextract` (C, in the initramfs) parses the NCCH, the
  ExeFS and the compressed `.code`. It finds the literal pool (both known
  layouts) and writes the `AR6014FW` container to `/lib/firmware` **in RAM
  only**.
* It's tested against synthetic NCCH files with both layouts, compressed and
  plain, plus malformed inputs. The output is byte-identical to 3dslinux.org's
  `extract_wifi.py` on the same inputs (`tools/ar6014-fwextract/test_fwextract.py`).
  It hasn't been run on a real NWM dump (I don't have one, by design).
  (Since v0.4.0 it works on Alfie's GodMode9 dump on hardware.)

### 5a. The launcher's automatic NWM dump (status v0.4.2)

The errors Alfie reported (`nwm: try 0004013020002D03 / hdr=0 exh=E0E046BE /
code=E0C046F9 len=0 / pxiPmInit=D0401834`) come from an **old launcher
build** (its log lines were written by the code before commit `ac0520b`).
Every launcher since then found a valid GodMode9 `nwm.app` and skipped the
dump, so the current multi-tier code (fs:USER single-shot ExeFS read, then
Luma's `Loader` service, `PxiPM`, `fs:LDR`) has **never run on hardware**.

Decoded (Result = level/summary/module/description bit fields):

| Result | meaning | cause |
|---|---|---|
| `E0E046BE` | FS, InvalidArgument, desc 702 (invalid path) | `fs:USER` archive `0x2345678A` has no NCCH-header/ExHeader path (`type=3`) |
| `E0C046F9` | FS, NotSupported, desc 761 (IncorrectExeFSReadSize) | ExeFS reads must be one read of the whole section (the old code read in chunks) |
| `D0401834` | OS, WouldBlock, desc 52 | non-blocking `srv` lookup of a service whose sessions are all taken (`PxiPM` has one, held by Luma's `loader`) |

**Giving our CIA more FS/service access in the RSF does not help:** the
`fs:USER` view of `0x2345678A` is documented on 3dbrew as allowing RomFS,
the HOME Menu data (icon/banner/logo) and seed checks, whatever the access
bits; the ExHeader and `.code` reads are `fs:LDR`/FSPXI-only (so the
fs:USER `.code` tier is expected to fail too, it stays as a cheap first try). Luma's `sm` doesn't check service ACLs anyway, so the
RSF list was never the limit; the session limits are. That's why the launcher
uses Luma's own `Loader` service (2 sessions, `pm` holds one) and, guarded
by a Luma k11 extension check, its session-steal SVC. NAND stays read-only on
every path (`FS_OPEN_READ`, `scripts/check-safety.sh` checks the ExHeader
has no NAND write access).

v0.4.2 test: *Tools → Dump NWM Firmware* re-dumps into
`/linux/nwm-launcher.app` when a valid `nwm.app` exists and compares the
sha256 of the four firmware blobs (`fw=`) and of the decompressed `.code`
with the GodMode9 file. The GodMode9 script stays the documented fallback.

**Plan B if the launcher route fails on hardware (not implemented):** dump
from `firm_linux_loader`'s ARM9 side before Linux starts. It already has
SD FatFs; it would need read-only CTRNAND access (FatFs on the NAND
partition with the console's CTRNAND keyslot 0x04/0x05 set up by boot9 /
Luma, which survive into a payload), then decrypt the NWM `.app`'s NCCH
(ExHeader + ExeFS with keyslot 0x2C, original NCCH crypto, or a seed-less
0x25 for 7.x crypto; NWM uses the original crypto as far as we know,
unverified) and write `nwm.app` to SD. GodMode9 does exactly this, so its
code is the reference. Cost: NAND read code back in the loader, which the
safety checks currently forbid entirely; it would need a read-only sector
reader with no write path compiled in, and the check script extended to
prove that. That's why it is only a plan for now.

## 6. Safety analysis (NAND)

* The eMMC is on SD/MMC **controller 1 port 1 (0x10006000), ARM9-only**
  (3dbrew `CFG9_XDMA_CNT`: "SDIO controller 1 (eMMC and usually SD card)",
  `CFG9_SDMMCCTL` bit 1 "Controller 1 port 1 power (eMMC)"). The ARM11
  controllers Linux drives (3 at 0x10100000, SD; 2 at 0x10122000, WiFi) don't
  have it.
* Paths that *could* reach it, and what this project does about each:

| path | upstream state | here |
|---|---|---|
| kernel driver on 0x10006000/0x10007000 | none in DT | `CTR_NAND_GUARD`: ctr_sdhc refuses those addresses; build check on DTBs |
| Linux asks ARM9 via PXI | PXI node commented out, driver still built | `CTR_PXI` depends on `!CTR_NAND_GUARD`; build check |
| ARM9 "peek/poke" service (arm9linuxfw) | **any** 0x10xxxxxx register writable from ARM11 | deny-by-default allow list (empty); reads of the SD/MMC controllers denied |
| userspace `/dev/mem` -> PXI registers | `STRICT_DEVMEM` only | `DEVMEM` off |
| loader (ARM9) | FatFs RW, NAND sector read/write functions present | read-only FatFs, NAND sector I/O removed; build check on symbols |
| NVRAM SPI flash (settings, WiFi slots) | bound as MTD spi-nor, writable | node disabled, `MTD` off |
| raw MCU I2C | `I2C_CHARDEV` on | off |

`scripts/check-safety.sh` enforces all of this on the kernel `.config`, the
DTBs, the ARM9 binary, the loader ELF and the final SD package (which may only
add `/luma/payloads/*.firm`, `/linux/*`, `/gm9/scripts/*.gm9` and a README).
The loader still runs the eMMC *identification* sequence (CMD0/1/2/3/9/7,
SWITCH bus width/HS timing, CMD16) that boot9 and Luma also run. That only
touches volatile state, and it was kept because the SD init has always
followed it in this code.

## 7. Testing: what emulators can and can't do

* **Azahar/Citra:** HLE, can't boot FIRMs. Useless here.
* **[Corgi3DS](https://github.com/PSI-Rockin/Corgi3DS)** (LLE, last commit
  2023): emulates both models and even **HLE-emulates the AR6014** (BMI
  commands, HTC connect, a handful of WMI commands; it aborts with
  "Unrecognized WMI command" on anything else). It boots only from the
  user's own boot9/boot11 ROMs plus a NAND dump (plus an SD image). Those
  must come from Alfie's console, so I couldn't run it here. Even then, ath6kl
  would hit an unimplemented WMI command right after BMI_DONE. At best it
  could show the loader, the kernel boot, SDIO enumeration and the BMI upload.
  Possible later experiment, see ROADMAP.md.
* **QEMU realview-eb-mpcore** (ARM11 MPCore, what this project uses): runs
  the real initramfs on the same CPU type with a kernel from the same tree.
  It verifies the init scripts, SD logging, config parsing, on-device
  firmware extraction, and the "no WiFi hardware" failure path.
  `test/qemu/run-test.sh`.
* **Only real hardware** can test: the loader on N3DS, the 3DS machine code
  in 7.3.7, the SD and WiFi SDIO controllers, the AR6014 bring-up, scan,
  association, DHCP and throughput.
