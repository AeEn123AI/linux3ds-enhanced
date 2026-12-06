#!/bin/bash
# NAND / persistent-storage safety gate for linux3ds-enhanced.
#
# The 3DS system eMMC ("NAND") sits on SD/MMC controller 1 port 1
# (0x10006000), which only the ARM9 can reach (3dbrew CONFIG9_Registers,
# CFG9_SDMMCCTL). Linux runs on the ARM11 and uses controller 3 (SD slot,
# 0x10100000) and controller 2 (WiFi, 0x10122000). So NAND can only be
# written if:
#   (a) a kernel driver is pointed at 0x10006000/0x10007000, or
#   (b) the ARM11 asks the ARM9 to do it (PXI -> arm9linuxfw), or
#   (c) the boot loader running on the ARM9 does it itself, or
#   (d) the Horizon CIA launcher writes to a NAND FS archive, CFG block, or AM title.
# This script fails the build if any of those paths is open, and also keeps
# the NVRAM SPI flash (system settings / WiFi slots) and raw MCU I2C closed.
#
# usage: check-safety.sh kconfig <.config>
#        check-safety.sh dtb <file.dtb>...
#        check-safety.sh arm9fw <arm9linuxfw.bin>
#        check-safety.sh loader <firm_linux_loader_arm9.elf>
#        check-safety.sh launcher <launcher.elf> <launcher-src-dir> <cia.rsf>
#        check-safety.sh agb-wrapper <linux3ds_enhanced.firm> <agb_o3ds.firm> <agb_n3ds.firm>
#        check-safety.sh package <sd-card-root-dir>
#        check-safety.sh cia-package <cia-package-dir>
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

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

