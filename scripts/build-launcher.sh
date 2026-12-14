#!/bin/bash
# Build the seamless-boot Horizon CIA launcher + package/linux3ds-enhanced-cia.zip.
#
# Requires:
#   - package/sd/ already populated (run scripts/make-package.sh first)
#   - devkitPro / devkitARM + libctru (/opt/devkitpro)
#   - makerom + bannertool in PATH (or /tmp/linux3ds-tools)
set -euo pipefail
. "$(dirname "$0")/env.sh"

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
export PATH="$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH:/tmp/linux3ds-tools"

command -v arm-none-eabi-gcc >/dev/null || { echo "devkitARM missing" >&2; exit 1; }
command -v makerom >/dev/null || { echo "makerom missing (add to PATH or /tmp/linux3ds-tools)" >&2; exit 1; }
command -v bannertool >/dev/null || { echo "bannertool missing (add to PATH or /tmp/linux3ds-tools)" >&2; exit 1; }

SDP="$REPO/package/sd"
[ -f "$SDP/linux/zImage" ] || { echo "Run scripts/make-package.sh first" >&2; exit 1; }
[ -f "$SDP/luma/payloads/linux3ds_enhanced.firm" ] || { echo "missing linux3ds_enhanced.firm in $SDP" >&2; exit 1; }

STAGE="$OUT/launcher-romfs"
AGB_OUT="$OUT/agb-wrapper"
rm -rf "$STAGE" "$AGB_OUT"
mkdir -p "$STAGE/linux" "$STAGE/payload" "$STAGE/gm9" "$STAGE/ssl" "$STAGE/keys"

# 1. Build and validate synthetic AGB_FIRM wrappers for O3DS and N3DS
python3 "$REPO/agb_wrapper/build_agb_wrapper.py" \
	--firm "$SDP/luma/payloads/linux3ds_enhanced.firm" \
	--output-dir "$AGB_OUT"
"$REPO/scripts/check-safety.sh" agb-wrapper \
	"$SDP/luma/payloads/linux3ds_enhanced.firm" \
	"$AGB_OUT/agb_o3ds.firm" \
	"$AGB_OUT/agb_n3ds.firm"

# 2. Populate romfs staging tree
cp "$SDP/luma/payloads/linux3ds_enhanced.firm" "$STAGE/payload/"
cp "$AGB_OUT/agb_o3ds.firm" "$STAGE/payload/"
cp "$AGB_OUT/agb_n3ds.firm" "$STAGE/payload/"
for f in zImage initramfs.cpio.gz arm9linuxfw.bin nintendo3ds_ctr.dtb nintendo3ds_ktr.dtb \
         config.txt wpa_supplicant.conf.example BUILD-INFO.txt; do
	cp "$SDP/linux/$f" "$STAGE/linux/"
done
for img in desktop.sqfs xfce.sqfs; do
	[ -f "$SDP/linux/$img" ] && cp "$SDP/linux/$img" "$STAGE/linux/"
done
if [ -d "$SDP/linux/l3ds-repo" ]; then
	cp -a "$SDP/linux/l3ds-repo" "$STAGE/linux/"
fi
# Bundled Mozilla/Debian CA root list for 3ds-curl + 3ds-mbedtls TLS verification
CA_SRC="${L3DS_CA_BUNDLE:-/etc/ssl/certs/ca-certificates.crt}"
[ -s "$CA_SRC" ] || { echo "missing CA bundle $CA_SRC (install ca-certificates)" >&2; exit 1; }
cp "$CA_SRC" "$STAGE/ssl/cacert.pem"
cp "$STAGE/ssl/cacert.pem" "$STAGE/linux/cacert.pem"
# Bundled official Alpine Linux armhf release signing public keys
cp "$REPO/alpine/keys/"*.rsa.pub "$STAGE/keys/"
cp "$SDP/gm9/scripts/linux3ds_dump_nwm.gm9" "$STAGE/gm9/"

# 3. Generate versioned SHA-256 manifest.txt
KREL=$(cat "$KOUT/include/config/kernel.release" 2>/dev/null || echo "7.3.7")
REV=$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo "dev")
BUNDLE_VER="${KREL}-${REV}"

add_manifest() {
	local mode=$1 rom_rel=$2 sd_rel=$3
	local f="$STAGE/$rom_rel"
	local sha sz
	sha=$(sha256sum "$f" | cut -d' ' -f1)
	sz=$(stat -c %s "$f")
	echo "FILE $sha $sz $mode $rom_rel $sd_rel"
}

