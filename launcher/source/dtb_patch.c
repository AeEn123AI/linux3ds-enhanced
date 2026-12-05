/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Minimal, bounds-checked Flattened Device Tree (FDT v17) helper that reads or
 * updates ONLY /chosen/bootargs. Every other node, memory reservation, initrd
 * range, and hardware disable status is preserved byte-for-byte.
 */
#include "dtb_patch.h"
#include "sd_install.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FDT_MAGIC      0xD00DFEEDu
#define FDT_BEGIN_NODE 0x00000001u
#define FDT_END_NODE   0x00000002u
#define FDT_PROP       0x00000003u
#define FDT_NOP        0x00000004u
#define FDT_END        0x00000009u
#define FDT_HDR_SIZE   40u

static inline uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline size_t align4(size_t n)
{
	return (n + 3u) & ~(size_t)3u;
}

typedef struct {
	uint32_t totalsize;
	uint32_t off_struct;
	uint32_t off_strings;
	uint32_t off_mem_rsv;
	uint32_t version;
	uint32_t size_strings;
	uint32_t size_struct;
} FdtHdr;

static int parse_hdr(const uint8_t *dtb, size_t len, FdtHdr *h)
{
	if (!dtb || len < FDT_HDR_SIZE || be32(dtb) != FDT_MAGIC)
		return -1;
	h->totalsize = be32(dtb + 4);
	h->off_struct = be32(dtb + 8);
	h->off_strings = be32(dtb + 12);
	h->off_mem_rsv = be32(dtb + 16);
	h->version = be32(dtb + 20);
	h->size_strings = be32(dtb + 32);
	h->size_struct = be32(dtb + 36);

	if (h->version < 17 || h->totalsize > len || h->totalsize < FDT_HDR_SIZE)
		return -1;
	if ((h->off_struct & 3u) || (h->size_struct & 3u))
		return -1;
	if ((uint64_t)h->off_struct + h->size_struct > h->totalsize)
		return -1;
	if ((uint64_t)h->off_strings + h->size_strings > h->totalsize)
		return -1;
	if (h->off_mem_rsv >= h->totalsize)
		return -1;
	return 0;
}

typedef struct {
	size_t prop_len_off;   /* file offset of FDT_PROP len field */
	size_t data_off;       /* file offset of property payload */
	uint32_t data_len;     /* exact property length */
} PropLoc;

static int find_chosen_bootargs(const uint8_t *dtb, const FdtHdr *h, PropLoc *loc)
{
	size_t start = h->off_struct;
	size_t end = start + h->size_struct;
	size_t pos = start;
	int depth = 0;
	bool in_chosen = false;

	while (pos + 4 <= end) {
		uint32_t tok = be32(dtb + pos);
		pos += 4;
		if (tok == FDT_BEGIN_NODE) {
			const char *name = (const char *)(dtb + pos);
			const uint8_t *nul = memchr(dtb + pos, 0, end - pos);
			if (!nul)
				return -1;
			size_t nlen = (size_t)(nul - (dtb + pos)) + 1u;
			depth++;
			if (depth == 2 && strcmp(name, "chosen") == 0)
				in_chosen = true;
			pos += align4(nlen);
		} else if (tok == FDT_END_NODE) {
			if (depth == 2)
				in_chosen = false;
			if (depth == 0)
				return -1;
			depth--;
		} else if (tok == FDT_PROP) {
			if (pos + 8 > end)
				return -1;
			uint32_t plen = be32(dtb + pos);
			uint32_t nameoff = be32(dtb + pos + 4);
			size_t data_off = pos + 8;
			size_t padded = align4(plen);
			if (data_off + padded > end)
				return -1;
			if (nameoff >= h->size_strings)
				return -1;
			const char *pname = (const char *)(dtb + h->off_strings + nameoff);
			const uint8_t *pnul = memchr(pname, 0, h->size_strings - nameoff);
			if (!pnul)
				return -1;
			if (in_chosen && depth == 2 && strcmp(pname, "bootargs") == 0) {
				loc->prop_len_off = pos;
				loc->data_off = data_off;
				loc->data_len = plen;
				return 0;
			}
			pos = data_off + padded;
		} else if (tok == FDT_NOP) {
			continue;
		} else if (tok == FDT_END) {
			break;
		} else {
			return -1;
		}
	}
	return -1;
}

