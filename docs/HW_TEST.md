# linux3ds-wifi: real-hardware WiFi test (3DS / New 3DS XL)

This boots **Linux 7.3.7** directly on the Nintendo 3DS (no Horizon) with the
built-in Atheros AR6014 WiFi brought up automatically and detailed logs written
to the SD card.

You can use either:
* **Option A — Seamless CIA launcher (`linux3ds-wifi-cia.zip`, recommended):**
  install one CIA with FBI, open **Linux** from the HOME Menu, let it auto-dump
  the WiFi firmware and auto-import your saved 3DS WiFi slots (both read-only),
  optionally tweak settings, and tap **BOOT LINUX** — no `START+POWER` or
  GodMode9 needed.
* **Option B — Manual fallback (`linux3ds-wifi-sd.zip`):** extract to SD, run
  the GodMode9 script, edit `wpa_supplicant.conf`, and boot via `START+POWER`
  from Luma's chainloader.

> **Hardware qualification note:** All host unit tests, Luma3DS `patchAgbFirm`
> simulations (v13.3.3 / v13.4 / v13.5), the 3-boot QEMU `mac80211_hwsim` WiFi
> test, and the Azahar emulator CIA test (auto-setup + fake CFG slots + UI)
> pass, but **real 3DS hardware has not been tested yet** (including the
> synthetic `/luma/agb.firm` firmlaunch transition, LCD backlight state after
> firmlaunch, userland NWM dump permissions on retail Process9, and the real
> AR6014 SDIO bring-up). If seamless boot or auto NWM dump hits a snag, the
> manual fallback files are already installed on your SD card.

## Safety, in short

* **NAND is never written.**
  * The **CIA launcher** has minimal ExHeader permissions (`FS access: 0x1085`
    — no `CtrNandRw`, `CtrNandRoWrite`, `TwlNandData`, or raw NAND mounts),
    opens title archives strictly with `FS_OPEN_READ`, and links zero `CFG_Set*`,
    `CFG_Update*`, `CFGI_*`, `CFGNOR_*`, `AM_*`, or `FSPXI_*` write functions.
  * The **ARM9 loader** (`firm_linux_loader`) is built read-only (no write code).
  * The **ARM9 helper** (`arm9linuxfw`) uses a deny-by-default register allowlist.
  * The **Linux kernel** (ARM11) cannot reach the eMMC controller (`0x10006000`),
    and its NVRAM flash, PXI, and `/dev/mem` paths are compiled out.
  * Every build runs `scripts/check-safety.sh` across the kernel config, DTBs,
    `arm9linuxfw`, ARM9 loader ELF, AGB wrappers, launcher ELF/source/RSF, and
    both release zips.
* **Boot files are never modified.** `/boot.firm`, `boot9strap`, `FIRM0`/`FIRM1`,
  and `/luma/config.ini` are never written.
* **Temporary `/luma/agb.firm` is always restored.** During seamless boot, the
  launcher backs up any existing foreign `/luma/agb.firm` to
  `/luma/agb.firm.linux3ds-old` (SHA-256 verified), installs a temporary
  model-matched AGB_FIRM wrapper, and records its SHA-256 in
  `/linux/.agb_active`. It is automatically cleaned up / restored in three
  places:
  1. Immediately when Linux mounts the SD card (`/etc/init.d/S05sd`).
  2. Immediately on rollback if `PMAPP_LaunchFIRMSetParams` fails.
  3. On the next run of the **Linux** launcher (and via *Tools → Restore
     agb.firm*) if Linux crashed or lost power before mounting SD.
  Normal Horizon boot (`NATIVE_FIRM`) never reads `/luma/agb.firm`.
* **Passwords are never logged.** WiFi passphrases, PSKs, WEP keys, proxy
  passwords, and `ROOT_PASSWORD` are masked in the UI, omitted from
  `launcher.ini`, and stripped by both the launcher log viewer and Linux's
  `/usr/lib/linux3ds/redact` filter. Verified WPA/WPA2 slots are written as
  raw 64-hex PBKDF2 PSKs rather than plaintext passphrases.
