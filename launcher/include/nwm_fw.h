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
	char source[32];          /* e.g. "fs:USER(t2)+Loader" */
	/* sha256 (hex) of the decompressed .code and of the four firmware
	 * blobs concatenated in blob_sizes order: what Linux actually loads.
	 * The fw hash is the one to compare between dump routes (launcher vs
	 * GodMode9): .app files can differ in header/padding/compression. */
	char code_sha256[65];
	char fw_sha256[65];
	char error[128];
} L3dsNwmInfo;

/* Callback used by l3ds_nwm_read_all_cb() so the ExeFS single-shot read
 * strategy (required by retail Process9 to avoid 0xE0C046F9) is unit-testable
 * on the host as well as used on-device for FSFILE_Read(). */
typedef int32_t (*L3dsNwmReadFn)(void *ctx, uint32_t *got, uint64_t offset,
				 void *buf, uint32_t len);

/* Read `size` bytes via `read_fn`, attempting a single full-size read from
 * offset 0 first (mandatory for retail 3DS ExeFS SHA-256 verification;
 * chunking returns 0xE0C046F9 IncorrectExeFSReadSize). Continues on short
 * reads, does not retry chunked on 0xE0C046F9, and falls back to 64 KiB
 * chunks on other initial read errors. Caller frees *out. */
int32_t l3ds_nwm_read_all_cb(uint64_t size, L3dsNwmReadFn read_fn, void *ctx,
			     uint8_t **out, size_t *out_len);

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
 * Strictly read-only (FS_OPEN_READ on 0x2345678A / 0x2345678E; never writes
 * NAND) and strictly non-blocking (checks srvIsServiceRegistered, sets
 * srvSetBlockingPolicy(true), enforces a wall-clock time budget, and uses
 * Luma's svcControlService(SERVICEOP_STEAL_CLIENT_SESSION) only when Luma
 * k11_extension is detected).
 * Returns 0 on success, -1 on failure (populates info->error with hex Result). */
void l3ds_nwm_set_log_dir(const char *sd_linux_dir);
/* Short human-readable meaning of a Horizon Result seen during the dump. */
const char *l3ds_nwm_result_hint(uint32_t res);
int l3ds_nwm_dump_from_horizon(bool is_new3ds, const char *out_path,
			       L3dsNwmInfo *info);

#endif
