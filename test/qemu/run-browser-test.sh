#!/bin/bash
# Browser-mode test on QEMU realview-eb-mpcore (ARM11 MPCore, 256 MB):
# boots the real initramfs with UI_MODE=browser and /linux/desktop.sqfs on a
# FAT "SD card", lets NetSurf render a local page through the libnsfb linux
# surface on the PL111 framebuffer, takes a screenshot and records RAM use.
# Not covered: 3DS screens (rotation/x2 is covered by the host unit test of
# the surface), touch, ctr-osk, WiFi.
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
<h1>linux3ds-enhanced</h1>
<p>NetSurf on the <b>libnsfb linux surface</b>, loaded from
<code>/linux/desktop.sqfs</code> overlaid on <code>/usr</code>.</p>
<ul><li>Tap = click, drag = scroll</li><li>SELECT = keyboard / touchpad</li>
<li>SELECT + START = quit</li></ul>
<p style="color:#0a7">Rendered with DejaVu Sans via FreeType.</p>
<form><input type="text" value="search..."> <input type="submit" value="Go"></form>
</body></html>
HTML
printf 'AUTO_TEST=0\r\nSHELL_WIFI=0\r\nUI_MODE=browser\r\nBROWSER_HOME=file:///mnt/sd/linux/test.html\r\n' > "$T/config.txt"
IMG="$T/sd.img"
truncate -s 64M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux
mcopy -i "$MT" "$T/config.txt" "$T/test.html" "$SQFS" ::/linux/

echo "--- QEMU browser boot"
timeout 420 qemu-system-arm -M realview-eb-mpcore -smp 2 -m 256M \
	-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$T/initrd.gz" \
	-append "console=ttyAMA0 rdinit=/init loglevel=6 panic=-1" \
	-drive if=sd,format=raw,file="$IMG" \
	-display none -audiodev none,id=snd -serial file:"$T/console.log" \
	-monitor unix:"$T/mon.sock",server,nowait -no-reboot &
qpid=$!
i=0
while [ $i -lt 240 ]; do
	grep -q 'memprobe done' "$T/console.log" 2>/dev/null && break
	kill -0 $qpid 2>/dev/null || break
	sleep 1; i=$((i + 1))
done
python3 - "$T/mon.sock" "$T/screen.ppm" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.5)
s.sendall(("screendump %s\n" % sys.argv[2]).encode()); time.sleep(2); s.close()
PY
sleep 1
kill $qpid 2>/dev/null || true; wait $qpid 2>/dev/null || true
mcopy -o -i "$MT" ::/linux/logs/mem.txt "$T/mem.txt" 2>/dev/null || true
echo "--- mem.txt"; cat "$T/mem.txt" 2>/dev/null || { echo "no mem.txt"; tail -30 "$T/console.log"; exit 1; }
python3 -c "
from PIL import Image; im = Image.open('$T/screen.ppm'); print('screen', im.size)
im.save('$T/screen.png'); im.crop((0, 0, 400, 240)).save('$T/browser-400x240.png')"
grep -q 'netsurf-fb pid' "$T/mem.txt" || { echo "FAIL: browser not running" >&2; exit 1; }
grep -q squashfs "$T/mem.txt" && grep -q overlay "$T/mem.txt" || { echo "FAIL: desktop.sqfs not mounted" >&2; exit 1; }
echo "browser test PASSED (screenshot $T/browser-400x240.png)"
