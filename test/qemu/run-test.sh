#!/bin/bash
# End-to-end userland test on QEMU realview-eb-mpcore (ARM11 MPCore).
#
# Boots the real 3DS initramfs (rootfs.cpio.gz) with a realview kernel built
# from the same tree, with an MBR+FAT32 "SD card" image that looks like the
# one Alfie will use (/linux/config.txt, a SYNTHETIC /linux/nwm.app,
# wpa_supplicant.conf with Windows line endings). Boots twice, then reads the
# logs back out of the image and checks them.
#
# What this proves: init scripts, SD mount + log streaming + counter, config
# parsing, on-device firmware extraction (ARM musl binary) and the failure
# path when there is no SDIO card. What it cannot prove: anything about the
# 3DS hardware, the SDIO controller, or the AR6014 (QEMU has neither).
set -euo pipefail
. "$(dirname "$0")/../../scripts/env.sh"

QOUT="$OUT/kernel-qemu"
ZIMAGE="$QOUT/arch/arm/boot/zImage"
DTB="$QOUT/arch/arm/boot/dts/arm/arm-realview-eb-11mp-ctrevb.dtb"
INITRD="$OUT/buildroot/images/rootfs.cpio.gz"
T="$OUT/qemu-test"
rm -rf "$T"; mkdir -p "$T/sd"
for f in "$ZIMAGE" "$DTB" "$INITRD"; do [ -f "$f" ] || { echo "missing $f" >&2; exit 1; }; done
# QEMU's realview-eb does not instantiate the PL061 GPIO block the DT uses for
# SD card-detect/write-protect, which leaves the MMCI deferred forever.
cp "$DTB" "$T/realview.dtb"; DTB="$T/realview.dtb"
fdtput -d "$DTB" /fpga/mmcsd@10005000 cd-gpios
fdtput -d "$DTB" /fpga/mmcsd@10005000 wp-gpios

# --- SD card image -----------------------------------------------------------
python3 "$REPO/tools/ar6014-fwextract/test_fwextract.py" --make-sample \
	"$T/sd/nwm.app" "$T/expected-fw.bin"
printf 'WIFI_DEBUG=1\r\nCOUNTRY=GB\r\n# comment\r\nAUTO_TEST=1\r\n' > "$T/sd/config.txt"
printf 'network={\r\n\tssid="TestNet"\r\n\tpsk="not-a-real-password"\r\n}\r\n' > "$T/sd/wpa_supplicant.conf"
IMG="$T/sd.img"
truncate -s 64M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux
mcopy -i "$MT" "$T/sd/nwm.app" "$T/sd/config.txt" "$T/sd/wpa_supplicant.conf" ::/linux/

