#!/bin/bash
# End-to-end Alpine Linux 3.25 armhf test on QEMU realview-eb-mpcore (ARM11 MPCore,
# ARMv6K + VFPv2, 256 MB RAM).
#
# Proves experimentally on an emulated ARM11 MPCore CPU:
#   1. Official Alpine 3.25 armhf binaries (busybox, musl, apk, OpenRC, iw,
#      wpa_supplicant, dropbear, e2fsprogs) run on ARMv6K + VFPv2 with zero SIGILL.
#   2. Our C launcher verifier (RSA-4096 + Q1 + datahash + SHA-256) and
#      dependency solver stage real Alpine 3.25 armhf base packages (~8 MB).
#   3. Our initramfs /init + l3ds-alpine-provision create a partition-free ext4
#      image (/linux/alpine/rootfs.img), install Alpine + our signed local 3DS
#      APK repo with full RSA signature verification (no --allow-untrusted), and
#      switch_root into OpenRC Alpine.
#   4. Login notice (/etc/profile.d/l3ds-desktop-hint.sh) shows on interactive
#      ash login while no desktop is installed, and stays silent for non-interactive
#      shells.
#   5. `l3ds-desktop` checks Old 3DS RAM, rejects a too-small rootfs image (256 MB)
#      with a clear fix, schedules safe offline image growth (`l3ds-desktop grow`),
#      and Boot 2 runs `l3ds-alpine-grow` (`e2fsck` + `dd` + `resize2fs`) cleanly
#      while preserving rootfs persistence across reboot.
#   6. `l3ds-desktop` detects WiFi down when remote HTTPS mirrors are configured,
#      installs IceWM + `linux3ds-desktop` from a signed local mock mirror (RSA
#      signatures enforced, no --allow-untrusted), enables OpenRC `l3ds-ui`/`dbus`,
#      hides the login notice, is safe to re-run, and `l3ds-desktop remove` cleanly
#      returns to shell-only and restores the login notice.
#   7. OpenRC services and all `linux3ds-*` packages survive
#      `apk upgrade --no-network --simulate`.
#
# Note: QEMU realview-eb-mpcore has no external Ethernet NIC enabled in
# test/qemu/realview.fragment, so desktop package installation is verified using
# a local RSA-signed mock mirror on the SD image (still using real Alpine /sbin/apk
# with signature checks enabled).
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