int l3ds_dtb_get_bootargs(const uint8_t *dtb, size_t dtb_len,
			  char *out, size_t out_cap)
{
	if (!out || out_cap == 0)
		return -1;
	FdtHdr h;
	PropLoc loc;
	if (parse_hdr(dtb, dtb_len, &h) != 0 ||
	    find_chosen_bootargs(dtb, &h, &loc) != 0)
		return -1;
	size_t n = loc.data_len;
	while (n > 0 && dtb[loc.data_off + n - 1] == '\0')
		n--;
	if (n >= out_cap)
		return -1;
	memcpy(out, dtb + loc.data_off, n);
	out[n] = '\0';
	return 0;
}

int l3ds_dtb_set_bootargs(const uint8_t *dtb, size_t dtb_len,
			  const char *new_args,
			  uint8_t **out_dtb, size_t *out_len)
{
	if (!new_args || !out_dtb || !out_len)
		return -1;
	FdtHdr h;
	PropLoc loc;
	if (parse_hdr(dtb, dtb_len, &h) != 0 ||
	    find_chosen_bootargs(dtb, &h, &loc) != 0)
		return -1;

	size_t new_plen = strlen(new_args) + 1u;
	if (new_plen > 1024u)
		return -1;
	size_t old_padded = align4(loc.data_len);
	size_t new_padded = align4(new_plen);
	long delta = (long)new_padded - (long)old_padded;
	size_t new_total = (size_t)((long)h.totalsize + delta);

	uint8_t *buf = (uint8_t *)calloc(1, new_total);
	if (!buf)
		return -1;

	/* Copy bytes before old property payload */
	memcpy(buf, dtb, loc.data_off);
	/* Write new property length and NUL-terminated + zero-padded string */
	put_be32(buf + loc.prop_len_off, (uint32_t)new_plen);
	memcpy(buf + loc.data_off, new_args, new_plen);
	/* Copy bytes after old padded property payload */
	size_t tail_src = loc.data_off + old_padded;
	size_t tail_dst = loc.data_off + new_padded;
	memcpy(buf + tail_dst, dtb + tail_src, h.totalsize - tail_src);

	/* Update header sizes and any offsets positioned after dt_struct */
	put_be32(buf + 4, (uint32_t)new_total);
	put_be32(buf + 36, (uint32_t)((long)h.size_struct + delta));
	if (h.off_strings > h.off_struct)
		put_be32(buf + 12, (uint32_t)((long)h.off_strings + delta));
	if (h.off_mem_rsv > h.off_struct)
		put_be32(buf + 16, (uint32_t)((long)h.off_mem_rsv + delta));

	*out_dtb = buf;
	*out_len = new_total;
	return 0;
}

static int append_tok(char *out, size_t cap, size_t *pos, const char *tok)
{
	size_t n = strlen(tok);
	if (n == 0)
		return 0;
	size_t need = (*pos ? 1u : 0u) + n;
	if (*pos + need >= cap)
		return -1;
	if (*pos)
		out[(*pos)++] = ' ';
	memcpy(out + *pos, tok, n);
	*pos += n;
	out[*pos] = '\0';
	return 0;
}

