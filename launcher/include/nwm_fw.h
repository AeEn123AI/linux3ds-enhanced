/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_NWM_FW_H
#define L3DS_NWM_FW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define L3DS_TID_NWM_N3DS_SAFE  UINT64_C(0x0004013020002D03)
#define L3DS_TID_NWM_O3DS_SAFE  UINT64_C(0x0004013000002D03)
#define L3DS_TID_NWM_NORMAL     UINT64_C(0x0004013000002D02)

typedef struct {
	bool valid;
	char layout_name[16];     /* "newer" or "older" */
	size_t code_size;
	bool code_compressed;
	size_t pool_offset;
	size_t blob_sizes[4];     /* stub data, stub code, main type1, database */
	size_t container_size;    /* resulting AR6014FW container size */
	uint64_t title_id;        /* from NCCH program ID if present */
	char error[128];
} L3dsNwmInfo;

/* Validate a decrypted NCCH (.app) buffer using the exact ar6014-fwextract
 * logic (NCCH header, ExHeader codeSetInfo, optional BLZ decompression,
 * literal pool search across both layouts, unique non-overlapping blobs).
 * Never writes anything. Returns 0 if valid, -1 otherwise. */
int l3ds_nwm_validate_ncch(const uint8_t *raw, size_t raw_len, L3dsNwmInfo *info);

/* Validate an existing nwm.app file on SD (read-only). */
int l3ds_nwm_validate_file(const char *path, L3dsNwmInfo *info);

/* Assemble a clean decrypted NCCH (.app) container in heap memory from:
 *   - optional 0x200-byte raw NCCH header (may be NULL; minimal header built)
 *   - required 0x400-byte decrypted ExHeader (SCI+ACI, bytes 0x000..0x3FF)
 *   - required decrypted ExeFS .code blob (plain or BLZ-compressed per ExHeader 0x0D)
 * Sets NCCH NoCrypto flag (0x04). Caller frees *out_buf. Returns 0 on success. */
int l3ds_nwm_build_ncch(const uint8_t *raw_ncch_hdr,
			const uint8_t exheader[0x400],
			const uint8_t *code, size_t code_len,
			uint64_t title_id,
			uint8_t **out_buf, size_t *out_len);

/* Read-only dump of the console's NWM system module from Horizon NAND to
 * out_path (on SDMC, via atomic .tmp + validate + rename).
 * Uses strictly FS_OPEN_READ on ARCHIVE_SAVEDATA_AND_CONTENT (0x2345678A)
 * with PXIPM/fs:LDR read-only fallback. Never writes to NAND.
 * Returns 0 on success, -1 on failure (populates info->error with hex Result). */
void l3ds_nwm_set_log_dir(const char *sd_linux_dir);
int l3ds_nwm_dump_from_horizon(bool is_new3ds, const char *out_path,
			       L3dsNwmInfo *info);

#endif