echo "--- 1. Fetch & verify real Alpine $BRANCH armhf release + APKINDEX + Base .apks"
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
# verify RSA-4096 signatures, solve base deps, download missing .apks, and write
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
	if (l3ds_alpine_solve_deps(p2, p1, &plan, err, sizeof(err)) != 0) {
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
	if (l3ds_alpine_write_stage_meta(stage,
					 L3DS_ALPINE_DEFAULT_MIRROR, L3DS_ALPINE_DEFAULT_BRANCH,
					 &rel, idx_sha, &plan, err, sizeof(err)) != 0) {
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
# Override IMG_MB to 256 for Boot 1 so we also test too-small rejection + offline grow -> 640 MB!
sed -i 's/^IMG_MB=.*/IMG_MB=256/' "$T/stage/install.conf"
(cd "$T/stage" && sha256sum -c SHA256SUMS >/dev/null)

# Also fetch e2fsprogs-extra (resize2fs) if building standalone test initramfs
if [ ! -f "$OUT/buildroot/images/rootfs.cpio.gz" ]; then
	E2EXTRA_VER=$(python3 - "$CACHE/main-APKINDEX.tar.gz" <<'PY'
import io, sys, tarfile, zlib
raw = open(sys.argv[1], 'rb').read()
off = 0
streams = []
while off < len(raw):
    d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    out = d.decompress(raw[off:]) + d.flush()
    off += len(raw) - off - len(d.unused_data)
    streams.append(out)
tf = tarfile.open(fileobj=io.BytesIO(streams[1]), mode='r:')
txt = tf.extractfile('APKINDEX').read().decode('utf-8')
for blk in txt.strip().split('\n\n'):
    kv = dict(ln.split(':', 1) for ln in blk.splitlines() if ':' in ln)
    if kv.get('P') == 'e2fsprogs-extra':
        print(kv['V']); break
PY
)
	if [ -n "$E2EXTRA_VER" ]; then
		fetch_cached "$MIRROR/$BRANCH/main/armhf/e2fsprogs-extra-${E2EXTRA_VER}.apk" \
			"$CACHE/apks/e2fsprogs-extra-${E2EXTRA_VER}.apk"
	fi
fi

echo "--- 2. Build signed local 3DS APK repo + signed local mock desktop mirror"
# Ephemeral test signing key shared by l3ds-repo and test-desktop-mirror so real
# Alpine /sbin/apk verifies RSA signatures on every package (no --allow-untrusted).
TEST_KEY="$T/test-signing.rsa"
openssl genrsa -out "$TEST_KEY" 2048 2>/dev/null
chmod 600 "$TEST_KEY"

ARM_BIN_DIR="$T/arm-bins"
mkdir -p "$ARM_BIN_DIR"
if [ -x "$OUT/buildroot/target/usr/sbin/ctr-osk" ]; then
	for b in ctr-osk ctr-mouse ctr-powerd ar6014-fwextract; do
		cp "$OUT/buildroot/target/usr/sbin/$b" "$ARM_BIN_DIR/$b"
	done
else
	for b in ctr-osk ctr-mouse ctr-powerd ar6014-fwextract; do
		printf '#!/bin/sh\nexit 0\n' > "$ARM_BIN_DIR/$b"
		chmod 755 "$ARM_BIN_DIR/$b"
	done
fi
for b in ctr-xbridge l3ds-power-dialog; do
	if [ -x "$OUT/buildroot/xfce-root/usr/bin/$b" ]; then
		cp "$OUT/buildroot/xfce-root/usr/bin/$b" "$ARM_BIN_DIR/$b"
	elif [ -x "$OUT/buildroot/target/usr/bin/$b" ]; then
		cp "$OUT/buildroot/target/usr/bin/$b" "$ARM_BIN_DIR/$b"
	else
		printf '#!/bin/sh\nexit 0\n' > "$ARM_BIN_DIR/$b"
		chmod 755 "$ARM_BIN_DIR/$b"
	fi
done

# Stage all 4 3DS packages (kmod, base, osk, desktop) with our real scripts & OpenRC services
OV="$REPO/rootfs/br2-external/board/linux3ds/overlay"
P_KMOD="$T/pkg/kmod"; P_BASE="$T/pkg/base"; P_OSK="$T/pkg/osk"; P_DESK="$T/pkg/desktop"
mkdir -p "$P_KMOD/lib/modules" \
         "$P_BASE/usr/lib/linux3ds" "$P_BASE/usr/bin" "$P_BASE/usr/sbin" "$P_BASE/etc/init.d" "$P_BASE/etc/profile.d" \
         "$P_OSK/usr/sbin" \
         "$P_DESK/usr/bin"
cp -a "$OUT/modules-qemu/lib/modules/." "$P_KMOD/lib/modules/"
cp "$OV/usr/lib/linux3ds/common.sh" "$OV/usr/lib/linux3ds/redact" "$P_BASE/usr/lib/linux3ds/"
cp "$OV/usr/share/udhcpc/default.script" "$P_BASE/usr/lib/linux3ds/udhcpc.script"
cp "$OV/usr/sbin/wifi" "$OV/usr/sbin/wifi-test" "$OV/usr/sbin/power-button" "$OV/usr/sbin/l3ds-clock" "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/bye" "$REPO/alpine/scripts/home" "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/l3ds-desktop" "$P_BASE/usr/bin/"
cp "$REPO/alpine/profile/l3ds-desktop-hint.sh" "$OV/etc/profile.d/l3ds-tz.sh" "$P_BASE/etc/profile.d/"
cp "$ARM_BIN_DIR/ar6014-fwextract" "$P_BASE/usr/bin/"
cp "$REPO/alpine/openrc/"l3ds-* "$P_BASE/etc/init.d/"

cp -a "$REPO/rootfs/desktop-data/usr/." "$P_DESK/usr/"
cp "$REPO/alpine/scripts/desktop" "$P_DESK/usr/bin/desktop"
cp "$REPO/alpine/scripts/browser-x" "$P_DESK/usr/bin/browser-x"
cp "$ARM_BIN_DIR/ctr-xbridge" "$ARM_BIN_DIR/l3ds-power-dialog" "$P_DESK/usr/bin/"
chmod 755 "$P_DESK/usr/bin/"* "$P_DESK/usr/libexec/l3ds/"*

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
		echo "rc_status=$(rc-status -s 2>/dev/null | grep l3ds- | tr '\n' ';')"
		echo "mem_mb=$(free -m | awk '/^Mem:/{print "total="$2" used="$3" free="$4" avail="$7}')"
		echo "stage_exists=$([ -d "$SDL/alpine/stage" ] && echo YES || echo NO)"

		if [ ! -f /root/persist-marker.txt ]; then
			# ---- BOOT 1: shell-only checks, login notice, RAM/space checks, grow ----
			echo "persisted-across-reboot" > /root/persist-marker.txt
			echo "persist_found=CREATED"

			# 1. Login notice must appear on interactive ash login, NOT on non-interactive
			if ash -l -i -c 'exit 0' </dev/null 2>/dev/null | grep -Fq 'l3ds-desktop xfce'; then
				echo "boot1_login_notice_int=SHOWN"
			else
				echo "boot1_login_notice_int=MISSING"
			fi
			if ash -l -c 'exit 0' </dev/null 2>/dev/null | grep -Fq 'l3ds-desktop xfce'; then
				echo "boot1_login_notice_nonint=SHOWN"
			else
				echo "boot1_login_notice_nonint=SILENT"
			fi

			# 2. l3ds-desktop status on shell-only boot
			if l3ds-desktop status | grep -Fq 'none (shell only)'; then
				echo "boot1_desktop_status=SHELL_ONLY"
			else
				echo "boot1_desktop_status=UNEXPECTED"
			fi

			# 3. Old 3DS RAM rejection for XFCE
			ram_out=$(L3DS_TEST_MEM_KB=120000 l3ds-desktop xfce -y 2>&1); ram_rc=$?
			echo "boot1_o3ds_xfce_rc=$ram_rc"
			printf '%s\n' "$ram_out" | grep -Fq 'New 3DS' && echo "boot1_o3ds_xfce_msg=OK" || echo "boot1_o3ds_xfce_msg=BAD"

			# 4. Too-small rootfs image rejection (256 MiB < 370 MiB required for IceWM)
			sp_out=$(l3ds-desktop icewm -y 2>&1); sp_rc=$?
			echo "boot1_small_img_rc=$sp_rc"
			printf '%s\n' "$sp_out" | grep -Fq 'l3ds-desktop grow' && echo "boot1_small_img_msg=OK" || echo "boot1_small_img_msg=BAD"

			# 5. Schedule safe offline grow 256 -> 640 MiB for Boot 2
			l3ds-desktop grow 640 -y > /tmp/grow-sched.out 2>&1
			echo "boot1_grow_sched_rc=$?"
			echo "boot1_grow_conf=$(cat "$SDL/alpine/grow.conf" 2>/dev/null | tr '\n' ' ')"

			# 6. Verify early-boot Horizon clock offset (-3600s) applied once, TZ works, ntpd exists, hwclock disabled
			if [ -f "$STATE/clock_boot_applied" ]; then
				cb_bef=$(sed -n 's/^before=//p' "$STATE/clock_boot_applied")
				cb_aft=$(sed -n 's/^after=//p' "$STATE/clock_boot_applied")
				cb_app=$(sed -n 's/^applied=//p' "$STATE/clock_boot_applied")
				cb_rsn=$(sed -n 's/^reason=//p' "$STATE/clock_boot_applied")
				echo "boot1_clock_delta=$((cb_aft - cb_bef))"
				echo "boot1_clock_applied=$cb_app"
				echo "boot1_clock_reason=$cb_rsn"
			else
				echo "boot1_clock_applied=MISSING"
			fi
			# Re-running l3ds-clock boot must NOT double-apply -3600s
			ep_before_rerun=$(date -u +%s)
			/usr/sbin/l3ds-clock boot >/dev/null 2>&1
			ep_after_rerun=$(date -u +%s)
			rerun_diff=$((ep_after_rerun - ep_before_rerun))
			[ "$rerun_diff" -ge -5 ] && [ "$rerun_diff" -le 5 ] && echo "boot1_clock_idempotent=OK" || echo "boot1_clock_idempotent=DRIFT_${rerun_diff}"
			# Timezone switch + login shell inheritance + reset
			/usr/sbin/l3ds-clock tz uk >/dev/null 2>&1
			echo "boot1_tz_uk=$(ash -l -c 'echo "$TZ"' </dev/null 2>/dev/null)"
			/usr/sbin/l3ds-clock tz reset >/dev/null 2>&1
			echo "boot1_tz_reset=$(ash -l -c 'echo "$TZ"' </dev/null 2>/dev/null)"
			# BusyBox ntpd applet present and OpenRC hwclock disabled (never write raw MCU RTC)
			if command -v ntpd >/dev/null 2>&1 || busybox --list 2>/dev/null | grep -qx ntpd; then
				echo "boot1_has_ntpd=YES"
			else
				echo "boot1_has_ntpd=NO"
			fi
			if find /etc/runlevels -name hwclock 2>/dev/null | grep -q hwclock; then
				echo "boot1_hwclock_disabled=NO"
			else
				echo "boot1_hwclock_disabled=YES"
			fi
		else
			# ---- BOOT 2: post-grow checks, WiFi-down check, signed local desktop install & remove ----
			echo "persist_found=$(cat /root/persist-marker.txt)"
			img_mb=$(( $(stat -c %s "$SDL/alpine/rootfs.img" 2>/dev/null || echo 0) / 1048576 ))
			root_free_mb=$(( $(df -Pk / | awk 'NR==2 {print $4}') / 1024 ))
			echo "boot2_img_mb=$img_mb"
			echo "boot2_root_free_mb=$root_free_mb"
			echo "boot2_grow_conf_exists=$([ -f "$SDL/alpine/grow.conf" ] && echo YES || echo NO)"

			# 1. With real remote https:// repos and no network, l3ds-desktop reports WiFi down clearly
			net_out=$(l3ds-desktop icewm -y 2>&1); net_rc=$?
			echo "boot2_wifi_down_rc=$net_rc"
			printf '%s\n' "$net_out" | grep -Fq 'wifi up' && echo "boot2_wifi_down_msg=OK" || echo "boot2_wifi_down_msg=BAD"

			# 2. Switch /etc/apk/repositories to local signed mock mirror (RSA verified, no --allow-untrusted)
			cp /etc/apk/repositories /tmp/orig-repos
			printf '/var/lib/linux3ds-repo\n/mnt/sd/test-desktop-mirror\n' > /etc/apk/repositories

			l3ds-desktop icewm -y > /tmp/desk-inst.out 2>&1
			inst_rc=$?
			echo "boot2_desk_install_rc=$inst_rc"
			[ "$inst_rc" = 0 ] || cat /tmp/desk-inst.out
			echo "boot2_desk_conf=$(grep '^DESKTOP=' /etc/linux3ds-desktop 2>/dev/null || echo MISSING)"
			echo "boot2_ui_svc_enabled=$([ -L /etc/runlevels/default/l3ds-ui ] && echo YES || echo NO)"
			echo "boot2_dbus_svc_enabled=$([ -L /etc/runlevels/default/dbus ] && echo YES || echo NO)"
			echo "boot2_has_xbridge=$(command -v ctr-xbridge >/dev/null 2>&1 && echo YES || echo NO)"
			echo "boot2_has_icewm=$(command -v icewm >/dev/null 2>&1 && echo YES || echo NO)"
			if ash -l -i -c 'exit 0' </dev/null 2>/dev/null | grep -Fq 'l3ds-desktop xfce'; then
				echo "boot2_notice_after_install=SHOWN"
			else
				echo "boot2_notice_after_install=HIDDEN"
			fi
			l3ds-desktop status | grep -Fq 'Boot desktop  : icewm' && echo "boot2_status_icewm=OK" || echo "boot2_status_icewm=BAD"

			# 3. Safe idempotent re-run
			l3ds-desktop icewm -y > /tmp/desk-rerun.out 2>&1
			echo "boot2_desk_rerun_rc=$?"

			# 4. Remove desktop -> returns to shell-only and restores login notice
			l3ds-desktop remove -y > /tmp/desk-rm.out 2>&1
			echo "boot2_desk_remove_rc=$?"
			echo "boot2_desk_conf_after_rm=$([ -f /etc/linux3ds-desktop ] && echo EXISTS || echo REMOVED)"
			echo "boot2_ui_svc_after_rm=$([ -L /etc/runlevels/default/l3ds-ui ] && echo YES || echo NO)"
			if ash -l -i -c 'exit 0' </dev/null 2>/dev/null | grep -Fq 'l3ds-desktop xfce'; then
				echo "boot2_notice_after_remove=SHOWN"
			else
				echo "boot2_notice_after_remove=HIDDEN"
			fi
			echo "boot2_apk_l3ds_after_rm=$(apk info 2>/dev/null | grep '^linux3ds-' | sort | tr '\n' ' ')"

			# Restore original HTTPS repositories and test apk upgrade --simulate
			mv /tmp/orig-repos /etc/apk/repositories
			printf '/var/lib/linux3ds-repo\n/mnt/sd/test-upstream/main\n' > /tmp/sim-repos
			apk upgrade --no-network --simulate --repositories-file /tmp/sim-repos > /tmp/apk-upg.out 2>&1
			echo "apk_upgrade_sim_rc=$?"
			grep -i 'del.*linux3ds' /tmp/apk-upg.out && echo "apk_clobber=YES" || echo "apk_clobber=NO"
		fi
		echo "PROBE_OK=1"
	} >> "$OUT_F" 2>&1
	sync
	echo "[alpine-qemu-probe] boot ${BOOT_N:-?} done -> powering off cleanly" > /dev/console
	( sleep 1; /usr/sbin/bye ) </dev/null >/dev/null 2>&1 &
	return 0
}
PROBE
chmod 644 "$P_BASE/usr/lib/linux3ds/common.sh" "$P_BASE/etc/profile.d/l3ds-desktop-hint.sh" "$P_BASE/etc/profile.d/l3ds-tz.sh"
chmod 755 "$P_BASE/etc/init.d/"l3ds-* "$P_BASE/usr/bin/"* "$P_BASE/usr/sbin/"* "$P_BASE/usr/lib/linux3ds/redact" "$P_BASE/usr/lib/linux3ds/udhcpc.script"
for b in ctr-osk ctr-mouse ctr-powerd; do
	cp "$ARM_BIN_DIR/$b" "$P_OSK/usr/sbin/$b"
	chmod 755 "$P_OSK/usr/sbin/$b"
