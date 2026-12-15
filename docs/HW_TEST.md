# linux3ds-enhanced: real-hardware test guide (3DS / New 3DS XL)

This boots **Linux 7.3.7** directly on the Nintendo 3DS (no Horizon) with the
built-in Atheros AR6014 WiFi brought up automatically and detailed logs written
to the SD card.

> [!WARNING]
> **Seamless boot (BOOT LINUX in the HOME Menu app) does not work yet.** On
> the last hardware test (v0.4.1) it gave a black top screen and a noisy
> bottom screen. To use Linux, boot it from the **chainloader menu**: power
> off, hold **START**, press **POWER**, pick `linux3ds_enhanced`. The CIA is
> still the easiest way to install/update the SD files, set up WiFi and read
> logs; its BOOT LINUX button is only a *test run* that records a trace
> until this warning is removed.

You can use either:
* **Option A — CIA launcher (`linux3ds-enhanced-cia.zip`):**
  install one CIA with FBI, open **linux3ds-enhanced** from the HOME Menu, let it
  install the SD files, dump the WiFi firmware and import your saved 3DS WiFi
  slots (both read-only), optionally tweak settings, then boot with
  `START+POWER` → `linux3ds_enhanced` (seamless **BOOT LINUX** is not working yet,
  see above).
* **Option B — Manual fallback (`linux3ds-enhanced-sd.zip`):** extract to SD, run
  the GodMode9 script, edit `wpa_supplicant.conf`, and boot via `START+POWER`
  from Luma's chainloader.

> **Hardware qualification note:** All host unit tests (18/18 launcher suites
> under ASan/UBSan + 8/8 APK repo/ext4/grow/clock/TLS safety tests), Luma3DS `patchAgbFirm`
> simulations (v13.3.3 / v13.4 / v13.5), the 2-boot QEMU ARM11 MPCore Alpine
> 3.25 `armhf` ext4 test (`test/qemu/run-alpine-test.sh`, 30/30 including login
> notice, `l3ds-clock` Horizon `-3600s` offset/TZ/NTP, `l3ds-desktop`, and
> offline `l3ds-alpine-grow`), the 3-boot QEMU
> `mac80211_hwsim` WiFi test, and the Azahar emulator CIA test pass. Initial
> testing on a retail New 3DS XL (Luma3DS v13.x) confirmed **FBI CIA install,
> launcher boot, RomFS→SD setup, and read-only 3DS CFG WiFi slot auto-import
> (`3 slots, country=GB`)**, and uncovered the retail NWM dump quirks fixed
> below. Since then the chainload boot (`START+POWER`), AR6014 WiFi, the
> console, NetSurf and XFCE all work on a New 3DS XL. Still **not working /
> untested on real hardware**: seamless boot (the `/luma/agb.firm` firmlaunch
> reaches the kernel, but the screens stay dark), and the multi-tier NWM
> auto-dump (every console tested so far already had a GodMode9 `nwm.app`,
> so the current code never ran; see the v0.4.2 test steps).
> If seamless boot or auto NWM dump hits a snag, the manual fallback files are
> already installed on your SD card.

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
  3. On the next run of the **linux3ds-enhanced** launcher (and via *Tools → Restore
     agb.firm*) if Linux crashed or lost power before mounting SD.
  Normal Horizon boot (`NATIVE_FIRM`) never reads `/luma/agb.firm`.
* **Passwords are never logged.** WiFi passphrases, PSKs, WEP keys, proxy
  passwords, and `ROOT_PASSWORD` are masked in the UI, omitted from
  `launcher.ini`, and stripped by both the launcher log viewer and Linux's
  `/usr/lib/linux3ds/redact` filter. Verified WPA/WPA2 slots are written as
  raw 64-hex PBKDF2 PSKs rather than plaintext passphrases.
* **Uninstall:** Open **linux3ds-enhanced** → *Tools → Uninstall from SD* (choose whether
  to keep `/linux/logs`), then delete the **linux3ds-enhanced** title in System Settings
  (or FBI). Or manually delete `/linux`, `/luma/payloads/linux3ds_enhanced.firm`,
  and `/gm9/scripts/linux3ds_dump_nwm.gm9`.

If you already have a `/linux` folder from another 3DS Linux build, rename it
first (e.g. to `/linux-old`).

---

## Option A: CIA launcher (installs everything; boot with START+POWER for now)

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

1. Extract `linux3ds-enhanced.cia` from `linux3ds-enhanced-cia.zip` onto your SD card
   (e.g. `/cias/linux3ds-enhanced.cia`, via PC or `ftpd`).
2. Open **FBI** on the 3DS, navigate to `linux3ds-enhanced.cia`, and pick
   **Install CIA** (or **Install and delete CIA**).
3. Exit FBI and unwrap the new **linux3ds-enhanced** gift on the HOME Menu
   (Title ID `000400000F4C3300`, `CTR-P-L3DE`).

### 2. First run (automatic setup)

Open **linux3ds-enhanced** from the HOME Menu. On first launch (and whenever you install an
updated CIA), it automatically:

1. Copies/updates `/linux/*`, `/luma/payloads/linux3ds_enhanced.firm`, and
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

If step 2 reports `NWM FW: Missing`, inspect `/linux/logs/launcher.log` (also
viewable under *Tools → View Last Boot Log* → `launcher.log`), and use the
GodMode9 fallback script already installed on your SD card (see Option B step 2
below).

#### How read-only NWM auto-dump works on retail Luma3DS v13.x

Every title read uses strictly `FS_OPEN_READ` on the decrypted content archives
(`0x2345678A` / `0x2345678E`) and never touches raw NAND archives or writes to
NAND. The multi-tier order in `launcher/source/nwm_fw.c` was derived from our
initial New 3DS XL test log plus primary `LumaTeam/Luma3DS` (v13.3.3–v13.5),
`libctru`, `3dbrew`, `neobrain/braindump`, and `zoogie/DSP1` sources:

