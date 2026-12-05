/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_DTB_PATCH_H
#define L3DS_DTB_PATCH_H

#include <stddef.h>
#include <stdint.h>

/* Read /chosen/bootargs string from a Flattened Device Tree (DTB) buffer.
 * Returns 0 on success, -1 if invalid DTB or /chosen/bootargs missing. */
int l3ds_dtb_get_bootargs(const uint8_t *dtb, size_t dtb_len,
			  char *out, size_t out_cap);

/* Produce a copy of `dtb` with ONLY /chosen/bootargs replaced by `new_args`.
 * Every other node, property, initrd range, and memreserve entry is kept
 * byte-for-byte identical. Caller must free(*out_dtb).
 * Returns 0 on success, -1 on error. */
int l3ds_dtb_set_bootargs(const uint8_t *dtb, size_t dtb_len,
			  const char *new_args,
			  uint8_t **out_dtb, size_t *out_len);

/* Build clean kernel bootargs from `base_args` (from pristine DTB), applying
 * `loglevel` (0..7), `font_opt` (NULL/"" or e.g. "VGA8x8"), and `extra`
 * (sanitized single-line extra args). Always preserves rdinit=/init and panic=0.
 * Returns 0 on success, -1 if output overflows. */
int l3ds_dtb_compose_bootargs(const char *base_args,
			      int loglevel,
			      const char *font_opt,
			      const char *extra,
			      char *out, size_t out_cap);

/* Patch src_dtb_path -> dst_dtb_path atomically if the resulting bytes differ
 * from dst_dtb_path. Returns 0 on success, -1 on error. */
int l3ds_dtb_patch_file(const char *src_dtb_path, const char *dst_dtb_path,
			int loglevel, const char *font_opt, const char *extra,
			char *err, size_t err_cap);

#endif