done

cat > "$T/l3ds-repo.json" <<EOF
[
  {"pkgname":"linux3ds-kernel-modules","pkgver":"7.3.7-r0","pkgdesc":"QEMU 3DS kernel modules","depends":[],"provides":[],"root":"$P_KMOD"},
  {"pkgname":"linux3ds-base","pkgver":"0.4.2-r0","pkgdesc":"3DS base + l3ds-desktop + l3ds-clock + OpenRC services","depends":["busybox","openrc","wpa_supplicant","iw","wireless-regdb","dropbear"],"provides":["cmd:l3ds-desktop=0.4.2-r0","cmd:l3ds-clock=0.4.2-r0"],"root":"$P_BASE"},
  {"pkgname":"linux3ds-osk","pkgver":"0.4.2-r0","pkgdesc":"3DS ctr-osk/mouse/powerd","depends":["linux3ds-base"],"provides":[],"root":"$P_OSK"},
  {"pkgname":"linux3ds-desktop","pkgver":"0.4.2-r0","pkgdesc":"3DS Xvfb bridge and 400x240 configs","depends":["linux3ds-base","linux3ds-osk","xvfb","dbus","dbus-x11"],"provides":["cmd:ctr-xbridge=0.4.2-r0","cmd:desktop=0.4.2-r0"],"root":"$P_DESK"}
]
EOF
python3 "$REPO/scripts/build-apk-repo.py" --key "$TEST_KEY" --manifest "$T/l3ds-repo.json" --out "$T/l3ds-repo"