* **Decoded results from the first New 3DS XL run:**
  * `0xE0E046BE` (`RL_USAGE`, `RS_INVALIDARG`, `RM_FS`, desc `702` / `0x2BE` —
    `InvalidPath`, 3dbrew *Filesystem services PXI* & Azahar `file_sys/errors.h`):
    `ARCHIVE_SAVEDATA_AND_CONTENT` (`0x2345678A`) only supports binary
    `filepath_type` `0` (RomFS), `1` (Code), and `2` (ExeFS); `type=3` header /
    ExHeader paths do not exist on retail `fs:USER`.
  * `0xE0C046F9` (`RL_USAGE`, `RS_NOTSUPPORTED`, `RM_FS`, desc `761` / `0x2F9` —
    `IncorrectExeFSReadSize`, 3dbrew *Filesystem services PXI* & Azahar
    `file_sys/errors.h`): *"Specified read-size doesn't match the actual
    filesize, when accessing ExeFS."* Retail Process9 SHA-256-verifies ExeFS
    sections on read and requires a **single full-size** `FSFILE_Read(fh, &got, 0, buf, size)`
    (as done in `neobrain/braindump` `main.cpp:159`, `zoogie/DSP1` `main.c:212`,
    and Luma `loader.c:213`). Our earlier 64 KiB chunked read triggered this
    error even though `.code` had opened cleanly.
  * `0xD0401834` (`RL_TEMPORARY`, `RS_WOULDBLOCK`, `RM_OS`, desc `52` / `0x034`
    — `libctru` `srv.h`): returned by non-blocking `srvGetServiceHandleDirect()`
    when a service's `maxSessions` is full. `PxiPM` (`maxSessions = 1`) and
    `fs:LDR` are permanently held by Luma's `loader` sysmodule
    (`sysmodules/loader/source/main.c:110,116`).