* **Uninstall:** Open **Linux** → *Tools → Uninstall from SD* (choose whether
  to keep `/linux/logs`), then delete the **Linux** title in System Settings
  (or FBI). Or manually delete `/linux`, `/luma/payloads/linux3ds_wifi.firm`,
  and `/gm9/scripts/linux3ds_dump_nwm.gm9`.

If you already have a `/linux` folder from another 3DS Linux build, rename it
first (e.g. to `/linux-old`).

---

## Option A: Seamless CIA launcher (recommended)

### What you need

* A modded 3DS / 2DS / New 3DS / New 2DS XL running **boot9strap** and an
  official SD-booted release of **Luma3DS v13.3.3, v13.4, or v13.5**.
  * *Why exact versions?* Seamless firmlaunch wraps `firm_linux_loader` in a
    synthetic AGB_FIRM compatibility envelope matching Luma's `patchAgbFirm()`
    patterns (adapted from `Igor-Domin/open_agb_firm`). The launcher checks
    exact version + commit (`v13.3.3`: `55d694fb`, `v13.4`: `b3282131`,
    `v13.5`: `a50bf165`), release flag, and SD boot mode, and fails closed on
    any unverified build.
  * CTRNAND-only Luma is not supported for seamless boot (use `START+POWER`
    fallback instead).
* One-time Luma setting: power on holding **SELECT**, turn ON
  **`Enable loading external FIRMs and modules`**, and press **START** to save.
* A **2.4 GHz** WiFi network (open, WEP, WPA-PSK, or WPA2-PSK; WPA2/WPA3 mixed
  mode is fine; WPA3-only is not supported by AR6014).

### 1. Install the CIA (once)

1. Extract `linux3ds-wifi.cia` from `linux3ds-wifi-cia.zip` onto your SD card
   (e.g. `/cias/linux3ds-wifi.cia`, via PC or `ftpd`).
2. Open **FBI** on the 3DS, navigate to `linux3ds-wifi.cia`, and pick
   **Install CIA** (or **Install and delete CIA**).
3. Exit FBI and unwrap the new **Linux** gift on the HOME Menu
   (Title ID `000400000F4C3300`, `CTR-P-LNX3`).

### 2. First run (automatic setup)

Open **Linux** from the HOME Menu. On first launch (and whenever you install an
updated CIA), it automatically:

1. Copies/updates `/linux/*`, `/luma/payloads/linux3ds_wifi.firm`, and
   `/gm9/scripts/linux3ds_dump_nwm.gm9` from the CIA's RomFS (SHA-256 verified;
   existing user `config.txt`, `launcher.ini`, SSH keys, and logs are kept).
2. Extracts and validates your console's own NWM WiFi module **read-only** from
   Horizon (`00040130-20002D03` on New 3DS, `00040130-00002D03` on Old 3DS,
   fallback `00040130-00002D02`) to `/linux/nwm.app`.
3. Reads your saved Horizon WiFi connection slots (`CFG` blocks
   `0x00080000`–`0x00080002`, **read-only**) and system country code, writing
   `/linux/wpa_supplicant.conf` (priority 3 / 2 / 1 across slots 1–3) and
   `/linux/net_profiles.conf` (static IP, gateway, netmask, static DNS, MTU,
   and HTTP proxy if configured).
4. Saves `/linux/launcher.ini`, `/linux/config.txt`, and updates
   `/chosen/bootargs` on both DTBs.

If step 2 reports `NWM FW: Missing` (e.g. if retail Process9 returns an access
error for your firmware version), note the hex error shown under *Tools → Dump
NWM Firmware*, and use the GodMode9 fallback script already installed on your
SD card (see Option B step 2 below).

### 3. Settings menu (touch or buttons)

Use the touchscreen or **D-Pad / Circle Pad + A / Left / Right** (`L`/`R`
switches tabs, **START** boots, **B** exits):