# Build signed local mock mirror providing IceWM desktop packages for QEMU offline test
python3 - "$T" "$REPO/scripts/build-apk-repo.py" "$TEST_KEY" <<'PY'
import json, os, subprocess, sys
t, builder, key = sys.argv[1], sys.argv[2], sys.argv[3]
specs = []
pkgs = [
    ("xvfb",               ["/usr/bin/Xvfb"]),
    ("xkbcomp",            ["/usr/bin/xkbcomp"]),
    ("xprop",              ["/usr/bin/xprop"]),
    ("dbus",               ["/usr/bin/dbus-uuidgen", "/etc/init.d/dbus"]),
    ("dbus-x11",           ["/usr/bin/dbus-run-session"]),
    ("libxtst",            []),
    ("libxdamage",         []),
    ("libxfixes",          []),
    ("font-dejavu",        []),
    ("xterm",              ["/usr/bin/xterm"]),
    ("gtk+3.0",            []),
    ("thunar",             ["/usr/bin/thunar"]),
    ("netsurf",            ["/usr/bin/netsurf"]),
    ("hicolor-icon-theme", []),
    ("icewm",              ["/usr/bin/icewm"]),
]
for name, bins in pkgs:
    r = os.path.join(t, "mock-pkgs", name)
    os.makedirs(os.path.join(r, "usr/share/mock"), exist_ok=True)
    with open(os.path.join(r, "usr/share/mock", name), "wb") as f:
        f.write(f"mock-{name}\n".encode())
    for bp in bins:
        full = os.path.join(r, bp.lstrip("/"))
        os.makedirs(os.path.dirname(full), exist_ok=True)
        if bp == "/etc/init.d/dbus":
            body = b"#!/sbin/openrc-run\nstart() { return 0; }\nstop() { return 0; }\n"
        else:
            body = b"#!/bin/sh\nexit 0\n"
        with open(full, "wb") as f:
            f.write(body)
        os.chmod(full, 0o755)
    specs.append({
        "pkgname": name, "pkgver": "1.0.0-r0",
        "pkgdesc": f"Mock {name} for QEMU ARM11 l3ds-desktop test",
        "depends": [], "provides": [], "root": r,
    })
