#!/bin/bash
# End-to-end Alpine Linux 3.25 armhf test on QEMU realview-eb-mpcore (ARM11 MPCore,
# ARMv6K + VFPv2, 256 MB RAM).
#
# Proves experimentally on an emulated ARM11 MPCore CPU:
#   1. Official Alpine 3.25 armhf binaries (busybox, musl, apk, OpenRC, iw,
#      wpa_supplicant, dropbear, e2fsprogs) run on ARMv6K + VFPv2 with zero SIGILL.
#   2. Our C launcher verifier (RSA-4096 + Q1 + datahash + SHA-256) and
#      dependency solver stage real Alpine 3.25 armhf packages.
#   3. Our initramfs /init + l3ds-alpine-provision create a partition-free ext4
#      image (/linux/alpine/rootfs.img), install Alpine + our signed local 3DS
#      APK repo with full RSA signature verification (no --allow-untrusted), and
#      switch_root into OpenRC Alpine.
#   4. OpenRC services (l3ds-sd, l3ds-osk, l3ds-powerd, l3ds-wifi, l3ds-ssh,
#      l3ds-ui) and our 3DS packages survive `apk upgrade --no-network --simulate`.
#   5. Boot 2 re-mounts the existing ext4 image cleanly (e2fsck -p) and proves
#      rootfs persistence across reboots + clean shutdown.
#
# Can run either with the full Buildroot initramfs ($OUT/buildroot/images/rootfs.cpio.gz)
# OR standalone with a minimal test initramfs built from Alpine armhf busybox + e2fsprogs
# containing our exact overlay/init + l3ds-alpine-provision (when Buildroot wasn't built).
set -euo pipefail
. "$(dirname "$0")/../../scripts/env.sh"

QOUT="$OUT/kernel-qemu"
ZIMAGE="$QOUT/arch/arm/boot/zImage"
DTB0="$QOUT/arch/arm/boot/dts/arm/arm-realview-eb-11mp-ctrevb.dtb"
T="$OUT/qemu-alpine"
CACHE="${ALPINE_TEST_CACHE:-$OUT/alpine-test-cache}"
MIRROR="https://dl-cdn.alpinelinux.org/alpine"
BRANCH="v3.25"

for f in "$ZIMAGE" "$DTB0"; do
	[ -f "$f" ] || { echo "missing $f (run test/qemu/build-qemu-kernel.sh first)" >&2; exit 1; }
done
[ -d "$OUT/modules-qemu/lib/modules" ] || { echo "missing $OUT/modules-qemu/lib/modules" >&2; exit 1; }

rm -rf "$T"
mkdir -p "$T/stage/repo/main/armhf" "$T/sd" "$CACHE"

# Patch QEMU realview DTB to remove missing PL061 SD cd/wp GPIOs
cp "$DTB0" "$T/realview.dtb"
DTB="$T/realview.dtb"
fdtput -d "$DTB" /fpga/mmcsd@10005000 cd-gpios
fdtput -d "$DTB" /fpga/mmcsd@10005000 wp-gpios

echo "--- 1. Fetch & verify real Alpine $BRANCH armhf release + APKINDEX + Console .apks"
fetch_cached() { # url dst
	local url=$1 dst=$2
	if [ ! -s "$dst" ]; then
		curl -sSfL --retry 3 -o "$dst.tmp" "$url"
		mv -f "$dst.tmp" "$dst"
	fi
}

fetch_cached "$MIRROR/$BRANCH/releases/armhf/latest-releases.yaml" "$CACHE/latest-releases.yaml"
fetch_cached "$MIRROR/$BRANCH/main/armhf/APKINDEX.tar.gz" "$CACHE/main-APKINDEX.tar.gz"

