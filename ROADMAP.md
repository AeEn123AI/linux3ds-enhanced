# ROADMAP (later phases, not done in this job)

## 0. Immediately after the first hardware test

* Read Alfie's `/linux/logs/NNN/` and fix whatever the N3DS needs: SDIO
  timing, IRQ storms, firmware upload, WMI connect quirks.
* If the 3DS machine code itself misbehaves on 7.3.7 but not on 7.2, bisect
  against the 7.2 tree (same commits, see `scripts/fetch-sources.sh`).
* Upstream useful bits to Peugeot205GTI/linux-3DS / firm_linux_loader /
  arm9linuxfw: the NAND guard patches, the out-of-tree build fix, ctr_sdhc
  `debug_host`, the read-only loader, the on-device firmware extractor.
* Kernel releases: 7.3 will go EOL soon after 7.4 ships. The 3DS commits
  cherry-picked onto v7.3.7 without a single conflict, so moving to 7.4 (or
  to the 2026 LTS, once announced) should be cheap: re-run the cherry-pick
  in `fetch-sources.sh` with a new `STABLE_TAG`.
* Corgi3DS experiment (optional): it HLE-emulates the AR6014's BMI and a few
  HTC/WMI commands. With Alfie's own boot9/boot11/NAND/SD images it might
  show the loader, the kernel boot and SDIO/BMI on a PC. It would need
  stubs for the WMI commands ath6kl sends after BMI_DONE.

## 0b. Seamless boot status (v0.4.2, 2026-12-08): NOT WORKING

Marked "not working, use START+POWER" in the launcher, README, HW_TEST
and release notes until Alfie confirms it on hardware (then set
`L3DS_SEAMLESS_WORKING 1` in `launcher/include/ui.h` and drop the
warnings).

* v0.3.0 / v0.4.1 on Alfie's N3DS XL: kernel runs to userspace, top
  screen black, bottom screen noise, CPU1 failed to come online, nothing
  mounted after stage 0x81.
* **CPU1, root cause found (v0.4.2):** Horizon's Kernel11 firmlaunch parks
  core 1 in a stub at `0x1FFFFE00` (MMU off) that waits for an SGI and then
  jumps to `*0x1FFFFFDC`. The loader's diagnostics block lived at
  `0x1FFFFE00` and overwrote that stub, so core 1 never started. Moved to
  `0x1FFFFD00`; the loader now sends SGI 1 to core 1 (retried) and the
  kernel retries once more in `platsmp.c` if core 1 never checked in.
* **WiFi on seamless (v0.4.2):** NWM had powered the AR6014 down; the
  kernel now re-powers it (CFG11 WiFi block, SDIO select, Atheros reset) on
  seamless boots only. Chainload boots are untouched (only logged).
* **Screens (open):** v0.4.2 uses libn3ds/open_agb_firm's `GFX_init`
  order (GPU reset via PDN, LCD reset + sync, LCD I2C init with revision
  check, MCU power-on, wait for the MCU "LCD on" / backlight events, then
  backlight), retries once, and records every read-back in the trace
  (`panels:`/`in:` lines, PDC read counters, VRAM bank write test). The next
  trace should say whether the PDCs are scanning, VRAM is alive, and which
  LCD step failed.
* **SD after the hand-off (open):** new `S05sd` stages 0x82/0x83/0x8E/0x8F;
  on a mount failure the kernel gives the card back and the ARM9 keeps
  writing the log (yellow blink).

## 1. Userspace on-screen keyboard (replace the in-kernel one)

The current keyboard lives in the touchscreen driver
(`drivers/platform/nintendo3ds/tsc/touch.c`) and draws tiny keys with a
10x18 font.

* Strip the kernel keyboard down to a plain touchscreen + circle-pad input
  device (`EV_ABS`), and keep the in-kernel one only as an emergency
  fallback (boot param).