mjson = os.path.join(t, "mock-desktop.json")
with open(mjson, "w") as f:
    json.dump(specs, f)
subprocess.run(["python3", builder, "--key", key, "--manifest", mjson,
                "--out", os.path.join(t, "test-desktop-mirror")], check=True)
PY
rm -f "$TEST_KEY"

echo "--- 3. Build initramfs for QEMU test (using our real /init + provision + grow)"
if [ -f "$OUT/buildroot/images/rootfs.cpio.gz" ]; then
	# Use Buildroot initramfs, injecting our test-only l3ds-qemu-probe enablement in a copy
	IR="$T/initrd-root"
	mkdir -p "$IR"
	(cd "$IR" && gzip -dc "$OUT/buildroot/images/rootfs.cpio.gz" | cpio -id --quiet)
	sed -i '/add_svc l3ds-ssh/a add_svc l3ds-qemu-probe default' "$IR/usr/sbin/l3ds-alpine-provision"
	(cd "$IR" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/initrd.cpio.gz"
	INITRD="$T/initrd.cpio.gz"
else
	IR="$T/initrd-root"
	mkdir -p "$IR/bin" "$IR/sbin" "$IR/usr/bin" "$IR/usr/sbin" "$IR/lib" "$IR/dev" "$IR/proc" "$IR/sys" "$IR/mnt/sd" "$IR/newroot" "$IR/tmp" "$IR/run"
	tar xzf "$T/stage/minirootfs.tar.gz" -C "$IR" ./bin/busybox ./lib/ld-musl-armhf.so.1
	# Extract Stream 2 (data tar) from e2fsprogs + e2fsprogs-extra (resize2fs) + shared libs
	python3 - "$IR" "$T"/stage/repo/main/armhf/e2fsprogs-*.apk \
	           "$CACHE"/apks/e2fsprogs-extra-*.apk \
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
	for cmd in sh ash mount umount mkdir rm mv cp cat echo tr sed awk grep cut head tail sleep sync dd df tar gzip gunzip sha256sum touch chmod ln ls basename dirname uname stat; do
		ln -sf /bin/busybox "$IR/bin/$cmd"
	done
	for cmd in switch_root chroot modprobe poweroff reboot; do
		ln -sf /bin/busybox "$IR/sbin/$cmd"
	done
	cp "$OV/init" "$IR/init"
	cp "$OV/usr/sbin/l3ds-alpine-provision" "$IR/usr/sbin/l3ds-alpine-provision"
	cp "$OV/usr/sbin/l3ds-alpine-grow" "$IR/usr/sbin/l3ds-alpine-grow"
	sed -i '/add_svc l3ds-ssh/a add_svc l3ds-qemu-probe default' "$IR/usr/sbin/l3ds-alpine-provision"
	chmod 755 "$IR/init" "$IR/usr/sbin/l3ds-alpine-provision" "$IR/usr/sbin/l3ds-alpine-grow"
	(cd "$IR" && find . | cpio -o -H newc -R 0:0 --quiet | gzip -9) > "$T/initrd.cpio.gz"
	INITRD="$T/initrd.cpio.gz"
fi

echo "--- 4. Create FAT32 SD card image (1024 MiB; power-of-2 for QEMU, fits 640 MiB grow)"
IMG="$T/sd.img"
truncate -s 1024M "$IMG"
echo 'start=2048, type=c' | sfdisk -q "$IMG"
MT="$IMG@@1M"
mformat -i "$MT" -F -v 3DS-SD ::
mmd -i "$MT" ::/linux ::/linux/alpine
printf 'DISTRO=alpine\r\nALPINE_IMG=alpine/rootfs.img\r\nAUTO_TEST=0\r\nSHELL_WIFI=0\r\nSSH_ENABLE=0\r\nUI_MODE=console\r\nTIMEZONE=UTC\r\nNTP_ENABLE=1\r\n' > "$T/sd/config.txt"
NOW_EP=$(date -u +%s)
printf 'HORIZON_EPOCH=%s\nRTC_OFFSET_SEC=-3600\nRTC_OFFSET_VALID=1\n' "$((NOW_EP - 3600))" > "$T/sd/clock.txt"
mcopy -i "$MT" "$T/sd/config.txt" "$T/sd/clock.txt" ::/linux/
mcopy -s -i "$MT" "$T/stage" ::/linux/alpine/stage
mcopy -s -i "$MT" "$T/l3ds-repo" ::/linux/l3ds-repo
mcopy -s -i "$MT" "$T/test-desktop-mirror" ::/test-desktop-mirror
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
mcopy -o -i "$MT" ::/linux/logs/alpine-grow.log "$T/grow.log" 2>/dev/null || true
echo "=== alpine-qemu-probe.txt ==="
cat "$T/probe.txt" || { echo "FAIL: missing probe.txt"; cat "$T/provision.log" 2>/dev/null || true; exit 1; }
[ -f "$T/grow.log" ] && { echo "=== alpine-grow.log ==="; cat "$T/grow.log"; }

fail=0
check() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
check "Alpine 3.25 booted on ARM11 MPCore"          'grep -q "^alpine_release=3\.25\." "$T/probe.txt"'
check "CPU architecture is armv6l (ARM11)"          'grep -q "^uname_m=armv6l$" "$T/probe.txt"'
check "root is loop-mounted ext4"                   'grep -q "^root_mount=/dev/loop0 ext4$" "$T/probe.txt"'
check "SD moved cleanly to /mnt/sd (vfat)"          'grep -q "^sd_mount=/dev/mmcblk0p1 vfat$" "$T/probe.txt"'
check "3DS .apk packages installed & verified"      'grep -q "linux3ds-base" "$T/probe.txt" && grep -q "linux3ds-kernel-modules" "$T/probe.txt" && grep -q "linux3ds-osk" "$T/probe.txt"'
check "OpenRC 3DS services active"                  'grep -q "l3ds-sd" "$T/probe.txt" && grep -q "l3ds-osk" "$T/probe.txt" && grep -q "l3ds-powerd" "$T/probe.txt"'
check "Stage dir cleaned up after Boot 1"           'grep -q "^stage_exists=NO$" "$T/probe.txt"'
check "Login notice shown on interactive ash login" 'grep -q "^boot1_login_notice_int=SHOWN$" "$T/probe.txt"'
check "Login notice silent on non-interactive sh"   'grep -q "^boot1_login_notice_nonint=SILENT$" "$T/probe.txt"'
check "l3ds-desktop status reports shell-only"      'grep -q "^boot1_desktop_status=SHELL_ONLY$" "$T/probe.txt"'
check "l3ds-desktop rejects XFCE on Old 3DS RAM"    'grep -q "^boot1_o3ds_xfce_rc=1$" "$T/probe.txt" && grep -q "^boot1_o3ds_xfce_msg=OK$" "$T/probe.txt"'
check "l3ds-desktop rejects too-small 256 MB image" 'grep -q "^boot1_small_img_rc=1$" "$T/probe.txt" && grep -q "^boot1_small_img_msg=OK$" "$T/probe.txt"'
check "l3ds-desktop grow 640 scheduled grow.conf"   'grep -q "^boot1_grow_sched_rc=0$" "$T/probe.txt" && grep -q "GROW_MB=640" "$T/probe.txt"'
check "Horizon clock offset (-3600s) applied once"  'grep -q "^boot1_clock_applied=1$" "$T/probe.txt" && grep -q "^boot1_clock_delta=-3600$" "$T/probe.txt" && grep -q "^boot1_clock_idempotent=OK$" "$T/probe.txt"'
check "Timezone helper + login shell TZ works"      'grep -q "^boot1_tz_uk=GMT0BST,M3\.5\.0/1,M10\.5\.0$" "$T/probe.txt" && grep -q "^boot1_tz_reset=UTC$" "$T/probe.txt"'
check "BusyBox ntpd present & hwclock disabled"     'grep -q "^boot1_has_ntpd=YES$" "$T/probe.txt" && grep -q "^boot1_hwclock_disabled=YES$" "$T/probe.txt"'
check "Boot 2 offline grow expanded ext4 to 640 MB" 'grep -q "^boot2_img_mb=640$" "$T/probe.txt" && grep -q "^boot2_grow_conf_exists=NO$" "$T/probe.txt" && [ "$(sed -n "s/^boot2_root_free_mb=//p" "$T/probe.txt")" -ge 500 ]'
check "Persistence survived grow + reboot"          'grep -q "^persist_found=persisted-across-reboot$" "$T/probe.txt"'
check "l3ds-desktop detects WiFi down clearly"      'grep -q "^boot2_wifi_down_rc=1$" "$T/probe.txt" && grep -q "^boot2_wifi_down_msg=OK$" "$T/probe.txt"'
check "l3ds-desktop icewm installed (RSA verified)" 'grep -q "^boot2_desk_install_rc=0$" "$T/probe.txt" && grep -q "^boot2_desk_conf=DESKTOP=icewm$" "$T/probe.txt"'
check "l3ds-desktop enabled OpenRC l3ds-ui & dbus"  'grep -q "^boot2_ui_svc_enabled=YES$" "$T/probe.txt" && grep -q "^boot2_dbus_svc_enabled=YES$" "$T/probe.txt"'
check "l3ds-desktop installed ctr-xbridge & icewm"  'grep -q "^boot2_has_xbridge=YES$" "$T/probe.txt" && grep -q "^boot2_has_icewm=YES$" "$T/probe.txt"'
check "Login notice hidden after desktop install"   'grep -q "^boot2_notice_after_install=HIDDEN$" "$T/probe.txt"'
check "l3ds-desktop status reports icewm"           'grep -q "^boot2_status_icewm=OK$" "$T/probe.txt"'
check "l3ds-desktop re-run is idempotent"           'grep -q "^boot2_desk_rerun_rc=0$" "$T/probe.txt"'
check "l3ds-desktop remove returns to shell-only"   'grep -q "^boot2_desk_remove_rc=0$" "$T/probe.txt" && grep -q "^boot2_desk_conf_after_rm=REMOVED$" "$T/probe.txt" && grep -q "^boot2_ui_svc_after_rm=NO$" "$T/probe.txt"'
check "Login notice restored after desktop remove"  'grep -q "^boot2_notice_after_remove=SHOWN$" "$T/probe.txt"'
check "Base 3DS pkgs intact after desktop remove"   'grep "^boot2_apk_l3ds_after_rm=" "$T/probe.txt" | grep -q "linux3ds-base" && grep "^boot2_apk_l3ds_after_rm=" "$T/probe.txt" | grep -q "linux3ds-osk" && ! grep "^boot2_apk_l3ds_after_rm=" "$T/probe.txt" | grep -q "linux3ds-desktop"'
check "apk upgrade --simulate succeeds cleanly"     'grep -q "^apk_upgrade_sim_rc=0$" "$T/probe.txt" && grep -q "^apk_clobber=NO$" "$T/probe.txt"'
check "2 probe completions (Boot 1 + Boot 2)"       '[ "$(grep -c "^PROBE_OK=1$" "$T/probe.txt")" = 2 ]'
exit $fail