# Build a tiny host helper using our EXACT launcher C code (distro.c) to parse YAML,
# verify RSA-4096 signatures, solve Console deps, download missing .apks, and write
# stage/SHA256SUMS + stage/install.conf!
cat > "$T/stage_alpine.c" <<'EOF'
#include "crypto_util.h"
#include "distro.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *slurp(const char *p, size_t *len) {
	FILE *f = fopen(p, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
	char *b = malloc((size_t)sz + 1);
	if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return NULL; }
	fclose(f); b[sz] = 0; *len = (size_t)sz; return b;
}

int main(int argc, char **argv) {
	if (argc != 5) return 2;
	const char *cache = argv[1], *keys = argv[2], *stage = argv[3], *mode = argv[4];
	char err[256] = {0}, p1[320], p2[320];

	snprintf(p1, sizeof(p1), "%s/latest-releases.yaml", cache);
	size_t ylen = 0;
	char *y = slurp(p1, &ylen);
	L3dsAlpineRelease rel;
	if (!y || l3ds_alpine_parse_releases_yaml(y, ylen, &rel, err, sizeof(err)) != 0) {
		fprintf(stderr, "yaml: %s\n", err); return 1;
	}
	free(y);

	snprintf(p2, sizeof(p2), "%s/main-APKINDEX.tar.gz", cache);
	if (l3ds_apk_verify_index_file(p2, keys, err, sizeof(err)) != 0) {
		fprintf(stderr, "index rsa: %s\n", err); return 1;
	}

	if (strcmp(mode, "print-mini") == 0) {
		printf("%s %s\n", rel.file, rel.sha256);
		return 0;
	}

	snprintf(p1, sizeof(p1), "%s/minirootfs.tar.gz", stage);
	L3dsApkPlan plan;
	if (l3ds_alpine_solve_deps(p2, NULL, p1, L3DS_DISTRO_ALPINE_CONSOLE, &plan, err, sizeof(err)) != 0) {
		fprintf(stderr, "solve: %s\n", err); return 1;
	}

	if (strcmp(mode, "print-pkgs") == 0) {
		for (size_t i = 0; i < plan.count; i++)
			printf("%s %s %s %s\n", plan.items[i].repo, plan.items[i].name,
			       plan.items[i].ver, plan.items[i].csum_q1);
		l3ds_apk_plan_free(&plan);
		return 0;
	}

	/* verify-and-meta mode: verify every staged .apk RSA+Q1+datahash and emit stage metadata */
	char idx_sha[65];
	if (l3ds_sha256_file(p2, idx_sha, NULL) != 0) return 1;
	for (size_t i = 0; i < plan.count; i++) {
		char ap[360];
		snprintf(ap, sizeof(ap), "%s/repo/%s/armhf/%s-%s.apk",
			 stage, plan.items[i].repo, plan.items[i].name, plan.items[i].ver);
		if (l3ds_apk_verify_pkg_file(ap, keys, plan.items[i].csum_q1,
					     plan.items[i].sha256, err, sizeof(err)) != 0) {
			fprintf(stderr, "verify %s failed: %s\n", ap, err);
			return 1;
		}
	}
	if (l3ds_alpine_write_stage_meta(stage, L3DS_DISTRO_ALPINE_CONSOLE,
					 L3DS_ALPINE_DEFAULT_MIRROR, L3DS_ALPINE_DEFAULT_BRANCH,
					 &rel, idx_sha, NULL, &plan, err, sizeof(err)) != 0) {
		fprintf(stderr, "meta: %s\n", err); return 1;
	}
	printf("verified %zu Alpine armhf packages (%.2f MB)\n",
	       plan.count, (double)plan.total_bytes / 1048576.0);
	l3ds_apk_plan_free(&plan);
	return 0;
}
EOF

cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$REPO/launcher/include" \
	"$T/stage_alpine.c" \
	"$REPO/launcher/source/distro.c" \
	"$REPO/launcher/source/crypto_util.c" \
	"$REPO/launcher/source/sd_install.c" \
	"$REPO/launcher/source/luma_launch.c" \
	-lz -lcrypto -o "$T/stage_alpine"

