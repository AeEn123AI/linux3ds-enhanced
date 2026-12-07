#!/bin/bash
# Browser-mode test on QEMU realview-eb-mpcore (ARM11 MPCore, 256 MB):
# boots the real initramfs with UI_MODE=browser and /linux/desktop.sqfs on a
# FAT "SD card", lets NetSurf render a local page through the libnsfb linux
# surface on the PL111 framebuffer, takes a screenshot and records RAM use.
# Then it moves QEMU's PS/2 mouse and clicks a link (generic evdev mouse
# input, the same path ctr-mouse and the ctr-osk trackpad use on the 3DS)
# and checks that the next page loaded.
# Not covered: 3DS screens (rotation/x2 is covered by the host unit test of
# the surface), the 3DS input devices themselves, ctr-osk, WiFi.
set -euo pipefail
. "$(dirname "$0")/../../scripts/env.sh"
QOUT="$OUT/kernel-qemu"
ZIMAGE="$QOUT/arch/arm/boot/zImage"
DTB0="$QOUT/arch/arm/boot/dts/arm/arm-realview-eb-11mp-ctrevb.dtb"
INITRD="$OUT/buildroot/images/rootfs.cpio.gz"
SQFS="$OUT/buildroot/images/desktop.sqfs"
T="$OUT/qemu-browser"
rm -rf "$T"; mkdir -p "$T"
for f in "$ZIMAGE" "$DTB0" "$INITRD" "$SQFS"; do [ -f "$f" ] || { echo "missing $f" >&2; exit 1; }; done
cp "$DTB0" "$T/realview.dtb"; DTB="$T/realview.dtb"
fdtput -d "$DTB" /fpga/mmcsd@10005000 cd-gpios
fdtput -d "$DTB" /fpga/mmcsd@10005000 wp-gpios
# arm-realview-eb-mp.dtsi lacks the CLCD interrupt (arm-realview-eb.dts has
# it); without it the PL111 DRM driver fails and there is no /dev/fb0.
fdtput -t x "$DTB" /fpga/clcd@10020000 interrupt-parent \
	"$(fdtget -t x "$DTB" /fpga/kmi@10006000 interrupt-parent)"
fdtput -t u "$DTB" /fpga/clcd@10020000 interrupts 0 23 4

# test-only initramfs addition (memory probe)
(cd "$REPO/test/qemu/browser-overlay" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/probe.cpio.gz"
cat "$INITRD" "$T/probe.cpio.gz" > "$T/initrd.gz"

cat > "$T/test.html" <<'HTML'
<html><head><title>linux3ds-enhanced</title></head>
<body style="font-family: sans-serif">
<a href="p2.html" style="display:block; background:#cc0000; color:#ffffff; padding:40px 10px">Click anywhere here (page 2 is green)</a>
<h1>linux3ds-enhanced</h1>
<p>NetSurf on the <b>libnsfb linux surface</b>, loaded from
<code>/linux/desktop.sqfs</code> overlaid on <code>/usr</code>.</p>
<ul><li>Circle pad = mouse, A = click, B = right click</li>
<li>Pad key / SELECT = trackpad</li><li>SELECT + START = quit</li></ul>
<p style="color:#0a7">Rendered with DejaVu Sans via FreeType.</p>
<form><input type="text" value="search..."> <input type="submit" value="Go"></form>
</body></html>
HTML
cat > "$T/p2.html" <<'HTML'
<html><head><title>page 2</title></head>
<body style="background:#00aa00"><div style="height:600px">page 2</div></body></html>
HTML
printf 'AUTO_TEST=0\r\nSHELL_WIFI=0\r\nUI_MODE=browser\r\nBROWSER_HOME=file:///mnt/sd/linux/test.html\r\n' > "$T/config.txt"
IMG="$T/sd.img"
truncate -s 64M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux
mcopy -i "$MT" "$T/config.txt" "$T/test.html" "$T/p2.html" "$SQFS" ::/linux/

echo "--- QEMU browser boot"
timeout 720 qemu-system-arm -M realview-eb-mpcore -smp 2 -m 256M \
	-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$T/initrd.gz" \
	-append "console=ttyAMA0 rdinit=/init loglevel=6 panic=-1" \
	-drive if=sd,format=raw,file="$IMG" \
	-display none -audiodev none,id=snd -serial file:"$T/console.log" \
	-monitor unix:"$T/mon.sock",server,nowait -no-reboot &
qpid=$!
i=0
while [ $i -lt 540 ]; do	# slow CI runners can sit ~200 s in "crng init"
	grep -q 'memprobe done' "$T/console.log" 2>/dev/null && break
	kill -0 $qpid 2>/dev/null || break
	sleep 1; i=$((i + 1))
done
python3 - "$T/mon.sock" "$T/screen.ppm" "$T/screen2.ppm" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.5)
def cmd(c, t=0.3):
    s.sendall((c + "\n").encode()); time.sleep(t)
cmd("screendump %s" % sys.argv[2], 2)
# pointer to the top-left corner (it starts in the middle and is clamped),
# then into the red link below NetSurf's toolbar, then left click
for _ in range(6):
    cmd("mouse_move -80 -60", 0.3)
for _ in range(2):
    cmd("mouse_move 60 40", 0.4)
cmd("mouse_button 1", 0.3); cmd("mouse_button 0", 6)
cmd("screendump %s" % sys.argv[3], 2)
s.close()
PY
sleep 1
kill $qpid 2>/dev/null || true; wait $qpid 2>/dev/null || true
mcopy -o -i "$MT" ::/linux/logs/mem.txt "$T/mem.txt" 2>/dev/null || true
echo "--- mem.txt"; cat "$T/mem.txt" 2>/dev/null || { echo "no mem.txt"; tail -30 "$T/console.log"; exit 1; }
python3 -c "
from PIL import Image; im = Image.open('$T/screen.ppm'); print('screen', im.size)
im.save('$T/screen.png'); im.crop((0, 0, 400, 240)).save('$T/browser-400x240.png')
im2 = Image.open('$T/screen2.ppm').convert('RGB'); im2.crop((0, 0, 400, 240)).save('$T/browser-click.png')
def frac(im, want):
    px = [im.getpixel((x, y)) for x in range(20, 380, 6) for y in range(60, 220, 6)]
    return sum(1 for p in px if want(p)) / len(px)
red = frac(im.convert('RGB'), lambda p: p[0] > 150 and p[1] < 80 and p[2] < 80)
green = frac(im2, lambda p: p[1] > 120 and p[0] < 80 and p[2] < 80)
print('red before %.2f, green after click %.2f' % (red, green))
open('$T/click.txt', 'w').write('ok' if red > 0.05 and green > 0.5 else 'fail')"
grep -q 'netsurf-fb pid' "$T/mem.txt" || { echo "FAIL: browser not running" >&2; exit 1; }
grep -q squashfs "$T/mem.txt" && grep -q overlay "$T/mem.txt" || { echo "FAIL: desktop.sqfs not mounted" >&2; exit 1; }
grep -q ok "$T/click.txt" || { echo "FAIL: mouse click did not open the link (see $T/browser-click.png)" >&2; exit 1; }
echo "browser test PASSED (screenshots $T/browser-400x240.png, $T/browser-click.png)"