int l3ds_dtb_compose_bootargs(const char *base_args,
			      int loglevel,
			      const char *font_opt,
			      const char *extra,
			      char *out, size_t out_cap)
{
	if (!base_args || !out || out_cap < 32)
		return -1;
	if (loglevel < 0) loglevel = 0;
	if (loglevel > 7) loglevel = 7;

	size_t pos = 0;
	out[0] = '\0';

	bool has_rdinit = false;
	bool has_panic = false;

	/* Copy base tokens except loglevel= and fbcon=font: (which we set below) */
	char copy[512];
	snprintf(copy, sizeof(copy), "%s", base_args);
	char *p = copy;
	while (*p) {
		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		char *tok = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		if (*p)
			*p++ = '\0';

		if (strncmp(tok, "loglevel=", 9) == 0)
			continue;
		if (font_opt && *font_opt && strncmp(tok, "fbcon=font:", 11) == 0)
			continue;
		if (strncmp(tok, "rdinit=", 7) == 0)
			has_rdinit = true;
		if (strncmp(tok, "panic=", 6) == 0)
			has_panic = true;
		if (append_tok(out, out_cap, &pos, tok) != 0)
			return -1;
	}

	if (!has_rdinit && append_tok(out, out_cap, &pos, "rdinit=/init") != 0)
		return -1;

	char ll[16];
	snprintf(ll, sizeof(ll), "loglevel=%d", loglevel);
	if (append_tok(out, out_cap, &pos, ll) != 0)
		return -1;

	if (!has_panic && append_tok(out, out_cap, &pos, "panic=0") != 0)
		return -1;

	if (font_opt && *font_opt) {
		char farg[48];
		snprintf(farg, sizeof(farg), "fbcon=font:%s", font_opt);
		if (append_tok(out, out_cap, &pos, farg) != 0)
			return -1;
	}

	if (extra && *extra) {
		char ebuf[256];
		size_t ei = 0;
		for (size_t i = 0; extra[i] && ei + 1 < sizeof(ebuf); i++) {
			unsigned char c = (unsigned char)extra[i];
			if (c >= 0x20u && c <= 0x7Eu)
				ebuf[ei++] = (char)c;
			else if (c == '\t')
				ebuf[ei++] = ' ';
		}
		ebuf[ei] = '\0';
		char *ep = ebuf;
		while (*ep) {
			while (*ep == ' ')
				ep++;
			if (!*ep)
				break;
			char *tok = ep;
			while (*ep && *ep != ' ')
				ep++;
			if (*ep)
				*ep++ = '\0';
			if (append_tok(out, out_cap, &pos, tok) != 0)
				return -1;
		}
	}

	return 0;
}

static uint8_t *read_whole(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz <= 0 || sz > (1 << 20) || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	uint8_t *buf = (uint8_t *)malloc((size_t)sz);
	if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*len = (size_t)sz;
	return buf;
}

int l3ds_dtb_patch_file(const char *src_dtb_path, const char *dst_dtb_path,
			int loglevel, const char *font_opt, const char *extra,
			char *err, size_t err_cap)
{
	size_t src_len = 0;
	uint8_t *src = read_whole(src_dtb_path, &src_len);
	if (!src) {
		if (err)
			snprintf(err, err_cap, "cannot read %s", src_dtb_path);
		return -1;
	}

	char base_args[512], new_args[768];
	if (l3ds_dtb_get_bootargs(src, src_len, base_args, sizeof(base_args)) != 0) {
		free(src);
		if (err)
			snprintf(err, err_cap, "invalid DTB or missing bootargs");
		return -1;
	}
	if (l3ds_dtb_compose_bootargs(base_args, loglevel, font_opt, extra,
				      new_args, sizeof(new_args)) != 0) {
		free(src);
		if (err)
			snprintf(err, err_cap, "kernel cmdline is too long");
		return -1;
	}

	uint8_t *patched = NULL;
	size_t patched_len = 0;
	if (l3ds_dtb_set_bootargs(src, src_len, new_args,
				  &patched, &patched_len) != 0) {
		free(src);
		if (err)
			snprintf(err, err_cap, "failed to rebuild DTB");
		return -1;
	}
	free(src);

	/* Avoid unnecessary SD writes if dst already matches byte-for-byte. */
	size_t dst_len = 0;
	uint8_t *dst = read_whole(dst_dtb_path, &dst_len);
	if (dst && dst_len == patched_len && memcmp(dst, patched, patched_len) == 0) {
		free(dst);
		free(patched);
		return 0;
	}
	free(dst);

	int rc = l3ds_write_file_atomic(dst_dtb_path, patched, patched_len, err, err_cap);
	free(patched);
	return rc;
}