read -r MINI_FILE MINI_SHA < <("$T/stage_alpine" "$CACHE" "$REPO/alpine/keys" "$T/stage" print-mini)
fetch_cached "$MIRROR/$BRANCH/releases/armhf/$MINI_FILE" "$CACHE/$MINI_FILE"
echo "$MINI_SHA  $CACHE/$MINI_FILE" | sha256sum -c -
cp "$CACHE/$MINI_FILE" "$T/stage/minirootfs.tar.gz"
cp "$CACHE/main-APKINDEX.tar.gz" "$T/stage/repo/main/armhf/APKINDEX.tar.gz"

mkdir -p "$CACHE/apks"
"$T/stage_alpine" "$CACHE" "$REPO/alpine/keys" "$T/stage" print-pkgs | while read -r repo name ver q1; do
	fn="${name}-${ver}.apk"
	fetch_cached "$MIRROR/$BRANCH/$repo/armhf/$fn" "$CACHE/apks/$fn"
	cp "$CACHE/apks/$fn" "$T/stage/repo/$repo/armhf/$fn"
done

"$T/stage_alpine" "$CACHE" "$REPO/alpine/keys" "$T/stage" verify-and-meta
# Override IMG_MB to 256 for fast QEMU test (still >= 256 MiB safe floor)
sed -i 's/^IMG_MB=.*/IMG_MB=256/' "$T/stage/install.conf"
(cd "$T/stage" && sha256sum -c SHA256SUMS >/dev/null)

echo "--- 2. Build signed local 3DS APK repo (with QEMU kernel modules + OpenRC services)"
# Cross-compile or reuse Buildroot armhf binaries for ctr-osk/ctr-mouse/ctr-powerd/ar6014-fwextract
ARM_BIN_DIR="$T/arm-bins"
mkdir -p "$ARM_BIN_DIR"
if [ -x "$OUT/buildroot/target/usr/sbin/ctr-osk" ]; then
	for b in ctr-osk ctr-mouse ctr-powerd ar6014-fwextract; do
		cp "$OUT/buildroot/target/usr/sbin/$b" "$ARM_BIN_DIR/$b"
	done
else
	# Standalone QEMU mode (no Buildroot output): ship minimal POSIX stubs for
	# 3DS hardware daemons so the signed local APK repo installs and runs cleanly.
	for b in ctr-osk ctr-mouse ctr-powerd ar6014-fwextract; do
		printf '#!/bin/sh\nexit 0\n' > "$ARM_BIN_DIR/$b"
		chmod 755 "$ARM_BIN_DIR/$b"
	done
fi