{
	echo "# linux3ds-enhanced romfs install manifest"
	echo "VERSION $BUNDLE_VER"
	add_manifest update payload/linux3ds_enhanced.firm       luma/payloads/linux3ds_enhanced.firm
	add_manifest update linux/zImage                     linux/zImage
	add_manifest update linux/initramfs.cpio.gz          linux/initramfs.cpio.gz
	add_manifest update linux/arm9linuxfw.bin            linux/arm9linuxfw.bin
	[ -f "$STAGE/linux/desktop.sqfs" ] && \
	add_manifest update linux/desktop.sqfs               linux/desktop.sqfs
	[ -f "$STAGE/linux/xfce.sqfs" ] && \
	add_manifest update linux/xfce.sqfs                  linux/xfce.sqfs
	add_manifest update linux/nintendo3ds_ctr.dtb        linux/nintendo3ds_ctr.dtb
	add_manifest update linux/nintendo3ds_ktr.dtb        linux/nintendo3ds_ktr.dtb
	add_manifest update linux/wpa_supplicant.conf.example linux/wpa_supplicant.conf.example
	add_manifest update linux/BUILD-INFO.txt             linux/BUILD-INFO.txt
	add_manifest update linux/cacert.pem                 linux/cacert.pem
	if [ -d "$STAGE/linux/l3ds-repo" ]; then
		while IFS= read -r rf; do
			add_manifest update "linux/l3ds-repo/$rf" "linux/l3ds-repo/$rf"
		done < <(cd "$STAGE/linux/l3ds-repo" && find . -type f | sed 's|^\./||' | LC_ALL=C sort)
	fi
	add_manifest keep   linux/config.txt                 linux/config.txt
	add_manifest update gm9/linux3ds_dump_nwm.gm9        gm9/scripts/linux3ds_dump_nwm.gm9
} > "$STAGE/manifest.txt"

# 4. Run launcher build (.elf, .3dsx with embedded romfs, .bnr, .smdh, .cia)
make -C "$REPO/launcher" ROMFS_DIR="$STAGE" clean cia
# The HOME Menu banner (3D model by default, BANNER=static for the flat one):
# a bad one can crash the HOME Menu, so check the packed .bnr too.
if command -v python3 >/dev/null; then
	python3 "$REPO/launcher/banner/banner3d/cgfx_check.py" "$REPO/launcher/linux3ds_launcher.bnr" --quiet
fi

# 5. NAND safety gate on launcher ELF, source, and RSF
"$REPO/scripts/check-safety.sh" launcher \
	"$REPO/launcher/linux3ds_launcher.elf" \
	"$REPO/launcher/source" \
	"$REPO/launcher/assets/cia.rsf"

# 6. Inspect CIA with ctrtool if installed
if command -v ctrtool >/dev/null; then
	echo "--- ctrtool CIA summary ---"
	ctrtool --contents=/dev/null "$REPO/launcher/linux3ds_launcher.cia" 2>&1 | \
		grep -E 'Title id:|Title version:|Content size:|Product code:|Company code:|Program id:|Unique id:|SaveDataSize:|Filesystem access:' || true
fi

# 7. Package package/linux3ds-enhanced-cia.zip
CIAP="$REPO/package/cia"
rm -rf "$CIAP"
mkdir -p "$CIAP"
cp "$REPO/launcher/linux3ds_launcher.cia" "$CIAP/linux3ds-enhanced.cia"
cp "$REPO/docs/HW_TEST.md" "$CIAP/README-linux3ds-enhanced.txt"
{
	echo "linux3ds-enhanced seamless CIA package built $(date -u ${SOURCE_DATE_EPOCH:+-d "@$SOURCE_DATE_EPOCH"} +%Y-%m-%dT%H:%MZ)"
	echo "bundle: $BUNDLE_VER"
	echo "title_id: 000400000F4C3300 (UniqueId 0xF4C33, ProductCode CTR-P-LNX3)"
	echo "supported_luma_seamless: v13.3.3 (55d694fb), v13.4 (b3282131), v13.5 (a50bf165)"
	echo "agb_o3ds.firm sha256: $(sha256sum "$AGB_OUT/agb_o3ds.firm" | cut -d' ' -f1)"
	echo "agb_n3ds.firm sha256: $(sha256sum "$AGB_OUT/agb_n3ds.firm" | cut -d' ' -f1)"
	echo "linux3ds_launcher.elf sha256: $(sha256sum "$REPO/launcher/linux3ds_launcher.elf" | cut -d' ' -f1)"
	echo "(the .cia wrapper itself is not bit-reproducible: makerom randomises part of it; see docs/CI.md)"
	echo
	(cd "$CIAP" && sha256sum linux3ds-enhanced.cia README-linux3ds-enhanced.txt)
	echo
	echo "--- bundled romfs manifest ---"
	cat "$STAGE/manifest.txt"
} > "$CIAP/BUILD-INFO-CIA.txt"

"$REPO/scripts/check-safety.sh" cia-package "$CIAP"
(cd "$CIAP" && l3ds_zip ../linux3ds-enhanced-cia.zip)
ls -lh "$REPO/package/linux3ds-enhanced-cia.zip" "$CIAP/linux3ds-enhanced.cia"