* **WiFi:** choose slot (`Auto (all slots)`, `Slot 1/2/3`, or `Manual`),
  re-import from 3DS settings, enter manual SSID/password via the 3DS software
  keyboard (masked), pick manual security mode, country code (`X` for custom
  2-letter code), and scan-only mode.
* **Boot:** toggle `Auto WiFi test` vs `Shell only`, kernel `loglevel` (0–7),
  WiFi debug level (0–3), neighbor SSID/MAC log redaction, extra kernel cmdline
  (`swkbd`, patched into `/chosen/bootargs`), console font, bottom-screen mode,
  and pre-boot LCD brightness (`Keep Horizon` or 1–5).
* **SSH:** toggle Dropbear SSH (port 22) on/off, set/clear `ROOT_PASSWORD`
  (masked, stored only in `config.txt`), toggle applying Horizon static IP /
  DNS and proxy settings, and inspect last boot IP, `ed25519_host_key` SHA-256
  fingerprint, and `authorized_keys` count.
* **Tools:** view redacted last boot logs (`summary.txt`, `wifi.log`,
  `kmsg.log`, `wpa_supplicant.log`, `launcher.log`), re-run auto setup, dump
  NWM firmware, restore `/luma/agb.firm`, save settings now, reset to defaults,
  or uninstall from SD.

### 4. Boot Linux & return to HOME

1. Tap **`>_ BOOT LINUX`** (or press **START**).
2. Luma firmlaunches the temporary wrapper into `firm_linux_loader` and then
   Linux 7.3.7 on the top screen.
3. Lines starting with `[3ds-wifi]` report each step: `/luma/agb.firm` cleanup,
   SD logging, SDIO card found, `wlan0` up, scan result, associated, IP address
   (DHCP or static), ping, internet, SSH.
4. Wait 1–3 minutes for **`test finished - logs in SD:/linux/logs/NNN, synced.`**
5. If SSH is enabled, connect from your PC with `ssh root@<ip>` (set a root
   password in the *SSH* tab or put your public key in
   `/linux/authorized_keys`). Local console login: user `root`, no password.
6. **Return to HOME Menu:** type **`home`** (or **`bye -r`**) for a clean log
   flush + warm reboot right back into Horizon, **`bye`** for clean power-off,
   or hold **POWER** (logs sync every 2 seconds).

**If it hangs, panics, or the screens stay dark after firmlaunch:** wait ~2–3
minutes (so SD logs flush if Linux booted with dark backlights), take a photo
of the top screen if text is visible, then hold **POWER** for 5 seconds. Power
on normally back to HOME and open **Linux** (it auto-restores `/luma/agb.firm`
on startup and lets you read the new log under *Tools → View Last Boot Log*).
If firmlaunch itself shows a Luma error or dark screen with no new log folder,
try the `START+POWER` -> `linux3ds_wifi` fallback so we know whether the issue
is firmlaunch or Linux itself.

---

## Option B: Manual SD fallback (`linux3ds-wifi-sd.zip`)

### 1. Copy the files

Extract `linux3ds-wifi-sd.zip` to the **root** of the SD card:

```
/luma/payloads/linux3ds_wifi.firm     the Linux loader (a Luma payload)
/linux/zImage                         Linux 7.3.7 kernel
/linux/nintendo3ds_ktr.dtb            device tree, New 3DS
/linux/nintendo3ds_ctr.dtb            device tree, Old 3DS
/linux/arm9linuxfw.bin                ARM9 helper (with the NAND guard)
/linux/initramfs.cpio.gz              root filesystem (in RAM)
/linux/config.txt                     settings
/linux/wpa_supplicant.conf.example    WiFi settings template
/linux/BUILD-INFO.txt                 versions + checksums
/gm9/scripts/linux3ds_dump_nwm.gm9    GodMode9 NWM dump script
/README-linux3ds-wifi.txt             this file
```

### 2. Dump the WiFi module with GodMode9 (only if auto-dump wasn't used)