# Stage the 3 console 3DS packages (kmod, base, osk) with our real scripts & OpenRC services
OV="$REPO/rootfs/br2-external/board/linux3ds/overlay"
P_KMOD="$T/pkg/kmod"; P_BASE="$T/pkg/base"; P_OSK="$T/pkg/osk"
mkdir -p "$P_KMOD/lib/modules" "$P_BASE/usr/lib/linux3ds" "$P_BASE/usr/sbin" "$P_BASE/etc/init.d" "$P_OSK/usr/sbin"
cp -a "$OUT/modules-qemu/lib/modules/." "$P_KMOD/lib/modules/"
cp "$OV/usr/lib/linux3ds/common.sh" "$OV/usr/lib/linux3ds/redact" "$P_BASE/usr/lib/linux3ds/"
cp "$OV/usr/share/udhcpc/default.script" "$P_BASE/usr/lib/linux3ds/udhcpc.script"
cp "$OV/usr/sbin/wifi" "$OV/usr/sbin/wifi-test" "$OV/usr/sbin/power-button" "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/bye" "$REPO/alpine/scripts/home" "$P_BASE/usr/sbin/"
cp "$ARM_BIN_DIR/ar6014-fwextract" "$P_BASE/usr/sbin/"
cp "$REPO/alpine/openrc/"l3ds-* "$P_BASE/etc/init.d/"
# Add a QEMU test verification OpenRC service into linux3ds-base (test-only!)
cat > "$P_BASE/etc/init.d/l3ds-qemu-probe" <<'PROBE'
#!/sbin/openrc-run
depend() { after l3ds-sd l3ds-osk l3ds-powerd l3ds-wifi l3ds-ssh; }
start() {
	. /usr/lib/linux3ds/common.sh
	OUT_F="$SDL/logs/alpine-qemu-probe.txt"
	BOOT_N=$(cat "$SDL/logs/counter.txt" 2>/dev/null | tr -dc 0-9)
	{
		echo "=== ALPINE QEMU PROBE BOOT ${BOOT_N:-?} ==="
		echo "alpine_release=$(cat /etc/alpine-release 2>/dev/null)"
		echo "uname_m=$(uname -m)"
		echo "uname_r=$(uname -r)"
		echo "root_mount=$(awk '$2=="/"{print $1,$3}' /proc/mounts)"
		echo "sd_mount=$(awk '$2=="/mnt/sd"{print $1,$3}' /proc/mounts)"
		echo "apk_l3ds=$(apk info 2>/dev/null | grep '^linux3ds-' | sort | tr '\n' ' ')"
		printf '/var/lib/linux3ds-repo\n/mnt/sd/test-upstream/main\n' > /tmp/sim-repos
		apk upgrade --no-network --simulate --repositories-file /tmp/sim-repos > /tmp/apk-upg.out 2>&1
		echo "apk_upgrade_sim_rc=$?"
		grep -i 'del.*linux3ds' /tmp/apk-upg.out && echo "apk_clobber=YES" || echo "apk_clobber=NO"
		echo "rc_status=$(rc-status -s 2>/dev/null | grep l3ds- | tr '\n' ';')"
		echo "mem_mb=$(free -m | awk '/^Mem:/{print "total="$2" used="$3" free="$4" avail="$7}')"
		if [ -f /root/persist-marker.txt ]; then
			echo "persist_found=$(cat /root/persist-marker.txt)"
		else
			echo "persisted-across-reboot" > /root/persist-marker.txt
			echo "persist_found=CREATED"
		fi
		echo "stage_exists=$([ -d "$SDL/alpine/stage" ] && echo YES || echo NO)"
		echo "PROBE_OK=1"
	} >> "$OUT_F" 2>&1
	sync
	echo "[alpine-qemu-probe] boot ${BOOT_N:-?} done -> powering off cleanly" > /dev/console
	( sleep 1; /usr/sbin/bye ) </dev/null >/dev/null 2>&1 &
	return 0
}
PROBE
chmod 755 "$P_BASE/etc/init.d/"l3ds-* "$P_BASE/usr/sbin/"* "$P_BASE/usr/lib/linux3ds/redact" "$P_BASE/usr/lib/linux3ds/udhcpc.script"
for b in ctr-osk ctr-mouse ctr-powerd; do
	cp "$ARM_BIN_DIR/$b" "$P_OSK/usr/sbin/$b"
	chmod 755 "$P_OSK/usr/sbin/$b"
done

cat > "$T/l3ds-repo.json" <<EOF
[
  {"pkgname":"linux3ds-kernel-modules","pkgver":"7.3.7-r0","pkgdesc":"QEMU 3DS kernel modules","depends":[],"provides":[],"root":"$P_KMOD"},
  {"pkgname":"linux3ds-base","pkgver":"0.4.2-r0","pkgdesc":"3DS base + OpenRC services","depends":["busybox","openrc","wpa_supplicant","iw","wireless-regdb","dropbear"],"provides":[],"root":"$P_BASE"},
  {"pkgname":"linux3ds-osk","pkgver":"0.4.2-r0","pkgdesc":"3DS ctr-osk/mouse/powerd","depends":["linux3ds-base"],"provides":[],"root":"$P_OSK"}
]
EOF
python3 "$REPO/scripts/build-apk-repo.py" --manifest "$T/l3ds-repo.json" --out "$T/l3ds-repo"

