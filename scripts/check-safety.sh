#!/bin/bash
# NAND / persistent-storage safety gate for linux3ds-wifi.
#
# The 3DS system eMMC ("NAND") sits on SD/MMC controller 1 port 1
# (0x10006000), which only the ARM9 can reach (3dbrew CONFIG9_Registers,
# CFG9_SDMMCCTL). Linux runs on the ARM11 and uses controller 3 (SD slot,
# 0x10100000) and controller 2 (WiFi, 0x10122000). So NAND can only be
# written if:
#   (a) a kernel driver is pointed at 0x10006000/0x10007000, or
#   (b) the ARM11 asks the ARM9 to do it (PXI -> arm9linuxfw), or
#   (c) the boot loader running on the ARM9 does it itself.
# This script fails the build if any of those paths is open, and also keeps
# the NVRAM SPI flash (system settings / WiFi slots) and raw MCU I2C closed.
#
# usage: check-safety.sh kconfig <.config>
#        check-safety.sh dtb <file.dtb>...
#        check-safety.sh arm9fw <arm9linuxfw.bin>
#        check-safety.sh loader <firm_linux_loader_arm9.elf>
#        check-safety.sh package <sd-card-root-dir>
set -euo pipefail

fail=0
die()  { echo "SAFETY FAIL: $*" >&2; fail=1; }
ok()   { echo "safety ok:   $*"; }

check_kconfig() {
	local cfg=$1
	[ -f "$cfg" ] || { die "no such config $cfg"; return; }
	# options that must be OFF
	for sym in CTR_PXI DEVMEM MTD I2C_CHARDEV UIO; do
		if grep -qE "^CONFIG_${sym}=(y|m)" "$cfg"; then
			die "CONFIG_$sym is enabled in $cfg"
		else
			ok "CONFIG_$sym off"
		fi
	done
	# options that must be ON
	for sym in CTR_NAND_GUARD; do
		if grep -q "^CONFIG_${sym}=y" "$cfg"; then
			ok "CONFIG_$sym=y"
		else
			die "CONFIG_$sym must be y in $cfg"
		fi
	done
	# sanity (not safety): what the WiFi stack needs
	for sym in CTR_SDHC ATH6KL_SDIO CFG80211 BLK_DEV_INITRD; do
		grep -qE "^CONFIG_${sym}=(y|m)" "$cfg" || die "CONFIG_$sym missing (WiFi build broken)"
	done
}

check_dtb() {
	local dtb dts
	for dtb in "$@"; do
		dts=$(dtc -q -I dtb -O dts "$dtb") || { die "cannot decompile $dtb"; continue; }
		# (a) no node mapped onto the ARM9 SD/MMC controllers
		if echo "$dts" | grep -qiE '@1000[67][0-9a-f]{3} \{|reg = <0x1000[67][0-9a-f]{3} '; then
			die "$dtb maps the ARM9 SD/MMC (eMMC) controller"
		else
			ok "$(basename "$dtb"): no node on 0x10006000/0x10007000"
		fi
		# (b) PXI bridge must not exist / be enabled
		if echo "$dts" | grep -q 'nintendo,3ds-pxi'; then
			die "$dtb contains a PXI bridge node"
		else
			ok "$(basename "$dtb"): no PXI node"
		fi
		# NVRAM flash: every spi-nor node must be disabled
		if echo "$dts" | awk '/jedec,spi-nor/{f=1} f&&/status = "disabled"/{d=1} f&&/};/{if(!d)bad=1; f=0; d=0} END{exit !bad}'; then
			die "$dtb has an enabled jedec,spi-nor (NVRAM) node"
		else
			ok "$(basename "$dtb"): NVRAM flash disabled"
		fi
	done
}

check_arm9fw() {
	local bin=$1
	[ -f "$bin" ] || { die "no such file $bin"; return; }
	if grep -aq 'A9LFW-NAND-GUARD-v1' "$bin"; then
		ok "arm9linuxfw has the NAND guard"
	else
		die "$bin was built without the NAND guard patch"
	fi
}

check_loader() {
	local elf=$1
	[ -f "$elf" ] || { die "no such file $elf"; return; }
	local syms
	syms=$(arm-none-eabi-nm "$elf")
	for s in sdmmc_nand_writesectors sdmmc_nand_readsectors f_write f_mkfs disk_write; do
		if echo "$syms" | grep -qw "$s"; then
			die "loader still contains $s"
		else
			ok "loader has no $s"
		fi
	done
}

check_package() {
	local root=$1 f
	[ -d "$root" ] || { die "no such dir $root"; return; }
	# Only these locations may be created on the SD card.
	while IFS= read -r f; do
		case "$f" in
			luma/payloads/*.firm|linux/*|gm9/scripts/*.gm9|README*.txt) ;;
			*) die "package would write unexpected path /$f" ;;
		esac
	done < <(cd "$root" && find . -type f | sed 's|^\./||')
	for f in boot.firm boot9strap luma/config.ini luma/payloads/GodMode9.firm; do
		[ -e "$root/$f" ] && die "package must not contain /$f"
	done
	[ $fail = 0 ] && ok "package only adds a payload, /linux/ and a GM9 script"
}

mode=${1:-}; shift || true
case "$mode" in
	kconfig) check_kconfig "$@" ;;
	dtb)     check_dtb "$@" ;;
	arm9fw)  check_arm9fw "$@" ;;
	loader)  check_loader "$@" ;;
	package) check_package "$@" ;;
	*) echo "usage: $0 kconfig|dtb|arm9fw|loader|package ..." >&2; exit 2 ;;
esac

if [ $fail != 0 ]; then
	echo "*** NAND safety check failed - refusing to continue ***" >&2
	exit 1
fi
