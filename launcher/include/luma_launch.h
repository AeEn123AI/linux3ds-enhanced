/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_LUMA_LAUNCH_H
#define L3DS_LUMA_LAUNCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define L3DS_AGB_FIRM_TID_LOW   UINT32_C(0x00000202)
#define L3DS_PM_PARAM_BYTES     0x1000u
#define L3DS_PM_REQUEST_OFFSET  0x800u

typedef struct {
	bool queried;
	bool supported;
	bool is_release;
	bool is_sd_mode;
	bool ext_firm_enabled;
	uint8_t major;
	uint8_t minor;
	uint8_t revision;
	uint32_t commit;
	const char *matched_tag;
	char reason[192];
} L3dsLumaStatus;

typedef struct {
	bool installed;
	bool backed_up_existing;
	char active_path[256];
	char backup_path[256];
	char marker_path[256];
	char wrapper_sha256[65];
} L3dsWrapperTx;

/* Check whether (version_u32, commit_u32, is_release, is_sd_mode) matches one
 * of our verified official Luma3DS releases (v13.3.3, v13.4, v13.5). */
bool l3ds_luma_check_release(uint32_t version, uint32_t commit,
			     bool is_release, bool is_sd_mode,
			     L3dsLumaStatus *out);

/* Read-only check of /luma/config.ini for [boot] enable_external_firm_and_modules = 1.
 * Returns 0 if enabled, -1 otherwise (populates err). NEVER writes config.ini. */
int l3ds_luma_check_ext_firm_config(const char *config_ini_path,
				    char *err, size_t err_cap);

/* Query running Luma3DS runtime + config.ini (returns false in emulators or
 * unsupported Luma environments, filling status->reason). */
bool l3ds_luma_probe(const char *luma_config_path, L3dsLumaStatus *status);

/* True if file contains our synthetic AGB_FIRM ownership marker ("L3DS-AGBW-V1-S3"). */
bool l3ds_wrapper_is_ours(const char *path);

/* Recover any stale /luma/agb.firm left by an interrupted Linux launch.
 * Restores backup if present, or removes /luma/agb.firm ONLY if its SHA-256
 * matches the marker (or ownership marker matches). Never removes foreign files.
 * Returns 0 on success (sets *recovered if action was taken), -1 on error. */
int l3ds_wrapper_recover(const char *luma_dir, const char *linux_dir,
			 bool *recovered, char *err, size_t err_cap);

/* Atomically back up any pre-existing foreign /luma/agb.firm and install our
 * wrapper from wrapper_src_path (e.g. romfs:/payload/agb_n3ds.firm). */
int l3ds_wrapper_install(const char *luma_dir, const char *linux_dir,
			 const char *wrapper_src_path,
			 L3dsWrapperTx *tx, char *err, size_t err_cap);

/* Roll back a failed launch transaction (restore backup or remove our wrapper). */
int l3ds_wrapper_rollback(const L3dsWrapperTx *tx, char *err, size_t err_cap);

/* Build the 0x1000-byte PMAPP_LaunchFIRMSetParams buffer. */
void l3ds_build_firmlaunch_params(uint8_t params[L3DS_PM_PARAM_BYTES],
				  uint32_t flags);

/* Perform full seamless launch sequence on 3DS (returns false on failure with
 * wrapper rolled back and error explanation populated). */
bool l3ds_launch_linux_seamless(bool is_new3ds,
				const char *luma_dir,
				const char *linux_dir,
				const char *wrapper_romfs_path,
				char *err, size_t err_cap);

#endif