* **Retail fallback chain (per candidate TID: `20002D03` → `00002D03` → `00002D02`):**
  1. **`.code` via `fs:USER` (`0x2345678A`, `FS_OPEN_READ`):** tries `type=2`
     (ExeFS) then `type=1` (Code) with a **single full-size `FSFILE_Read()`**
     (falling back to 64 KiB chunks only on non-`0xE0C046F9` errors). Under
     Luma3DS, `pm` registers processes with full `fs_access_info`
     (`sysmodules/pm/source/launch.c:77`) and `sm` omits service ACL checks
     (`sysmodules/sm/source/services.c:42`), while our CIA ExHeader itself
     remains minimal (`FS access: 0x1085`, zero NAND write permissions).
  2. **`ExHeader` (`0x400` B) via `Loader`:** Luma's `loader` registers
     `"Loader"` with **`maxSessions = 2`** across v13.3.3, v13.4, and v13.5
     (`sysmodules/loader/source/main.c`). Only `pm` holds a persistent session,
     so slot 2 is normally open without stealing. Runs `RegisterProgram` →
     `GetProgramInfo` → `UnregisterProgram` (strictly read-only; if `code` from
     step 1 fails literal-pool validation with this `ExHeader`, it falls back
     to `fs:LDR` while `programHandle` is live). If slot 2 is busy, falls back
     to stealing `"Loader"` via Luma's custom SVC `0xB0`
     (`svcControlService(SERVICEOP_STEAL_CLIENT_SESSION)`).
  3. **`ExHeader` via `PxiPM`:** if `Loader` failed (or returned a `0xEEEE0000`
     external `/luma/sysmodules/*.cxi` cookie), tries non-blocking `"PxiPM"`,
     then steals `loader`'s `"PxiPM"` client session via `svc 0xB0` (recorded
     by `k11_extension/source/svc/SendSyncRequest.c:111` when `loader` boots).
     Uses a `0x400`-aligned single-page buffer for `IPC_Desc_PXIBuffer`.
  4. **`.code` via `fs:LDR` (`0x2345678E`, `FS_OPEN_READ`):** if step 1 did not
     yield a validated `.code`, opens `"fs:LDR"` non-blocking (calling
     `FS:Initialize` only on a fresh session) or steals `loader`'s initialized
     `"fs:LDR"` session via `svc 0xB0` (**skipping `FS:Initialize`** so
     `loader`'s PID binding is preserved), then reads `content_type=1` `".code"`
     in one full-size `FSFILE_Read()` (matching `loader.c:203–213`).
  5. **Compat probe:** only if both `Loader` and `PxiPM` failed, logs a legacy
     `0x2345678A` `type=3` probe before moving to the next title ID.
* **Non-blocking & Luma safety guarantees:**
  * Checks `srvIsServiceRegistered()` (`cmd 0x000E00C0`, implemented in Luma
    `sm/source/srv.c:160`) before `srvGetServiceHandleDirect()` with
    `srvSetBlockingPolicy(true)`, avoiding hangs on both full (`0xD0401834`)
    and unregistered (`0xD0406401`) services.
  * `svc 0xB0` is dispatched by Luma's `k11_extension/source/svcHandler.s`
    without requiring an ExHeader SVC ACL bit, and is guarded by
    `svcGetSystemInfo(&out, 0x20000, 0) == 1` (`GetSystemInfo.c`) so it never
    executes on stock firmware or Azahar (`kext=0`).
  * `ControlService.c:90` returns positive `0x09401BFE` when a session name is
    absent (`R_SUCCEEDED()` is true), so stolen handles require `res == 0 && h != 0`.
  * Enforces a 15-second total wall-clock budget (`osGetTime()`).
  * Every call logs to `/linux/logs/launcher.log` (look for
    `nwm: ok 0004013020002D03 via fs:USER(t2)+Loader ...` or `via fs:LDR*(t1)+...`;
    `*` marks a stolen session handle, closed via `svcCloseHandle()` which only
    drops our process's reference).

### 3. Settings menu (touch or buttons)

Use the touchscreen or **D-Pad / Circle Pad + A / Left / Right** (`L`/`R`
switches tabs, **START** boots, **B** exits):

* **WiFi:** choose slot (`Auto (all slots)`, `Slot 1/2/3`, or `Manual`),
  re-import from 3DS settings, enter manual SSID/password via the 3DS software
  keyboard (masked), pick manual security mode, country code (`X` for custom
  2-letter code), and scan-only mode.
* **Boot:** toggle `Auto WiFi test` vs `Shell`, `Shell Auto-WiFi` (when in
  `Shell` mode, connects WiFi + DHCP + DNS quietly in the background without
  console test spam; default ON), kernel `loglevel` (0–7), WiFi debug level
  (0–3), neighbor SSID/MAC log redaction, extra kernel cmdline (`swkbd`,
  patched into `/chosen/bootargs`), console font, bottom-screen mode
  (`Touch keyboard`, `Status banner`, or `Dim / quiet`), pre-boot LCD
  brightness (`Keep Horizon` or 1–5), **Timezone** (default `UTC`, presets for
  UK/CET/US/Japan/Sydney or `X` for custom POSIX TZ / IANA), and **NTP Time
  Sync** (default ON over WiFi).
* **SSH:** toggle Dropbear SSH (port 22) on/off, set/clear `ROOT_PASSWORD`
  (masked, stored only in `config.txt`), toggle applying Horizon static IP /
  DNS and proxy settings, and inspect last boot IP, `ed25519_host_key` SHA-256
  fingerprint, and `authorized_keys` count.
* **Tools:** view redacted last boot logs (`summary.txt`, `wifi.log`,
  `kmsg.log`, `wpa_supplicant.log`, `launcher.log`), re-run auto setup, dump
  NWM firmware, restore `/luma/agb.firm`, save settings now, reset to defaults,
  or uninstall from SD.

### 4. Boot Linux & return to HOME

1. **Use the chainloader:** power off, hold **START**, press **POWER**, pick
   `linux3ds_enhanced`. (The launcher's **`>_ BOOT LINUX`** button is marked
   *not working, use START+POWER*; it asks for confirmation and only does a
   seamless *test* boot that records `/linux/boot_trace.txt`.)
2. `firm_linux_loader` starts Linux 7.3.7 on the top screen.
3. Lines starting with `[3ds-wifi]` report each step: `/luma/agb.firm` cleanup,
   SD logging, SDIO card found, `wlan0` up, scan result, associated, IP address
   (DHCP or static), ping, internet, SSH.
4. Wait 1–3 minutes for **`test finished - logs in SD:/linux/logs/NNN, synced.`**
5. If SSH is enabled, connect from your PC with `ssh root@<ip>` (set a root
   password in the *SSH* tab or put your public key in
   `/linux/authorized_keys`). Local console login: user `root`, no password.
   In **Shell** mode (`AUTO_TEST=0`), WiFi connects silently in the background
   when `SHELL_WIFI=1` (default). Manage WiFi anytime with **`wifi status`**,
   **`wifi up`**, **`wifi down`**, or **`wifi restart`** (and run
   **`wifi-test`** manually for the full diagnostic suite).
6. **Return to HOME Menu:** type **`home`** (or **`bye -r`** / **`reboot`**)
   for a clean log flush + atomic MCU reset (`reg 0x20 = 0x04`) right back into
   Horizon SysNAND, **`bye`** (or **`poweroff`**) for clean atomic MCU power-off
   (`reg 0x20 = 0x01`), or hold **POWER** (logs sync every 2 seconds).
7. **POWER button (new in v0.4.1):** a short press works like a PC's ACPI
   power button: `ctr-powerd` sees `KEY_POWER` and runs
   `/usr/sbin/power-button`, which syncs, unmounts the SD card and powers off
   (`bye`). On the Xfce / IceWM desktop it opens a **Power** dialog instead
   (Power off / HOME Menu / Leave desktop / Cancel); pressing POWER again
   while it is open powers off. **Holding** POWER still forces the console
   off in hardware (MCU), as before. Log: `/linux/logs/NNN/power.log`.

### 5. Console keyboard & button controls (`ctr-osk`)

The Linux VT console stays strictly on the **top screen** (`/dev/fb0`,
`fbcon=map:0`). The **bottom screen** (`/dev/fb1`, `240×320` `r8g8b8` at
`0x18100000`) runs the event-driven userspace keyboard daemon `ctr-osk`
(started early via `/etc/init.d/S15osk`, reads the plain evdev touchscreen +
`hid_buttons`, injects keys via `/dev/uinput`, 0% CPU when idle, redraws only
on state change):

* **Pages:** tap **`SYM`** / **`ABC`** (or press hardware **`R`**) to toggle
  between QWERTY + digits (`-`, `/`, `.` directly on main page) and symbols /
  brackets / pipes / `Home` / `End` / `PgU` / `PgD` / `Del` / `F1`–`F10`.
* **Sticky & locked modifiers (`Ctrl`, `Alt`, `Shf`):**
  * **1 tap (green + top dot):** one-shot sticky — wraps the next key (e.g. tap
    `Ctrl`, then tap `c` for `Ctrl+C`, `d` for `Ctrl+D`, `z` for `Ctrl+Z`, `l`
    for `Ctrl+L`) and releases automatically.
  * **2 taps (amber + bottom bar):** locked (e.g. `CAPS` / `CTRL*` / `ALT*`)
    until tapped a third time.
* **No dedicated `^C` key any more** (removed after the first keyboard test; the
  home row `a`..`l` keys and `Ent` got its space). Use sticky `Ctrl` then `c`,
  or the `L + B` button chord.
* **Editing & ergonomics:** active press highlights in sky blue; **slide off a
  key** (e.g. into the top header bar) before lifting to cancel; **hold**
  backspace, space, `Del`, or arrow keys (450 ms delay, 90 ms repeat) to
  auto-repeat.
* **Bottom-screen modes (`BOTTOM_MODE` in `config.txt` / launcher Boot tab):**
  * `osk` (default): full touch keyboard.
  * `status`: shortcut reference card — tap anywhere to open the keyboard.
  * `dim`: blank black bottom screen (hardware button chords still active).

| 3DS hardware input | Console action |
|---|---|
| **D-Pad** | Arrow keys (`Up` / `Down` / `Left` / `Right`, native kernel `hid_buttons`) |
| **`L + B`** or **`SELECT + B`** | **`Ctrl+C`** (interrupt `ping` / running command) |
| **`L + X`** or **`SELECT + X`** | **`Ctrl+D`** (EOF) |
| **`L + Y`** or **`SELECT + Y`** | **`Ctrl+Z`** (suspend foreground job) |
| **`L + A`** or **`SELECT + A`** | **`Ctrl+L`** (clear screen) |
| **`R`** | Toggle `ABC` ↔ `SYM` keyboard page |

**If it hangs, panics, or the screens stay dark:** watch the 3DS
**notification LED** (right hinge). Solid colours are boot stages; **blinking**
always means something went wrong (or, yellow, that the loader took the SD
card back to save logs):

| LED | Meaning |
|---|---|
| **Red, fast blink (2×/s)** | **Kernel panic** (any boot mode; set by the kernel's panic handler with a polled I2C write, or by the ARM9 watcher on seamless boots). Logs: `kmsg.log` if the SD was mounted, else `/linux/boot_trace.txt` (seamless). |
| **Orange, slow blink (every 2 s)** | **Kernel oops** (a bug, the system may still run or hang soon). A later panic switches it to the red blink. |
| **Yellow, slow blink (every 2 s)** | *Seamless only:* Linux could not mount the SD card and gave it back to the ARM9 loader, which keeps writing the kernel log to `/linux/boot_trace.txt` (about once a second). Wait ~30 s before holding POWER. |
| Off, and the console does nothing | a hang with no panic (e.g. after `echo freeze > /sys/power/state`). With `HANG_PANIC=1` in `config.txt` soft lockups / hung tasks become panics (red blink). |
| *Solid colours, in boot order:* | |
| Off (no flash) | Failed before `firm_linux_loader` ARM9 entry (Luma/wrapper stage) |
| **Blue** | ARM9 entered; waiting for ARM11 GIC/SMP/L2C/LCD init |
| **Cyan** | ARM11 ready (`SYNC_FB_RDY`); I2C LCD + backlight init finished |
| **Magenta** | ARM11 timed out (~4 s); ARM9 still mounts SD to log `ERR_A11_TIMEOUT` |
| **Yellow** | SD mounted; reading `zImage` / DTB / `initramfs` / `arm9linuxfw` |
| **Green** | Handoff to Linux (`06_HANDOFF_LINUX`) |
| **Red** | Loader file/SD error (details saved in `/linux/boot_trace.txt`) |
| *Seamless boots only, after Green:* | |
| **Violet** | kernel decompressor running |
| **White** | kernel entered (`head.S`, MMU still off) |
| **Orange** | early kernel setup (memory, console, IRQs) |
| **Sky blue** | devices being created (`init_machine`) |
| **Pink** | `late_initcall`, almost at userspace |
| **Light blue / white** | userspace is running (`/init`, then `S05sd`) |
| **Mint** | userspace asked for the SD card: trace saved, ARM9 releases the card |
| **Green** again | SD card handed to Linux; turns off when `S05sd` has mounted it |
| *any boot, after the SD is mounted:* | |
| Off | normal: Linux is running (the panic / oops blinks above override this) |

The loader's solid **Red** (file/SD error) never blinks, so it can't be
confused with a kernel panic.

`HANG_PANIC=1` (off by default, add it to `/linux/config.txt` yourself):
`S05sd` sets `kernel.softlockup_panic` and `kernel.hung_task_panic`, so a CPU
stuck for ~20 s or a task blocked for 120 s panics (red blink) instead of
hanging silently. Useful for `echo freeze > /sys/power/state`-style hangs
(sleep itself is still not supported).

On seamless boots (v0.4.1+) the ARM9 loader keeps recording the kernel's
progress and its **whole log** (24 KiB, full log level) to
`/linux/boot_trace.txt` until userspace asks for the SD card (`S05sd`), so
even a hang with garbled screens leaves a trace, and the trace shows whether
userspace was reached (`/init` writes stage `0x80`, `S05sd` `0x81`). Since
v0.4.2 the ARM9 also stays in a *phase 2* after the hand-over: if `S05sd`
cannot mount the card (stage `0x8F`) the kernel gives it back and the ARM9
writes the log again every second (yellow blink); if the kernel panics it
writes a final copy (red blink). Stages `0x82` (card found) / `0x83`
(mounted) / `0x8E` (no card device) are the new `S05sd` breadcrumbs. The
kernel log is also printed on the top screen until then, which shows at a
glance whether the top screen works.

Wait ~1 minute, note the **last LED colour** and take a photo of both screens,
then hold **POWER** for 5 seconds. Power on normally back to HOME and open
**linux3ds-enhanced**: it restores/removes `/luma/agb.firm` and **decodes the
trace** into `/linux/logs/boot_trace_last.txt` (also the *boot trace* tab
under *Tools → View Last Boot Log*, and a summary line in
`/linux/logs/launcher.log`). A later `START+POWER` boot no longer overwrites
the seamless data (it has its own slot in the file).

### 6. Web browser (Browser mode, NetSurf)

Set *Boot* tab → **Start Screen = Web browser** (writes `UI_MODE=browser` to
`/linux/config.txt`), or type **`browser`** (optionally `browser <URL>`) at
the console. The browser and its fonts live in `/linux/desktop.sqfs`
(7.9 MB). It is mounted read-only from the SD card and laid over `/usr`
only when needed, so the RAM-loaded initramfs stays ~3.6 MB.

* Top screen: NetSurf at 400x240 (each pixel doubled to fill the 800x240
  wide-mode panel). Home page: `BROWSER_HOME` in `config.txt`
  (default DuckDuckGo Lite). JavaScript is off (speed/RAM).
* NetSurf itself is unpatched (only our libnsfb Linux surface for the
  screen); its input is plain keyboard + mouse:
  * **circle pad = mouse** (`ctr-mouse`, a uinput mouse): **A** left click
    (hold to drag), **B** right click, **X / Y** scroll wheel,
    **L + circle pad** scroll in any direction.
  * **Bottom screen = keyboard** (`ctr-osk`). Back = NetSurf's toolbar back
    arrow (or the right-click menu).
  * **Trackpad (optional):** tap **Pad** on the keyboard or press **SELECT**:
    drag = move the pointer, tap = click, right strip = scroll, buttons
    Left / Right / Keyboard at the bottom. SELECT (or Keyboard) goes back.
  * **D-pad** arrow keys, **SELECT+START** quits back to the console.
* WiFi connects quietly in the background in Browser mode (no test output).
* RAM (QEMU, ARM11 MPCore, 256 MB): NetSurf ~11 MB RSS (2 MB anonymous),
  ~20 MB more page cache from the squashfs. Fits easily on New 3DS; Old
  3DS (128 MB) should also fit but is untested.

![Browser in QEMU](screenshots/browser-qemu.png)
![Trackpad](screenshots/osk-pad.png)

### 7. Desktop (Xfce or IceWM, New 3DS / New 2DS only)

Set *Boot* tab → **Start Screen = Desktop (XFCE)** or **Desktop (IceWM)**
(writes `UI_MODE=xfce` / `UI_MODE=icewm`), or type `desktop` /
`desktop icewm` at the console. Both sessions live in `/linux/xfce.sqfs`
(X server, GTK 3, Xfce 4.20, IceWM 4.1, Thunar, xterm, about 23 MB) and are
mounted read-only over `/usr` together with `/linux/desktop.sqfs` only
while the desktop runs.

* **How it is drawn:** X runs on Xvfb at **400x240**, the real shape of the
  top screen. `ctr-xbridge` copies only what changed to the top screen,
  rotated, with every pixel doubled for the 800x240 wide mode. Xorg's fbdev
  driver cannot do that doubling, so with it everything would be squashed
  to half width.
* **Xfce:** one 20 px panel at the bottom (apps menu, terminal, files,
  browser, window list, clock, exit), Home/File System icons, compositor
  off, no thumbnails, 7 pt DejaVu fonts, compact GTK theme.
* **IceWM:** the lighter session: taskbar with start menu (terminal, files,
  browser, exit), same fonts and GTK theme.
* **Controls (both), same as the browser:**
  * **circle pad = mouse**: **A** left click (hold to drag), **B** right
    click, **X / Y** wheel, **L + circle pad** scroll
  * bottom screen = **keyboard**; **Pad** key or **SELECT** = trackpad
    (drag = move, tap = click, right strip = scroll)
  * **D-pad** arrow keys, **START** opens the apps menu
  * **POWER** (short press) = Power dialog; **Shut down...** in the menu too
  * **SELECT+START** (or "Exit desktop") goes back to the console
* **Web browser** on the desktop: the same NetSurf as Browser mode, in a
  window (libnsfb's X surface).
* Your desktop settings are saved to `/linux/desktop-config.tar` when you
  leave. Delete it, or set `DESKTOP_RESET=1` in `config.txt`, to get the
  defaults back.
* **Old 3DS / 2DS (128 MB):** the desktop refuses to start and opens the
  web browser instead (the launcher also warns). `DESKTOP_FORCE=1` in
  `config.txt` overrides this, at your own risk.
* Logs: `/linux/logs/NNN/desktop.log`, `xvfb.log` and
  `desktop-mem-xfce.txt` / `desktop-mem-icewm.txt` (RAM 45 s after start).

![Xfce in QEMU, 400x240](screenshots/xfce-desktop.png)
![Xfce with Thunar](screenshots/xfce-thunar.png)
![IceWM](screenshots/icewm-desktop.png)
![IceWM with NetSurf](screenshots/icewm-browser.png)

### Desktop test for this build

1. Install the CIA and open the launcher once (it copies `xfce.sqfs`).
2. *Boot* tab: **Start Screen = Desktop (XFCE)**, **Boot Mode = Shell**,
   then boot with `START+POWER` → `linux3ds_enhanced` (seamless BOOT LINUX
   is not working yet).
3. Wait up to ~2 minutes. Check: does the desktop show with the panel at
   the bottom and correct proportions (round icons look round)? Circle pad
   pointer, A/B clicks, keyboard typing into Terminal, Pad trackpad, START
   menu, browser, POWER short press (dialog, then Cancel).
4. SELECT+START back to the console, then `desktop icewm` and repeat.
5. Send back `/linux/logs/NNN/` (`desktop.log`, `xvfb.log`,
   `desktop-mem-*.txt`) and a photo of each desktop.

### Test steps for Distro Picker, Alpine Linux & `l3ds-desktop` (`distro-picker`)

Please run these in order on real hardware (New 3DS XL, and Old 3DS if available).
Keep using **`START+POWER` → `linux3ds_enhanced`** to boot Linux (seamless boot
is untouched on this branch).

#### 1. Minimal offline regression test (WiFi OFF)

1. Turn the 3DS wireless switch / WiFi **OFF** (or disconnect from WiFi).
2. Install the new `linux3ds-enhanced.cia` with FBI and launch **linux3ds-enhanced**.
3. Let automatic setup run (installs SD files, `linux/cacert.pem`, and the signed
   local 3DS APK repo `linux/l3ds-repo/`).
4. On first run (or via *Boot → Linux Distro* / *Tools → Distro Picker*), check
   that the **Distro Picker** shows **only two options** with SD space, actual SD
   free space, RAM, Old/New 3DS support, and download size:
   * `Minimal (Buildroot)` — `0 MB (offline)`
   * `Alpine Linux` — `~8 MB (HTTPS)`, `~1.1 GB (1024 MB ext4)`
   *(If you previously had `alpine-icewm` or `alpine-xfce` saved in `launcher.ini`,
   verify it loads cleanly as `Alpine Linux` without crashing.)*
5. Press **A** on **Minimal (Buildroot)** (or **B** to skip). Confirm it finishes
   immediately with **no network required**.
6. Power off, hold **START + POWER** → `linux3ds_enhanced`. Confirm Minimal boots
   identically to v0.4.2, then run `bye`.

#### 2. Alpine Linux download (~8 MB) & first-boot shell login

1. Turn 3DS WiFi **ON** and confirm the console date/time in System Settings is
   reasonably accurate (TLS certificate verification checks cert validity dates).
2. Open **linux3ds-enhanced** → *Boot* → **Linux Distro** (or *Tools* → **Distro Picker**).
3. Select **Alpine Linux** (`~8 MB`, `1024 MB` ext4 image) and press **A**.
   * Check the live progress screen (step 1/5 → 5/5, MB progress, speed KB/s).
   * *(Optional resume check:)* mid-download, press **B** (*Cancel & Pause*), verify
     the picker reports a partial download, then press **A** to resume to completion.
   * Confirm the completion dialog says *"Alpine Ready for First Boot!"*.
   * *(If you already had a 512 MB `/linux/alpine/rootfs.img` from an earlier test,
     you can either press **X** to Re-download Fresh for a 1024 MB image, or boot
     your existing image and grow it later with `l3ds-desktop grow 1024`.)*
4. Power off, hold **START + POWER** → `linux3ds_enhanced`.
5. Watch the top screen during first-boot provisioning (~1–2 min):
   * Verifies `SHA256SUMS` of all staged files and bundled `l3ds-repo`.
   * Allocates & formats `/linux/alpine/rootfs.img` (1024 MiB ext4 — no SD repartitioning).
   * Runs `apk add --no-network` with Alpine + `linux3ds@local.rsa.pub` RSA signatures.
   * `switch_root`s directly into Alpine Linux OpenRC!
6. Log in as **`root`** (no password on local console). Confirm the login notice prints:
   ```text
   Want a desktop? Run: l3ds-desktop xfce   (or: l3ds-desktop icewm)
   ```
7. Connect WiFi if not already connected in the background, and verify Alpine base & clock:
   ```sh
   wifi status                       # or: wifi up
   date && l3ds-clock status         # expect accurate UTC time (no longer 1h ahead!) + NTP synced
   cat /etc/alpine-release           # expect 3.25.x
   uname -a                          # expect Linux 3ds 7.3.7-... armv6l
   df -h / /mnt/sd                   # / on /dev/loop0 (ext4), /mnt/sd on vfat
   rc-status                         # l3ds-sd, l3ds-osk, l3ds-powerd, l3ds-wifi, l3ds-ssh
   apk info | grep linux3ds          # linux3ds-base, linux3ds-kernel-modules, linux3ds-osk
   l3ds-desktop status               # shows "none (shell only)", RAM, image free space
   free -m                           # note idle RAM
   ```
   *(Optional timezone test: `l3ds-clock tz uk` sets UK GMT/BST auto-DST while keeping
   Linux's internal clock in UTC; `l3ds-clock tz reset` returns to UTC.)*

#### 3. Install IceWM desktop inside Alpine (`l3ds-desktop icewm`) & reboot into desktop (New 3DS / New 2DS XL)

1. From the Alpine shell (with WiFi connected), run:
   ```sh
   l3ds-desktop icewm
   ```
   * Confirm it prints RAM, rootfs free space, and estimated download (~118 MB) /
     installed (~312 MB) sizes before installing.
   * *(If your image is an older/smaller image without enough free space, follow
     its prompt to run `l3ds-desktop grow 1024`, reboot with `home` → `START+POWER`,
     then re-run `l3ds-desktop icewm`.)*
   * Watch `apk` download and verify packages over Linux WiFi (RSA signatures ON;
     if WiFi drops mid-way, reconnect with `wifi up` and re-run `l3ds-desktop icewm`).
2. When installation finishes, verify:
   ```sh
   l3ds-desktop status               # Boot desktop: icewm; Login notice: hidden
   apk update && apk upgrade --simulate   # must NOT remove any linux3ds-* package
   ```
3. Type **`home`** (cleanly syncs ext4 + SD and reboots to HOME Menu).
4. Power off and boot **`START + POWER` → `linux3ds_enhanced`**.
5. Confirm Alpine boots straight into the **IceWM desktop** automatically:
   * 400×240 aspect ratio via `ctr-xbridge`, `ctr-mouse` circle pad pointer,
     `ctr-osk` keyboard & Pad trackpad, NetSurf window, terminal, `free -m`.
   * Short press of **POWER** opens the Power dialog (`l3ds-power-dialog`).
   * **SELECT+START** returns cleanly to the Alpine shell (and logging in again
     no longer shows the "Want a desktop?" notice).
6. *(Optional)* Test switching to XFCE (`l3ds-desktop xfce`, New 3DS only) or
   removing the desktop back to shell-only (`l3ds-desktop remove` — confirm the
   login notice returns and `df -h /` reclaims ~310 MB), then `bye` to shut down.

#### 4. Cleanup / Switching back to Minimal

1. Open **linux3ds-enhanced** → *Distro Picker* → select **Minimal (Buildroot)**
   and press **A** to switch back without deleting your Alpine image, **or**
   highlight **Alpine Linux** and press **X** (*Remove*) to delete
   `/linux/alpine/rootfs.img` and reclaim SD space.

---

### Test steps for v0.4.2 (please do in this order)

Seamless boot is still marked **not working**. v0.4.2 fixes what the v0.4.1
trace proved (CPU1: the loader's diagnostics block overwrote Horizon's
core-1 park code, so core 1 never got the start signal; WiFi: Horizon had
powered the chip off) and replaces the screen bring-up with open_agb_firm's
exact order, with read-backs of every step so the next trace says where it
fails.

1. **Chainload first (must be unchanged):** install the new CIA with FBI,
   open **linux3ds-enhanced** once (updates the SD files), power off, hold
   **START** + **POWER**, pick `linux3ds_enhanced`. Check the console and
   WiFi come up as before. Type `cat /sys/devices/system/cpu/online` (expect
   `0-3`), then `bye`.
2. **NWM re-dump test:** open the launcher → *Tools* → **Dump NWM Firmware**.
   Because you already have a working `nwm.app` (from GodMode9), the launcher
   now writes its own dump to `/linux/nwm-launcher.app` and compares it with
   yours. The dialog says **MATCH** or **MISMATCH**; the full sha256 lines are
   in `/linux/logs/launcher.log` (`tools: existing nwm.app ... fw=` and
   `tools: dumped NWM ... fw=... compare-with-nwm.app=...`). Your `nwm.app`
   is never replaced. On a PC you can also run
   `sha256sum nwm.app nwm-launcher.app` (the files can differ in header and
   compression even when the firmware matches; the `fw=` hash is the one that
   counts). If it fails, the log has one `nwm:` line per step with the decoded
   error.
3. **Seamless test run:** *Boot* tab: **Start Screen = Console**, **Boot Mode =
   Shell**. Tap **BOOT LINUX**, confirm **Test boot anyway**. Watch the LED and
   both screens for ~1 minute (see the LED table above; note any blinking).
4. Hold POWER to turn off if it hung. Power on normally, open the launcher
   once (it decodes the trace), then send back:
   * `/linux/boot_trace.txt` (the raw trace, most important) and
     `/linux/logs/boot_trace_last.txt`
   * `/linux/logs/launcher.log`
   * the newest `/linux/logs/NNN/` folder if one was created
   * `/linux/nwm-launcher.app` is **not** needed (it is your console's
     firmware); just the MATCH/MISMATCH result
   * the LED colour (solid or blinking) and a photo of both screens
5. If the console came up on the seamless boot: `cat /sys/devices/system/cpu/online`
   and `dmesg | grep -E 'ctr-(lcd|wifi)|CPU1'`, photo please.

You can copy the files with a PC, or over WiFi with **ftpd** (open ftpd on the
3DS, connect your FTP client to the address it shows, go to `/linux`).

### Test steps for the 3D HOME Menu banner (branch `banner-3d`)

History: the first test CIA, `linux3ds-enhanced-banner3d.cia`, **crashed the
HOME Menu** of a New 3DS XL (2026-12-10) because its texture data was not
0x80-aligned (see `launcher/banner/README.md`). The fixed
`linux3ds-enhanced-banner3d-fix.cia` (spinning Tux) **worked** on that New
3DS XL (2026-12-13). The current test CIA,
`linux3ds-enhanced-banner3d-tuxsvg.cia`, is v0.4.2 with only the HOME Menu
banner changed (same code, same romfs): a new Tux made from the official
logo, swaying instead of spinning. It keeps the same structure and the
aligned texture, but it is a new model and a new animation, so test it like
this:

1. The HOME Menu caches banners: in FBI → *Titles*, select
   **linux3ds-enhanced** → *Delete Title* first (your SD files under
   `/linux` stay), then install `linux3ds-enhanced-banner3d-tuxsvg.cia` with
   FBI. Leave FBI with HOME; don't highlight the new icon yet.
2. Select **linux3ds-enhanced** on the HOME Menu. Expected: the chime plays
   once and the top screen shows the Tux logo as a puffy 3D Tux, **facing
   you** and swaying gently left and right (about 35 degrees each way, once
   every 7 s) with a little bob, over and over without a jump; nothing black
   or flickering; with the 3D slider up he stands out a little. The HOME Menu
   turns every banner by itself (once every 10 s) and the banner turns him
   back at the same rate: if he slowly drifts round instead of staying
   facing you, please say so (it is harmless, only the look).
3. Move the cursor off and back on it several times, open and close the
   launcher, suspend/close it with HOME. The HOME Menu must never freeze or
   crash. Report what you see (photo or video please).

**If the HOME Menu freezes or crashes** (or Luma shows an exception screen):

1. Hold POWER ~10 s to switch off.
2. Power on, holding the D-pad (left or right) as the HOME Menu appears so
   the cursor moves off linux3ds-enhanced before its banner loads. If it still
   starts on it and crashes, power on once without the SD card (the cursor
   moves to a built-in app), switch off, put the SD card back.
3. Open **FBI** from another icon (or from the Homebrew Launcher), *Titles* →
   **linux3ds-enhanced** → *Delete Title*, then install the normal
   `linux3ds-enhanced.cia` (v0.4.2 release, flat banner) again. Other ways to
   remove it: System Settings → *Data Management* → *Nintendo 3DS* →
   *Software* → linux3ds-enhanced → *Delete*; or GodMode9 (hold START at
   power-on, pick GodMode9) → HOME → *Title manager* → *[A:] SD CARD* → linux3ds-enhanced
   (`000400000F4C3300`) → *Manage title...* → uninstall.
4. A CIA with the old flat banner is one build flag away:
   `make -C launcher cia BANNER=static`.

---

## Option B: Manual SD fallback (`linux3ds-enhanced-sd.zip`)

### 1. Copy the files

Extract `linux3ds-enhanced-sd.zip` to the **root** of the SD card:

```
/luma/payloads/linux3ds_enhanced.firm     the Linux loader (a Luma payload)
/linux/zImage                         Linux 7.3.7 kernel
/linux/nintendo3ds_ktr.dtb            device tree, New 3DS
/linux/nintendo3ds_ctr.dtb            device tree, Old 3DS
/linux/arm9linuxfw.bin                ARM9 helper (with the NAND guard)
/linux/initramfs.cpio.gz              root filesystem (in RAM)
/linux/desktop.sqfs                   web browser + fonts (only mounted in Browser/Desktop mode)
/linux/xfce.sqfs                      X, GTK, Xfce and IceWM (only mounted in Desktop mode)
/linux/config.txt                     settings
/linux/wpa_supplicant.conf.example    WiFi settings template
/linux/BUILD-INFO.txt                 versions + checksums
/gm9/scripts/linux3ds_dump_nwm.gm9    GodMode9 NWM dump script
/README-linux3ds-enhanced.txt             this file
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
2. Power off, hold **START** + **POWER**, and pick **`linux3ds_enhanced`**.

---

## Reading the logs

Logs live under `/linux/logs/NNN/` (`/linux/logs/latest.txt` names the newest
folder). You can browse them right inside the **linux3ds-enhanced** launcher (*Tools → View
Last Boot Log*), or copy them over FTP / PC:

| file | contents |
|---|---|
| `summary.txt` | one line per test step (see table below) |
| `wifi.log` | everything `wifi-test` did and printed |
| `kmsg.log` | full kernel log incl. `ath6kl` / SDIO debug output |
| `wpa_supplicant.log` | `wpa_supplicant` debug output (no keys/passwords) |
| `monitor.log` | once-a-minute link status after the test completes |
| `agb_cleanup.log` | `/luma/agb.firm` backup-restore / cleanup outcome on boot |
| `boot_trace.txt` | snapshot of the loader's `/linux/boot_trace.txt` breadcrumbs (56 sectors: latest, seamless, chainload, kernel watcher, kernel log ring) |
| `boot_info.txt` | `boot=seamless` or `chainload`, kernel stage, CPUs online, uptime when the SD card was mounted |
| `power.log` | power button presses and what was done |
| `clock.log` | early-boot Horizon RTC offset adjustment, timezone, and NTP sync results |
| `../boot_trace_last.txt` | the same, decoded by the launcher |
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

- [ ] **Distro Picker, Alpine Linux & `l3ds-desktop`:**
  - [ ] Minimal works offline with WiFi OFF and boots identically to v0.4.2.
  - [ ] Distro Picker shows only Minimal and Alpine with SD space / actual SD free / RAM / download size.
  - [ ] Alpine (~8 MB) HTTPS download + TLS/SHA-256/RSA verification succeeded.
  - [ ] First-boot ext4 provisioning created `/linux/alpine/rootfs.img` and booted Alpine shell with the `l3ds-desktop` login notice.
  - [ ] WiFi connected inside Alpine (`wifi status` / `wifi up`) and `l3ds-desktop icewm` installed packages cleanly with RSA checks enabled.
  - [ ] Reboot (`home` → `START+POWER`) booted straight into the IceWM desktop (`ctr-xbridge`, `ctr-mouse`, `ctr-osk`, `ctr-powerd` dialog) and login notice was hidden.
  - [ ] `apk update && apk upgrade --simulate` keeps all `linux3ds-*` packages intact.
  - [ ] *(Optional)* `l3ds-desktop remove` returned cleanly to shell-only and restored the login notice; `bye` shut down cleanly.
- [ ] Console model and exact Luma3DS version (shown in launcher header).
- [ ] Did `linux3ds-enhanced.cia` install cleanly in FBI and show the icon + banner?
- [ ] Did first-run auto-setup succeed?
  - [ ] SD files installed?
  - [ ] Automatic read-only **NWM dump** worked (or what hex `code=`/`exh=` error)?
  - [ ] *Tools → Dump NWM Firmware* re-dump: **MATCH** with the GodMode9 `nwm.app`?
  - [ ] Automatic **3DS WiFi slot import** picked up your slot(s) + country code?
- [ ] Did `START+POWER` → `linux3ds_enhanced` boot as before (all 4 cores)?
- [ ] Seamless **BOOT LINUX** test run (not working yet): screens? LED
      (solid/blinking, colour)? `/linux/boot_trace.txt` sent?
- [ ] Did `/luma/agb.firm` auto-remove/restore after booting Linux?
- [ ] Did typing `home` cleanly reboot back to the 3DS HOME Menu?
- [ ] Zip of `/linux/logs/NNN/` + `/linux/logs/launcher.log` (and a photo of the
      top screen if it hung/panicked).
- [ ] Browser mode: did NetSurf come up on the top screen? Circle pad
      pointer, A click, B right click, X/Y scroll, L + circle pad scroll,
      keyboard typing, Pad / SELECT trackpad, SELECT+START quit? Did a real
      web page load over WiFi (HTTPS)? Send `/linux/logs/NNN/browser.log`.
- [ ] Desktop mode (New 3DS): did Xfce and IceWM come up with the right
      proportions? Circle pad pointer, keyboard, trackpad, START menu,
      terminal typing, NetSurf window, SELECT+START back to the console?
      Send `desktop.log`, `xvfb.log`, `desktop-mem-*.txt`.
- [ ] POWER short press: console/browser powers off cleanly (SD unmounted,
      no "Volume was not properly unmounted" next boot); desktop shows the
      Power dialog; holding POWER still forces it off.
- [ ] If SSH worked: `iw dev wlan0 link`, `ping -c 50 <router-ip>`, and rough
      throughput (`ssh root@<ip> 'dd if=/dev/zero bs=1k count=4096' | pv > /dev/null`).