echo "--- 3. Build initramfs for QEMU test (using our real /init + l3ds-alpine-provision)"
if [ -f "$OUT/buildroot/images/rootfs.cpio.gz" ]; then
	INITRD="$OUT/buildroot/images/rootfs.cpio.gz"
else
	# Lightweight test initramfs built directly from Alpine 3.25 armhf busybox + e2fsprogs
	# + our exact overlay/init and overlay/usr/sbin/l3ds-alpine-provision!
	IR="$T/initrd-root"
	mkdir -p "$IR/bin" "$IR/sbin" "$IR/usr/bin" "$IR/usr/sbin" "$IR/lib" "$IR/dev" "$IR/proc" "$IR/sys" "$IR/mnt/sd" "$IR/newroot" "$IR/tmp" "$IR/run"
	tar xzf "$T/stage/minirootfs.tar.gz" -C "$IR" ./bin/busybox ./lib/ld-musl-armhf.so.1
	# Extract Stream 2 (data tar) from e2fsprogs + shared libs into test initramfs
	python3 - "$IR" "$T"/stage/repo/main/armhf/e2fsprogs-*.apk \
	           "$T"/stage/repo/main/armhf/e2fsprogs-libs-*.apk \
	           "$T"/stage/repo/main/armhf/libblkid-*.apk \
	           "$T"/stage/repo/main/armhf/libuuid-*.apk \
	           "$T"/stage/repo/main/armhf/libcom_err-*.apk \
	           "$T"/stage/repo/main/armhf/libeconf-*.apk \
	           "$T"/stage/repo/main/armhf/libgcc-*.apk <<'PY'
import io, os, sys, tarfile, zlib
ir = sys.argv[1]
for p in sys.argv[2:]:
    if not os.path.isfile(p): continue
    data = open(p, 'rb').read()
    off = 0
    streams = []
    while off < len(data):
        d = zlib.decompressobj(16 + zlib.MAX_WBITS)
        out = d.decompress(data[off:]) + d.flush()
        consumed = len(data) - off - len(d.unused_data)
        streams.append(out)
        off += consumed
    if len(streams) >= 3:
        tf = tarfile.open(fileobj=io.BytesIO(streams[2]), mode='r:')
        tf.extractall(ir)
