# linux3ds-wifi: real-hardware WiFi test (New 3DS XL)

This boots Linux 7.3.7 directly on the 3DS (no Horizon) from a Luma3DS
payload. It brings up the built-in Atheros AR6014 WiFi automatically and
writes detailed logs to the SD card, so you can read them later over FTP
from Horizon.

## Safety, in short

* **NAND is never written.** The loader is built read-only (no write code
  at all). The ARM9 helper refuses every register write (it used to be able
  to poke the eMMC controller). The Linux kernel (ARM11) cannot reach the
  eMMC controller, and its NVRAM flash, PXI and `/dev/mem` paths are
  compiled out. The build fails if any of these protections is missing
  (`scripts/check-safety.sh`).
* **It's fully reversible.** Linux only runs while you're in it. Hold
  POWER to switch off, then power on normally to go back to HOME. Nothing
  under `/luma` (apart from adding the new payload) and nothing of boot9strap
  is touched.
* **What Linux writes to the SD card:** only `/linux/logs/...` and
  `/linux/ssh/ed25519_host_key`. The WiFi firmware is extracted into RAM
  and never written anywhere.
* **Uninstall:** delete `/luma/payloads/linux3ds_wifi.firm`, the `/linux`
  folder and `/gm9/scripts/linux3ds_dump_nwm.gm9`.

If you already have a `/linux` folder from another 3DS Linux build, rename
it first (e.g. to `/linux-old`). This package uses the same file names.

## What you need

* The 3DS with Luma3DS and GodMode9 (the usual 3ds.hacks.guide setup, where
  `GodMode9.firm` is already in `/luma/payloads/`).
* Your WiFi network on **2.4 GHz** with **WPA2-PSK** (or open). WPA3-only
  networks won't work; WPA2/WPA3 mixed mode is fine.
* A PC to copy files, or FTP (ftpd) from Horizon.

## 1. Copy the files

Extract `linux3ds-wifi-sd.zip` to the **root** of the SD card. You should
then have:

```
/luma/payloads/linux3ds_wifi.firm     the Linux loader (a Luma payload)
/linux/zImage                         Linux 7.3.7 kernel
/linux/nintendo3ds_ktr.dtb            device tree, New 3DS (yours)
/linux/nintendo3ds_ctr.dtb            device tree, Old 3DS
/linux/arm9linuxfw.bin                ARM9 helper (with the NAND guard)
/linux/initramfs.cpio.gz              root filesystem (in RAM)
/linux/config.txt                     settings
/linux/wpa_supplicant.conf.example    WiFi settings template
/linux/BUILD-INFO.txt                 versions + checksums
/gm9/scripts/linux3ds_dump_nwm.gm9    GodMode9 script for step 2
/README-linux3ds-wifi.txt             this file
```

## 2. Dump the WiFi module with GodMode9 (only once)

The WiFi chip's firmware is part of the console's own NWM system module.
It isn't shipped here. You copy it from your NAND (read-only):

1. Power off. Hold **START** and power on. Because there are now two
   payloads, Luma shows its **chainloader menu**: pick **GodMode9**.
2. In GodMode9 press **HOME**, choose **Scripts...**, then
   **linux3ds_dump_nwm**, and confirm.
3. GodMode9 asks to **unlock SD card writing**. That's expected: enter the
   button combination it shows.
   **If it ever asks to unlock *SysNAND* writing, answer No / press B and
   tell me.** That isn't needed and the script never asks for it.
4. You should see `Done!` and the path it copied (on a New 3DS:
   `1:/title/00040130/20002d03/content/0000000X.app`). The file is now
   `/linux/nwm.app`.
5. Hold POWER to switch off.

If the script fails, you can do it by hand in GodMode9:
go to `[1:] SYSNAND CTRNAND` > `title` > `00040130` > `20002d03` > `content`.
Select the `.app` file, choose **Copy to 0:/gm9/out**, then move it to
`/linux/nwm.app` on the PC. Back in GodMode9, select `0:/linux/nwm.app`,
choose **NCCH image options...** then **Decrypt file (...)**.

## 3. WiFi settings

1. Copy `/linux/wpa_supplicant.conf.example` to `/linux/wpa_supplicant.conf`
   and fill in your network name and password.