# Boot 3 adds a test-only cpio (appended; the kernel unpacks both) with
# mac80211_hwsim + hostapd + udhcpd: a fake "TestNet" WPA2 AP with DHCP and a
# neighbour AP, to run the success path of wifi-test (scan, redaction,
# wpa_supplicant, DHCP, ping, ssh). Needs build-hostapd.sh.
FAKEAP_INITRD="$T/initrd-fakeap.cpio.gz"
make_fakeap_initrd() {
	local o="$T/fakeap-root"
	rm -rf "$o"; mkdir -p "$o/usr/sbin" "$o/lib/modules"
	cp -a "$REPO/test/qemu/fakeap-overlay/." "$o/"
	cp "$OUT/hostapd-test/hostapd" "$o/usr/sbin/"
	cp -a "$OUT/modules-qemu/lib/modules/." "$o/lib/modules/"
	(cd "$o" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/fakeap.cpio.gz"
	cat "$INITRD" "$T/fakeap.cpio.gz" > "$FAKEAP_INITRD"
}

boot() {
	local n=$1 initrd=${2:-$INITRD}
	echo "--- QEMU boot $n"
	timeout 600 qemu-system-arm -M realview-eb-mpcore -smp 2 -m 256M \
		-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$initrd" \
		-append "console=ttyAMA0 rdinit=/init loglevel=6 panic=-1" \
		-drive if=sd,format=raw,file="$IMG" \
		-display none -audiodev none,id=snd -serial file:"$T/console-$n.log" -monitor none \
		-no-reboot &
	local qpid=$! i=0
	while [ $i -lt 580 ]; do
		grep -q 'test finished' "$T/console-$n.log" 2>/dev/null && break
		kill -0 $qpid 2>/dev/null || break
		sleep 1; i=$((i + 1))
	done
	sleep 3	# wifi-test synced before printing; give the card a moment
	kill $qpid 2>/dev/null || true
	wait $qpid 2>/dev/null || true
	grep -q 'test finished' "$T/console-$n.log" || {
		echo "boot $n did not finish the test; console:" >&2
		tail -40 "$T/console-$n.log" >&2; exit 1; }
}
boot 1
boot 2
HWSIM=0
if [ -x "$OUT/hostapd-test/hostapd" ] && [ -d "$OUT/modules-qemu/lib/modules" ]; then
	make_fakeap_initrd
	boot 3 "$FAKEAP_INITRD"
	HWSIM=1
else
	echo "(skipping hwsim success-path boot: run test/qemu/build-hostapd.sh)"
fi

# --- read the logs back and check them --------------------------------------
mcopy -s -i "$MT" ::/linux/logs "$T/"
fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
L1="$T/logs/001"; L2="$T/logs/002"
check "boot counter"                      '[ "$(tr -d "\r\n" < $T/logs/counter.txt)" = $((2 + HWSIM)) ]'
check "logs/001 and logs/002 exist"       '[ -d $L1 ] && [ -d $L2 ]'
check "kernel log streamed to SD"         'grep -q "Linux version 7.3" $L1/kmsg.log'
check "summary written"                   '[ -s $L1/summary.txt ]'
check "summary: kernel version"           'grep -q "^kernel=7.3" $L1/summary.txt'
check "summary: no SDIO card in QEMU"     'grep -q "^sdio=none" $L1/summary.txt'
check "config.txt parsed (CRLF)"          'grep -q "WIFI_DEBUG=1 mask=0x852470 COUNTRY=GB" $L1/wifi.log'
check "on-device extraction ran"          'grep -q "NWM newer literal pool" $L1/wifi.log'
check "extracted fw == expected"          'grep -q "sha256 $(sha256sum $T/expected-fw.bin | cut -d" " -f1)" $L1/wifi.log'
check "summary: firmware ok"              'grep -q "^firmware=ok" $L1/summary.txt'
check "wlan0 missing reported"            'grep -q "^wlan0=missing" $L1/summary.txt'
check "firmware not written to SD"        '! mdir -i "$MT" -b ::/linux | grep -qi "fw-ar6014"'
check "nothing written outside /linux"    '[ "$(mdir -i "$MT" -b :: | tr -d "\r")" = "::/linux/" ]'
check "only logs/ and ssh/ added in /linux" '[ "$(mdir -i "$MT" -b ::/linux | tr -d "\r" | sort | tr "\n" " ")" = "::/linux/config.txt ::/linux/logs/ ::/linux/nwm.app ::/linux/ssh/ ::/linux/wpa_supplicant.conf " ]'
check "ssh host key persisted"            'mdir -i "$MT" -b ::/linux/ssh | grep -q ed25519_host_key'
if [ $HWSIM = 1 ]; then
	L3="$T/logs/003"
	echo "--- success path (hwsim fake AP)"
	check "hwsim: wlan0 ok"                 'grep -q "^wlan0=ok" $L3/summary.txt'
	check "hwsim: scan found the APs"       'grep -q "^scan=[2-9]" $L3/summary.txt'
	check "hwsim: own SSID kept in log"     'grep -q "SSID: TestNet" $L3/wifi.log'
	check "hwsim: neighbour SSID redacted"  '! grep -rq "Neighbour-SECRET-NAME" $L3 && grep -q "SSID: <redacted>" $L3/wifi.log'
	check "hwsim: BSSIDs truncated"         'grep -q "^BSS ..:..:..:xx:xx:..(on wlan0)" $L3/wifi.log && ! grep -rq "02:00:00:00:02:00" $L3'
	check "hwsim: associated"               'grep -q "^assoc=COMPLETED" $L3/summary.txt'
	check "hwsim: passphrase not logged"    '! grep -rq "not-a-real-password" $L3'
	check "hwsim: DHCP lease"               'grep -q "^dhcp=192.168.77.1[0-5][0-9]" $L3/summary.txt'
	check "hwsim: clean resolv.conf (no #)" '! grep -q "^nameserver .*#" $L3/wifi.log && ! grep -q "nslookup: bad address" $L3/wifi.log'
	check "hwsim: ping gateway"             'grep -q "^ping_gw=ok" $L3/summary.txt'
	check "hwsim: no-internet reported"     'grep -q "^ping_inet=failed" $L3/summary.txt'
	check "hwsim: ssh announced"            'grep -q "ssh root@192.168.77" $T/console-3.log'
	check "hwsim: monitor started"          'grep -q "test finished" $T/console-3.log'
fi
check "screen messages shown"             'grep -q "\[3ds-wifi\] logging to SD" $T/console-1.log'
echo "artifacts: $T"
exit $fail