1. Power off. Hold **START** and power on. Pick **GodMode9**.
2. Press **HOME** → **Scripts...** → **linux3ds_dump_nwm**, and confirm.
3. GodMode9 asks to **unlock SD card writing** — enter the button combo.
   **If it ever asks to unlock *SysNAND* writing, answer No / press B.**
4. Wait for `Done!` (writes decrypted `/linux/nwm.app`). Hold **POWER** to
   switch off.

Manual alternative in GodMode9: `[1:] SYSNAND CTRNAND` → `title` → `00040130` →
`20002d03` (or `00002d03` on Old 3DS) → `content` → copy `.app` to
`0:/linux/nwm.app` → select `0:/linux/nwm.app` → **NCCH image options...** →
**Decrypt file (...)**.

### 3. WiFi settings & boot

1. Copy `/linux/wpa_supplicant.conf.example` to `/linux/wpa_supplicant.conf`
   and fill in your network name and password (skipped if the CIA launcher
   already generated it).
2. Power off, hold **START** + **POWER**, and pick **`linux3ds_wifi`**.

---

## Reading the logs

Logs live under `/linux/logs/NNN/` (`/linux/logs/latest.txt` names the newest
folder). You can browse them right inside the **Linux** launcher (*Tools → View
Last Boot Log*), or copy them over FTP / PC:

| file | contents |
|---|---|
| `summary.txt` | one line per test step (see table below) |
| `wifi.log` | everything `wifi-test` did and printed |
| `kmsg.log` | full kernel log incl. `ath6kl` / SDIO debug output |
| `wpa_supplicant.log` | `wpa_supplicant` debug output (no keys/passwords) |
| `monitor.log` | once-a-minute link status after the test completes |
| `../launcher.log` | redacted setup/launch diagnostics from the CIA launcher |

| `summary.txt` key | good | if not |
|---|---|---|
| `sdio=` | `0x0271:0x0201` (AR6014) | `none`: chip did not enumerate on WiFi SDIO bus |
| `firmware=` | `ok` | `missing`: `nwm.app` missing or still encrypted |
| `wlan0=` | `ok` | `missing`: firmware upload/boot failed (see `kmsg.log`) |
| `modprobe=` | (absent) | `hung`: driver blocked (see `kmsg.log`) |
| `scan=` | `> 0` | `0`: radio/firmware not seeing APs |
| `assoc=` | `COMPLETED` | wrong key, WPA3-only, or connect issue |
| `dhcp=` | IPv4 address | `failed`: associated but no lease / static IP failed |
| `ping_gw=`, `ping_inet=`, `dns=`, `http=` | `ok` | how far real traffic gets |

**Never share `/linux/wpa_supplicant.conf`, `/linux/net_profiles.conf` (if
proxy auth is set), or `/linux/config.txt` (if `ROOT_PASSWORD` is set).**

## Hardware test checklist (what to send back)

- [ ] Console model and exact Luma3DS version (shown in launcher header).
- [ ] Did `linux3ds-wifi.cia` install cleanly in FBI and show the icon + banner?
- [ ] Did first-run auto-setup succeed?
  - [ ] SD files installed?
  - [ ] Automatic read-only **NWM dump** worked (or what hex `code=`/`exh=` error)?
  - [ ] Automatic **3DS WiFi slot import** picked up your slot(s) + country code?
- [ ] Did tapping **BOOT LINUX** seamlessly firmlaunch (without holding START)?
  - [ ] Did the screens light up and show loader/Linux text?
  - [ ] If seamless boot failed, did `START+POWER` → `linux3ds_wifi` work?
- [ ] Did `/luma/agb.firm` auto-remove/restore after booting Linux?
- [ ] Did typing `home` cleanly reboot back to the 3DS HOME Menu?
- [ ] Zip of `/linux/logs/NNN/` + `/linux/logs/launcher.log` (and a photo of the
      top screen if it hung/panicked).
- [ ] If SSH worked: `iw dev wlan0 link`, `ping -c 50 <router-ip>`, and rough
      throughput (`ssh root@<ip> 'dd if=/dev/zero bs=1k count=4096' | pv > /dev/null`).
