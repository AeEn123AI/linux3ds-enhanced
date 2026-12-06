#!/bin/bash
# Desktop-mode test on QEMU realview-eb-mpcore (ARM11 MPCore, 256 MB like a
# New 3DS): boots the real initramfs with UI_MODE=xfce or icewm and
# /linux/desktop.sqfs + /linux/xfce.sqfs on a FAT "SD card". Xfce/IceWM run
# on Xvfb 400x240 and ctr-xbridge mirrors them, x2 wide, to the PL111 fb.
# Records: startup time, RAM idle and with a terminal + Thunar open, X
# screenshots at the real 400x240 resolution, a QEMU screendump.
# usage: run-desktop-test.sh [xfce|icewm]
# Not covered: 3DS rotation (host unit test), touch, buttons, ctr-osk, WiFi.
set -euo pipefail
SESSION=${1:-xfce}
. "$(dirname "$0")/../../scripts/env.sh"
QOUT="$OUT/kernel-qemu"
ZIMAGE="$QOUT/arch/arm/boot/zImage"
DTB0="$QOUT/arch/arm/boot/dts/arm/arm-realview-eb-11mp-ctrevb.dtb"
INITRD="$OUT/buildroot/images/rootfs.cpio.gz"
SQFS="$OUT/buildroot/images/desktop.sqfs"
XSQFS="$OUT/buildroot/images/xfce.sqfs"
T="$OUT/qemu-desktop-$SESSION"
rm -rf "$T"; mkdir -p "$T"
for f in "$ZIMAGE" "$DTB0" "$INITRD" "$SQFS" "$XSQFS"; do [ -f "$f" ] || { echo "missing $f" >&2; exit 1; }; done
cp "$DTB0" "$T/realview.dtb"; DTB="$T/realview.dtb"
fdtput -d "$DTB" /fpga/mmcsd@10005000 cd-gpios
fdtput -d "$DTB" /fpga/mmcsd@10005000 wp-gpios
fdtput -t x "$DTB" /fpga/clcd@10020000 interrupt-parent \
	"$(fdtget -t x "$DTB" /fpga/kmi@10006000 interrupt-parent)"
fdtput -t u "$DTB" /fpga/clcd@10020000 interrupts 0 23 4

(cd "$REPO/test/qemu/desktop-overlay" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/probe.cpio.gz"
cat "$INITRD" "$T/probe.cpio.gz" > "$T/initrd.gz"

printf 'AUTO_TEST=0\r\nSHELL_WIFI=0\r\nUI_MODE=%s\r\nDESKTOP_XB_ROTATE=0\r\nDESKTOP_XB_XSCALE=2\r\nDESKTOP_MEMPROBE_S=150\r\n' \
	"$SESSION" > "$T/config.txt"
cat > "$T/test.html" <<'HTML'
<html><head><title>linux3ds-enhanced</title></head><body style="font-family: sans-serif">
<h2>NetSurf on the desktop</h2><p>The same <b>netsurf-fb</b> as Browser mode, drawing
through libnsfb's X surface into an Xfce / IceWM window.</p>
<form><input type="text" value="search..."> <input type="submit" value="Go"></form></body></html>
HTML
IMG="$T/sd.img"
truncate -s 128M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux
mcopy -i "$MT" "$T/config.txt" "$T/test.html" "$SQFS" "$XSQFS" ::/linux/

echo "--- QEMU $SESSION desktop boot"
timeout 1500 qemu-system-arm -M realview-eb-mpcore -smp 2 -m 256M \
	-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$T/initrd.gz" \
	-append "console=ttyAMA0 rdinit=/init loglevel=6 panic=-1" \
	-drive if=sd,format=raw,file="$IMG" \
	-display none -audiodev none,id=snd -serial file:"$T/console.log" \
	-monitor unix:"$T/mon.sock",server,nowait -no-reboot &
qpid=$!
i=0
while [ $i -lt 1400 ]; do
	grep -q 'deskprobe done' "$T/console.log" 2>/dev/null && break
	kill -0 $qpid 2>/dev/null || break
	sleep 2; i=$((i + 2))
done
python3 - "$T/mon.sock" "$T/screen.ppm" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.5)
s.sendall(("screendump %s\n" % sys.argv[2]).encode()); time.sleep(2); s.close()
PY
sleep 1
kill $qpid 2>/dev/null || true; wait $qpid 2>/dev/null || true
for f in deskprobe-$SESSION.txt desktop.log desktop-mem-$SESSION.txt xvfb.log thunar-$SESSION.log \
	x-$SESSION-idle.xwd x-$SESSION-apps.xwd x-$SESSION-browser.xwd browser-x-$SESSION.log; do
	mcopy -o -i "$MT" "::/linux/logs/$f" "$T/$f" 2>/dev/null || true
done
echo "--- desktop.log"; cat "$T/desktop.log" 2>/dev/null || { echo "no desktop.log"; tail -40 "$T/console.log"; exit 1; }
echo "--- deskprobe"; cat "$T/deskprobe-$SESSION.txt" 2>/dev/null || true
echo "--- desktop-mem"; cat "$T/desktop-mem-$SESSION.txt" 2>/dev/null || true
python3 - "$T" "$SESSION" <<'PY'
import sys, struct
from PIL import Image
T, S = sys.argv[1], sys.argv[2]
def xwd(path, out):
    d = open(path, 'rb').read()
    f = struct.unpack('>25I', d[:100])
    hs, w, h, bpp, bpl, ncol = f[0], f[4], f[5], f[11], f[12], f[19]
    off = hs + ncol * 12
    im = Image.frombuffer('RGBX', (w, h), d[off:off + bpl * h], 'raw', 'BGRX', bpl, 1).convert('RGB')
    im.save(out); print(out, im.size)
for k in ('idle', 'apps', 'browser'):
    try: xwd(f'{T}/x-{S}-{k}.xwd', f'{T}/{S}-{k}-400x240.png')
    except Exception as e: print('no', k, e)
im = Image.open(f'{T}/screen.ppm'); im.save(f'{T}/screen.png'); print('qemu screen', im.size)
im.crop((0, 0, 800, 240)).save(f'{T}/{S}-fb-800x240.png')
PY
grep -q 'startup_seconds=' "$T/deskprobe-$SESSION.txt" || { echo "FAIL: desktop never became idle" >&2; exit 1; }
grep -q 'squashfs' "$T/deskprobe-$SESSION.txt" || { echo "FAIL: images not mounted" >&2; exit 1; }
echo "$SESSION desktop test PASSED ($T)"