2. Optional, in `/linux/config.txt`:
   * `COUNTRY=GB` (or your country code) for the right channels
   * `ROOT_PASSWORD=something` if you want to SSH in with a password, or put
     your SSH public key in `/linux/authorized_keys`.

Without a `wpa_supplicant.conf` the test still loads the driver and scans,
which is already a useful first test.

## 4. Boot Linux

1. Power off. Hold **START** and power on. In Luma's chainloader menu pick
   **linux3ds_wifi**.
2. The loader prints a few lines (`-- FIRM Linux loader --`,
   `Loading linux/zImage...`), then Linux boots with text on the top screen.
3. Lines starting with `[3ds-wifi]` report each step: SD logging, SDIO card
   found, wlan0 up, scan result, associated, IP address, ping, internet.
4. Wait for **`test finished - logs in ... Safe to hold POWER to switch
   off.`** This usually takes 1 to 3 minutes.
5. If you configured SSH, the screen shows `ssh root@<ip>`. You can log in
   from your PC and look around (`iw dev wlan0 link`, `dmesg`, `ip addr`).
   To log in on the console itself, use the on-screen keyboard: user `root`,
   no password.
6. Switch off: type `bye` (over SSH or on the console) for a clean shutdown,
   or just **hold POWER**. The logs are synced to the card every 2 seconds
   and after every test step, so holding POWER is fine.

**If it hangs or panics:** wait about 3 minutes, take a **photo of the top
screen**, then hold POWER for 5 seconds. The kernel is set not to reboot on
panic, so the message stays on screen.

## 5. Get the logs

Boot normally into Horizon and use FTP (or put the SD card in the PC).
`/linux/logs/latest.txt` names the folder of the last boot, e.g.
`/linux/logs/003/`:

| file | contents |
|---|---|
| `summary.txt` | one line per test step (see below) |
| `wifi.log` | everything the test did and printed, step by step |
| `kmsg.log` | the full kernel log incl. ath6kl / SDIO debug output |
| `wpa_supplicant.log` | wpa_supplicant debug output (no passwords/keys) |
| `monitor.log` | link status once a minute, if the test got that far |

## 6. What to send me (checklist)

- [ ] Console model and Luma3DS / GodMode9 versions.
- [ ] Did the GodMode9 script say `Done!`? Did it ever ask about SysNAND?
- [ ] Did the loader text appear? Did Linux boot to text on the top screen?
- [ ] Every `[3ds-wifi]` line you saw, or a photo of the top screen at the end
      (or at the hang).
- [ ] The whole `/linux/logs/NNN/` folder (zip it).
- [ ] If SSH worked: output of `iw dev wlan0 link`, `ping -c 50 <router-ip>`,
      and roughly how fast a transfer is, e.g. from the PC
      `ssh root@<ip> 'dd if=/dev/zero bs=1k count=4096' | pv > /dev/null`.
- [ ] Anything odd: screen glitches, buttons, battery LED, how long it took.

The logs hide other people's network names and MACs (`REDACT_SCAN=1`). They
do contain your own network name, your router's MAC prefix and the 3DS's
WiFi MAC prefix. Never share `wpa_supplicant.conf` itself.

## Reading summary.txt

| line | good | if not |
|---|---|---|
| `sdio=` | `0x0271:0x0201` (Atheros AR6014) | `none`: the chip didn't enumerate on the WiFi SDIO bus (power/enable or controller problem) |
| `firmware=` | `ok` | `missing`: step 2 not done, or `nwm.app` not decrypted |
| `wlan0=` | `ok` | `missing`: the firmware upload/boot failed, see ath6kl lines in `kmsg.log` |
| `modprobe=` | (absent) | `hung`: the driver blocked; `kmsg.log` shows where |
| `scan=` | a number > 0 | `0`: radio/firmware not working |
| `assoc=` | `COMPLETED` | other states: wrong password, WPA3-only, or a driver connect issue |
| `dhcp=` | an IP address | `failed`: associated but no traffic gets through |
| `ping_gw=`, `ping_inet=`, `dns=`, `http=` | `ok` | how far real traffic gets |

To run the test again without rebooting: `wifi-test` (as root). To make
the logs even more detailed for a second try, set `WIFI_DEBUG=2` in
`config.txt`.