* A userspace daemon owns the bottom screen (`/dev/fb1` or the bottom part of
  a DRM/fbdev buffer) and emits keys through **uinput**.
* **Fancy, big keys:** use the full 320x240 bottom screen. 5 rows of large
  keys, layers (letters / numbers+symbols / F-keys+navigation), sticky
  modifiers (Ctrl, Alt, Shift, Super) with visible latched state,
  key-repeat, and haptic-like visual feedback.
* Port the **adaptive hitbox model** from `~/3ds-cyberdeck/host/kbdlayout.c`.
  Keys are drawn at fixed size, but touch targets grow or shrink with the
  predicted probability of the next character (`kl_growth`, `kl_pick`: d/g
  scoring, a 60% core that always types the drawn key, growth clamped to
  0.6..1.6).
* Prediction source for a terminal: shell-aware. A model over the user's
  `~/.ash_history`/`~/.bash_history`, the commands in `$PATH`, file names in
  the current directory, plus a small n-gram for English. A suggestion strip
  above the keys (tap to complete).
* Physical buttons as shortcuts: D-pad = arrows, L/R = Shift/Ctrl latch,
  X = Tab, Y = Esc, START = Enter, SELECT = layer switch.

## 2. Seamless boot (launch from the HOME menu)

* Today: hold START at power-on, then pick from the Luma chainloader menu.
* Goal: a HOME-menu title that boots Linux, the way TWL_FIRM / open_agb_firm
  are launched. Options to study:
  * a small 3DSX/CIA that asks Luma to chainload a FIRM (Luma's
    "firmlaunch" of a payload from the HOME menu), like the
    [open_agb_firm](https://github.com/profi200/open_agb_firm) launcher flow;
  * reboot into the payload via `PXIPM`/`ns` with Luma's chainload
    extension.
* Must keep: no FIRM partition writes, payload stays on SD, power off =
  back to stock.

## 3. More hardware

* Both screens: a proper DRM driver for the 3DS GPU/LCD (PDC) with top and
  bottom as two CRTCs. The 3D (parallax barrier) top screen in 800x240 mode
  is already used by the tree; stereo output would need userspace support.
* Buttons/touch/circle pad: done in kernel; add C-stick/ZL/ZR (New 3DS,
  via the IR/QTM MCU bus) and the gyro on N3DS.
* Audio: the CODEC (TSC2117-like on SPI) plus DSP. Needs a CDC/I2S driver
  and probably the DSP firmware (again from the user's own console only).
* WiFi follow-ups: power save, suspend, AP mode (Type4 firmware supports
  "special AP mode"), and the 3DS-local multiplayer modes (research only).
* Camera, NFC (N3DS), IR (sc16is750 already present).
* Battery and charging: already present via the MCU charger; add fuel gauge
  calibration.

## 4. Full desktop environment

Status (2026-12-06, v0.4.0): **built, QEMU-tested, not yet tried on a 3DS.**
Two sessions, both picked in the launcher (*Start Screen*):

* **Desktop (XFCE):** Xfce 4.20 (xfwm4 without compositor, xfce4-panel,
  xfdesktop, Thunar, xfsettingsd/xfconf, xterm), compact GTK theme.
* **Desktop (IceWM):** IceWM 4.1 with the same apps.

How it works and why:

* **Xvfb + `ctr-xbridge`, not Xorg + `xf86-video-fbdev`.** The top screen
  runs in the 800x240 wide mode, whose pixels are half as wide as tall.
  Xorg's fbdev driver can rotate but cannot scale, and GTK/Xft cannot
  scale one axis, so everything would be squashed to half width (DPI tricks
  only change both axes). So X runs at **400x240**, the real shape of the
  screen, and the bridge copies only damaged rectangles (XDAMAGE) to
  `/dev/fb0`, rotated and with every pixel doubled. Input goes in through
  XTEST (touch = absolute pointer, circle pad, buttons, ctr-osk keyboard).
  Xfbdev/kdrive is gone upstream since xorg-server 1.20.
* Files: `/linux/xfce.sqfs` (23.6 MB xz: X server, GTK 3, Xfce, IceWM,
  icons pruned to 16..32 px), mounted over `/usr` on top of
  `/linux/desktop.sqfs` (browser, 8.0 MB) only in desktop mode. The
  initramfs is unchanged (3.6 MB).
* NetSurf on the desktop is the same `netsurf-fb` binary using libnsfb's
  X (xcb) surface in a window (no GTK NetSurf build needed).

Measured in QEMU realview-eb-mpcore, 2 x ARM11, 256 MB (like a New 3DS),
`free` "used" (the console alone is ~8 MB; squashfs page cache comes on top
but is reclaimable):

| | idle | + terminal + Thunar | + NetSurf window | available after |
|---|---|---|---|---|
| Xfce  | 30 MB | 36 MB | 39 MB | 194 MB |
| IceWM | 17 MB | 25 MB | 28 MB | 205 MB |

Startup to an idle screen in QEMU (emulated CPU, so only a relative
number): Xfce ~69 s, IceWM ~8 s. Real hardware should be faster but is
unmeasured.

* **Old 3DS (128 MB):** the desktop refuses to start (RAM check), opens the
  browser instead; the launcher warns. Probably workable with IceWM + zram,
  untested (`DESKTOP_FORCE=1`).
* Next: test on hardware; tune xfwm4/IceWM sizes from photos; persist
  `$HOME` on the SD card; a small WiFi picker (wpa_cli) for the panel;
  maybe `simpledrm` + a wlroots compositor later (would need the same 2x
  scaling as an output transform).
* Later: a real root filesystem on a second SD partition (Void Linux or a
  buildroot image) for installing more software.

## 4b. Input (v0.4.1)

* Done: circle pad mouse (`ctr-mouse`, uinput), trackpad mode in ctr-osk
  (second uinput mouse), NetSurf input made generic (no patch), POWER short
  press = clean shutdown / desktop dialog (`ctr-powerd`).
* Next: C-stick / ZL / ZR (New 3DS) need a kernel driver for the IR/QTM MCU
  bus; then C-stick = scroll, ZL/ZR = back/forward (BTN_SIDE/BTN_EXTRA).

## 5. Safety work that should stay with every phase

* Keep `scripts/check-safety.sh` in every build. Any new driver that needs
  the ARM9 (e.g. PXI for crypto) must add an explicit, reviewed range to the
  arm9linuxfw allow list. **Never** the SD/MMC controllers, NDMA/XDMA,
  `CFG9_SDMMCCTL` or the OTP/boot ROM lock registers.
* If a root filesystem on SD is added: always `sync`/umount before power-off.
  The power-button handler (`ctr-powerd` -> `power-button` -> `bye`) does
  that already for the FAT partition.

## 6. Ideas parking lot (Alfie, 2026-12-05, not started)

* Run normal 3DS software inside Linux, Azahar style: HLE the Horizon
  kernel and system services in userspace (or port Azahar itself). Needs the
  PICA200 GPU access question from the stereo/Mesa notes answered first.
  Native ARM11 code could in theory run directly (same CPU), so it would be
  more like a Horizon compatibility layer than a full emulator. Very much a
  "later, for fun" item.

## 7. 3D slider / stereo top screen (Alfie, 2026-12-05, low priority, not started)

The top LCD has a parallax barrier; the loader already runs it in 800x240
"wide mode", and the PDC has separate left/right framebuffer address
registers (`0x10400468/46C` left, `0x10400494/498` right) plus the 3D enable
bit in the format register. The 3D slider position is readable from the MCU (3dbrew lists it as an
MCU I2C register; verify before use) and the barrier is switched via the
LCD controller.

* **Kernel interface:** expose left and right top framebuffers separately
  (e.g. `fb0` = left 400x240, `fb2` = right 400x240, or one 800x240 side-by-
  side fb), a sysfs/ioctl knob to switch the parallax barrier + PDC stereo
  mode, and the slider position as an input `ABS_*` axis or sysfs value.
  A DRM driver (top screen as a CRTC with two planes) would be the clean way.
* **Userspace:** stereo needs userspace support. Options: SDL/DRM apps that
  render side-by-side and let the kernel split it; a small compositor flag;
  NetSurf/other fb apps stay 2D. There is **no Mesa driver for the PICA200
  GPU**, so any 3D is software GL (llvmpipe/softpipe are too heavy for
  ARM11; TinyGL-style software renderers are the realistic choice), and a
  Mesa patch would only be about presenting stereo pairs, not acceleration.
* Keep 2D the default; stereo only when an app asks for it.

## 8. GPU (PICA200) acceleration (Alfie, 2026-12-08, docs only, not started)

Today everything is drawn by the CPU into the `/dev/fb*` framebuffers. The
PICA200 has a programmable vertex stage (vertex and geometry shaders) but a
fixed-function fragment stage ([Wikipedia](https://en.wikipedia.org/wiki/PICA200)),
where fragments go through texture-environment combiner stages, six of them
(citro3d's [`C3D_GetTexEnv`](https://oreo639.github.io/citro3d/texenv_8h.html)
takes stage ids 0-5). That is close to OpenGL 1.x `glTexEnv`, and the chip is
described as OpenGL ES 1.1 compliant ([3dbrew](https://www.3dbrew.org/w/index.php?diff=10576)).

1. **First, display-transfer offload for `ctr-xbridge`.** The GPU's
   transfer engine converts the GPU's tiled buffers to the linear LCD layout,
   can flip vertically and has a TextureCopy mode
   ([3dbrew GX commands](https://3dbrew.org/wiki/GX_Commands),
   [GPU/External Registers](https://www.3dbrew.org/wiki/GPU/External_Registers)).
   Rough plan: upload the damaged X rectangles as a texture, draw one
   textured quad into a 240x800 colour buffer (this does the 90° rotation and
   the 2x horizontal pixel doubling with nearest filtering, and the
   RGB888/RGB565 conversion), then display-transfer it to the framebuffer.
   As far as we know the transfer engine itself can only scale *down*, so the
   2x has to come from the quad (unverified). Needs a small kernel driver
   (GPU command list submission, VRAM allocation, IRQs; the PSC/PPF/P3D
   registers are documented on 3dbrew) and a userspace API, ideally a DRM
   driver. Big win: the bridge's per-pixel rotate/double loop is the main
   CPU cost on the desktop.
2. **Later, a GL 1.x / GLES 1.1 Mesa driver.** Vertex processing maps to
   the vertex shader units (a fixed GL1 transform/lighting shader, assembled
   like `picasso` does), fragments to the 6 combiner stages
   (≈ `glTexEnv` / `GL_COMBINE`). Reference implementation of exactly that
   on Horizon: [picaGL by masterfeizz](https://github.com/masterfeizz/picaGL)
   (a GL 1.1 core, used by ports such as ScummVM 3DS per
   [GBAtemp](https://gbatemp.net/threads/release-scummvm-3ds.422051/post-9487664)).
   Possibly translate *simple* fragment shaders (texture × colour, add,
   modulate, alpha test) into combiner setups so some GLES 2 apps run, and
   fall back to software otherwise.
3. **Not feasible on this hardware: Vulkan and wgpu.** Vulkan needs a
   programmable fragment stage, which the PICA200 doesn't have. wgpu's GL
   backend needs OpenGL 3.3+ / OpenGL ES 3.0+
   ([wgpu `Backend::Gl`](https://wgpu.rs/doc/src/wgpu_types/backend.rs.html)).
   Both would only work through software renderers (lavapipe, llvmpipe),
   which are far too slow on 268/804 MHz ARM11 cores to be useful.