check_launcher() {
	local elf=$1 srcdir=$2 rsf=$3
	[ -f "$elf" ]    || { die "no such launcher ELF $elf"; return; }
	[ -d "$srcdir" ] || { die "no such launcher src dir $srcdir"; return; }
	[ -f "$rsf" ]    || { die "no such RSF $rsf"; return; }

	# 1. ELF must not link any NAND/CFG/AM/FSPXI/save-format write symbols.
	local syms nm_bin
	nm_bin=$(command -v /opt/devkitpro/devkitARM/bin/arm-none-eabi-nm || command -v arm-none-eabi-nm)
	syms=$("$nm_bin" "$elf")
	local forbidden_syms=(
		CFG_SetConfigInfoBlk4
		CFG_SetConfigInfoBlk8
		CFG_UpdateConfigSavegame
		CFGI_DeleteConfigSavefile
		CFGI_FormatConfig
		CFGI_RestoreSecureInfo
		CFGI_RestoreLocalFriendCodeSeed
		CFGI_ClearParentalControls
		CFGNOR_WriteData
		FSPXI_WriteFile
		FSPXI_CreateFile
		FSPXI_DeleteFile
		FSPXI_RenameFile
		FSPXI_CreateDirectory
		FSPXI_DeleteDirectory
		AM_StartCiaInstall
		AM_FinishCiaInstall
		AM_DeleteTitle
		AM_DeleteAppTitle
		AM_InstallFirm
		FSUSER_FormatSaveData
		FSUSER_CreateSystemSaveData
		FSUSER_DeleteSystemSaveData
		FSUSER_SetThisSaveDataSecureValue
		FSUSER_OpenArchive
	)
	for s in "${forbidden_syms[@]}"; do
		if echo "$syms" | grep -E '^[0-9a-fA-F]+ [TtWw] ' | grep -qw "$s"; then
			# Note: libctru sdmcInit calls FSUSER_OpenArchive internally for ARCHIVE_SDMC only.
			if [ "$s" = "FSUSER_OpenArchive" ]; then
				continue
			fi
			die "launcher ELF defines/links forbidden NAND-write symbol $s"
		fi
	done
	ok "launcher ELF links no CFG/CFGNOR/FSPXI/AM/NAND-write symbols"

	# 2. Source code must never reference raw NAND archives, write flags on
	#    FSUSER_OpenFile*, or write to /boot.firm, boot9strap, FIRM0/1, or /luma/config.ini.
	local src_files
	src_files=$(find "$srcdir" -maxdepth 2 -type f \( -name '*.c' -o -name '*.h' \) ! -name 'font_ui.h' | sort)
	# Strip C block/line comments AND string literals when checking for raw
	# archive identifiers / NAND paths, then also scan raw string literals for
	# nand:/ or raw partition paths.
	local stripped
	stripped=$(python3 -c '
import re, sys
for p in sys.argv[1:]:
    txt = open(p, encoding="utf-8", errors="replace").read()
    txt = re.sub(r"/\*.*?\*/", " ", txt, flags=re.S)
    txt = re.sub(r"//[^\n]*", " ", txt)
    for ln, line in enumerate(txt.splitlines(), 1):
        print(f"{p}:{ln}:{line}")
' $src_files)

	local pat
	for pat in \
		'ARCHIVE_NAND_RW' \
		'ARCHIVE_NAND_RO_WRITE_ACCESS' \
		'ARCHIVE_NAND_CTR_FS' \
		'ARCHIVE_NAND_TWL_FS' \
		'ARCHIVE_NAND_W_FS' \
		'ARCHIVE_SYSTEM_SAVEDATA' \
		'0x1234567[dDfF]' \
		'0x567890[aA][bBeEfF]' \
		'FS_OPEN_WRITE' \
		'FS_OPEN_CREATE' \
		'FSUSER_OpenArchive' \
		'FSUSER_CreateFile' \
		'FSUSER_DeleteFile' \
		'FSUSER_RenameFile' \
		'FSFILE_Write' \
		'CFG_SetConfigInfoBlk' \
		'CFG_UpdateConfigSavegame' \
		'CFGI_' \
		'CFGNOR_' \
		'AM_Install' \
		'AM_Delete' \
		'FIRM0' \
		'FIRM1' \
		'nand:/' \
		'twln:/' \
		'ctrnand:/'
	do
		if echo "$stripped" | grep -qiE "$pat"; then
			die "launcher source matches forbidden pattern '$pat': $(echo "$stripped" | grep -iE "$pat" | head -n1)"
		fi
	done
	ok "launcher source references no NAND write archives, FS_OPEN_WRITE/CREATE, or FIRM0/1"

	# Verify launcher never opens luma/config.ini or boot.firm for writing.
	if echo "$stripped" | grep -E 'fopen\([^)]*(boot\.firm|boot9strap|luma/config\.ini)[^)]*"[^"]*[wa+]' >/dev/null; then
		die "launcher source attempts to open boot.firm/boot9strap/luma/config.ini for writing"
	fi
	if echo "$stripped" | grep -E 'l3ds_write_file_atomic\([^)]*(boot\.firm|boot9strap|config\.ini)' >/dev/null; then
		die "launcher source calls write_file_atomic on boot.firm/boot9strap/config.ini"
	fi
	ok "launcher never writes /boot.firm, boot9strap, or /luma/config.ini"

	# 3. RSF ExHeader permissions must NOT grant NAND write / raw NAND mount access.
	local rsf_clean
	rsf_clean=$(sed 's/#.*//' "$rsf")
	for perm in \
		CtrNandRw CtrNandRoWrite TwlNandData \
		FsMountNand FsMountNandRoWrite FsMountTwln FsMountWnand \
		FsMountCardSpi UseCardSpi DirectSdmcWrite \
		am:sys am:net am:app cfg:nor
	do
		if echo "$rsf_clean" | grep -qw "$perm"; then
			die "RSF $rsf grants forbidden permission/service: $perm"
		fi
	done
	ok "RSF $(basename "$rsf") grants zero NAND write or raw NAND mount permissions"
}

check_agb_wrapper() {
	local src_firm=$1 o3ds=$2 n3ds=$3
	[ -f "$src_firm" ] || { die "no such source firm $src_firm"; return; }
	[ -f "$o3ds" ]     || { die "no such wrapper $o3ds"; return; }
	[ -f "$n3ds" ]     || { die "no such wrapper $n3ds"; return; }
	if python3 "$REPO_DIR/agb_wrapper/validate_agb_wrapper.py" --firm "$src_firm" "$o3ds" "$n3ds" >/dev/null; then
		ok "AGB wrappers validated against Luma v13.3.3/v13.4/v13.5 & match read-only loader"
	else
		die "AGB wrapper validation failed"
	fi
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
	for f in boot.firm boot9strap luma/config.ini luma/agb.firm luma/payloads/GodMode9.firm; do
		[ -e "$root/$f" ] && die "package must not contain /$f"
	done
	[ $fail = 0 ] && ok "package only adds a payload, /linux/ and a GM9 script"
}

check_cia_package() {
	local root=$1 f
	[ -d "$root" ] || { die "no such dir $root"; return; }
	while IFS= read -r f; do
		case "$f" in
			*.cia|README*.txt|BUILD-INFO*.txt) ;;
			*) die "CIA package contains unexpected file $f" ;;
		esac
	done < <(cd "$root" && find . -type f | sed 's|^\./||')
	for f in boot.firm boot9strap luma/config.ini luma/agb.firm; do
		[ -e "$root/$f" ] && die "CIA package must not contain $f"
	done
	[ $fail = 0 ] && ok "CIA package only ships the .cia, README, and BUILD-INFO"
}

mode=${1:-}; shift || true
case "$mode" in
	kconfig)     check_kconfig "$@" ;;
	dtb)         check_dtb "$@" ;;
	arm9fw)      check_arm9fw "$@" ;;
	loader)      check_loader "$@" ;;
	launcher)    check_launcher "$@" ;;
	agb-wrapper) check_agb_wrapper "$@" ;;
	package)     check_package "$@" ;;
	cia-package) check_cia_package "$@" ;;
	*) echo "usage: $0 kconfig|dtb|arm9fw|loader|launcher|agb-wrapper|package|cia-package ..." >&2; exit 2 ;;
esac

if [ $fail != 0 ]; then
	echo "*** NAND safety check failed - refusing to continue ***" >&2
	exit 1
fi