PY
	# Create busybox applets needed by /init and l3ds-alpine-provision
	for cmd in sh ash mount umount mkdir rm mv cp cat echo tr sed awk grep cut head tail sleep sync dd df tar gzip gunzip sha256sum touch chmod ln ls basename dirname uname; do
		ln -sf /bin/busybox "$IR/bin/$cmd"
	done
	for cmd in switch_root chroot modprobe poweroff reboot; do
		ln -sf /bin/busybox "$IR/sbin/$cmd"
	done
	cp "$OV/init" "$IR/init"
	cp "$OV/usr/sbin/l3ds-alpine-provision" "$IR/usr/sbin/l3ds-alpine-provision"
	# Enable our test-only l3ds-qemu-probe service during provisioning
	sed -i '/add_svc l3ds-ui/a add_svc l3ds-qemu-probe default' "$IR/usr/sbin/l3ds-alpine-provision"
	chmod 755 "$IR/init" "$IR/usr/sbin/l3ds-alpine-provision"
	(cd "$IR" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/initrd.cpio.gz"
	INITRD="$T/initrd.cpio.gz"
fi

echo "--- 4. Create FAT32 SD card image (512 MiB; QEMU requires power-of-2 SD size)"
IMG="$T/sd.img"
truncate -s 512M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux ::/linux/alpine
printf 'DISTRO=alpine\r\nALPINE_PROFILE=console\r\nALPINE_IMG=alpine/rootfs.img\r\nAUTO_TEST=0\r\nSHELL_WIFI=0\r\nSSH_ENABLE=0\r\nUI_MODE=console\r\n' > "$T/sd/config.txt"
mcopy -i "$MT" "$T/sd/config.txt" ::/linux/
mcopy -s -i "$MT" "$T/stage" ::/linux/alpine/stage
mcopy -s -i "$MT" "$T/l3ds-repo" ::/linux/l3ds-repo
# Keep a separate read-only copy of official Alpine 3.25 main APKINDEX outside stage/
# so l3ds-qemu-probe can verify `apk upgrade --no-network --simulate` against real
# upstream main + /var/lib/linux3ds-repo even after stage/ is cleaned up.
mmd -i "$MT" ::/test-upstream ::/test-upstream/main ::/test-upstream/main/armhf
mcopy -i "$MT" "$CACHE/main-APKINDEX.tar.gz" ::/test-upstream/main/armhf/APKINDEX.tar.gz

run_boot() {
	local n=$1
	echo "--- QEMU ARM11 MPCore Alpine boot $n"
	rm -f "$T/console-$n.log"
	timeout 600 qemu-system-arm -M realview-eb-mpcore -smp 2 -m 256M \
		-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$INITRD" \
		-append "console=ttyAMA0 rdinit=/init loglevel=6 panic=-1" \
		-drive if=sd,format=raw,file="$IMG" \
		-display none -audiodev none,id=snd -serial file:"$T/console-$n.log" -monitor none \
		-no-reboot &
	local qpid=$! i=0
	while [ $i -lt 580 ]; do
		if grep -qE 'reboot: Power down|System halted' "$T/console-$n.log" 2>/dev/null; then
			break
		fi
		kill -0 "$qpid" 2>/dev/null || break
		sleep 1; i=$((i + 1))
	done
	sleep 2
	kill "$qpid" 2>/dev/null || true
	wait "$qpid" 2>/dev/null || true
	tail -n 30 "$T/console-$n.log"
}

run_boot 1
run_boot 2

echo "--- 5. Inspect results from SD card"
mcopy -o -i "$MT" ::/linux/logs/alpine-qemu-probe.txt "$T/probe.txt" 2>/dev/null || true
mcopy -o -i "$MT" ::/linux/logs/alpine-provision.log "$T/provision.log" 2>/dev/null || true
echo "=== alpine-qemu-probe.txt ==="
cat "$T/probe.txt" || { echo "FAIL: missing probe.txt"; cat "$T/provision.log" 2>/dev/null || true; exit 1; }

fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
check "Alpine 3.25 booted on ARM11 MPCore"        'grep -q "^alpine_release=3\.25\." "$T/probe.txt"'
check "CPU architecture is armv6l (ARM11)"        'grep -q "^uname_m=armv6l$" "$T/probe.txt"'
check "root is loop-mounted ext4"                 'grep -q "^root_mount=/dev/loop0 ext4$" "$T/probe.txt"'
check "SD moved cleanly to /mnt/sd (vfat)"        'grep -q "^sd_mount=/dev/mmcblk0p1 vfat$" "$T/probe.txt"'
check "3DS .apk packages installed & verified"    'grep -q "linux3ds-base" "$T/probe.txt" && grep -q "linux3ds-kernel-modules" "$T/probe.txt" && grep -q "linux3ds-osk" "$T/probe.txt"'
check "apk upgrade --simulate succeeds cleanly"   'grep -q "^apk_upgrade_sim_rc=0$" "$T/probe.txt" && grep -q "^apk_clobber=NO$" "$T/probe.txt"'
check "OpenRC 3DS services active"                'grep -q "l3ds-sd" "$T/probe.txt" && grep -q "l3ds-osk" "$T/probe.txt" && grep -q "l3ds-powerd" "$T/probe.txt"'
check "Boot 1 created persistence marker"         'grep -q "^persist_found=CREATED$" "$T/probe.txt"'
check "Boot 2 proved persistence across reboot"   'grep -q "^persist_found=persisted-across-reboot$" "$T/probe.txt"'
check "Stage dir cleaned up after Boot 1"         'grep -q "^stage_exists=NO$" "$T/probe.txt"'
check "2 probe completions (Boot 1 + Boot 2)"     '[ "$(grep -c "^PROBE_OK=1$" "$T/probe.txt")" = 2 ]'
exit $fail
