/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_SD_INSTALL_H
#define L3DS_SD_INSTALL_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	int files_checked;
	int files_updated;
	int files_skipped;
	char bundle_version[64];
	char error[160];
} L3dsInstallResult;

/* Chainloader payload (Luma START menu entry) and its pre-rename name. */
#define L3DS_PAYLOAD_REL        "luma/payloads/linux3ds_enhanced.firm"
#define L3DS_LEGACY_PAYLOAD_REL "luma/payloads/linux3ds_wifi.firm"

typedef void (*L3dsProgressCb)(const char *label, int done, int total, void *userdata);

/* Create directory path recursively (equivalent to mkdir -p). */
int l3ds_mkdir_p(const char *path);

/* Write buffer atomically via path.tmp -> fflush -> rename. */
int l3ds_write_file_atomic(const char *path, const void *data, size_t len,
			   char *err, size_t err_cap);

/* Copy src -> dst atomically with SHA-256 verification. */
int l3ds_copy_file_verified(const char *src, const char *dst,
			    char sha_out[65], char *err, size_t err_cap);

/* Check whether all files in romfs manifest exist on SD with matching SHA-256. */
bool l3ds_sd_files_up_to_date(const char *romfs_root, const char *sd_root,
			      char *ver_out, size_t ver_cap);

/* Install/update bundled files listed in <romfs_root>/manifest.txt into <sd_root>.
 * Manifest line format:
 *   # comment
 *   VERSION <string>
 *   FILE <sha256> <size> <mode:update|keep> <romfs_rel> <sd_rel>
 * "update": rewrite only if missing or SHA-256 differs.
 * "keep":   install only if missing on SD (preserves user edits).
 * Safety check: only allows writing under linux/, luma/payloads/, or gm9/scripts/. */
int l3ds_sd_install_from_manifest(const char *romfs_root, const char *sd_root,
				  bool force, L3dsProgressCb cb, void *userdata,
				  L3dsInstallResult *res);

/* Validate that a relative SD destination path is inside the strict allowlist
 * (under linux/, luma/payloads/ .firm, gm9/scripts/ .gm9) with no ".." traversal. */
bool l3ds_sd_path_allowed(const char *sd_rel);

/* Remove installed Linux files from SD card and restore /luma/agb.firm if needed.
 * Never touches /boot.firm, boot9strap, /luma/config.ini, or NAND. */
int l3ds_sd_uninstall(const char *sd_root, bool keep_logs,
		      int *removed_count, char *err, size_t err_cap);

#endif
