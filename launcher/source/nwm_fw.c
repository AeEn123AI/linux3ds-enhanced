/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Read-only NWM (AR6014 WiFi) system module extractor and validator.
 *
 * Validation logic matches tools/ar6014-fwextract/ar6014-fwextract.c so the
 * launcher proves a dumped /linux/nwm.app contains a valid, unambiguous
 * AR6014 firmware literal pool before saving it to the SD card.
 *
 * NAND SAFETY: All Horizon archive/file opens use strictly FS_OPEN_READ on
 * ARCHIVE_SAVEDATA_AND_CONTENT (0x2345678A) or fs:LDR's
 * ARCHIVE_SAVEDATA_AND_CONTENT2 (0x2345678E). Raw CTRNAND/TWLNAND/NAND_RW
 * archives are NEVER referenced. Only the SD card output path is written.
 */
#include "nwm_fw.h"
#include "sd_install.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#include "settings.h"
#endif

#define AR6014_MAIN_DST    0x00524C00u
#define AR6014_STUB_DST    0x00527000u
#define AR6014_DB_DST      0x0053FE18u
#define AR6014_POOL_MARKER 0x000003EDu
#define NWM_MAX_FILE_SIZE  (8u << 20) /* SAFE_MODE NWM is < 1 MiB */

static inline uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t le64(const uint8_t *p)
{
	return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static inline void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static inline void put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)(v & 0xFFFFFFFFu));
	put32(p + 4, (uint32_t)(v >> 32));
}

static uint8_t *blz_decompress(const uint8_t *in, size_t len, size_t *out_len,
			       char *err, size_t err_cap)
{
	if (len < 8) {
		snprintf(err, err_cap, ".code too small to be BLZ-compressed");
		return NULL;
	}
	uint32_t btb = le32(in + len - 8);
	uint32_t add = le32(in + len - 4);
	uint32_t clen = btb & 0xFFFFFFu;
	uint32_t hdr = btb >> 24;
	if (hdr < 8 || hdr > clen || clen > len || add > (16u << 20)) {
		snprintf(err, err_cap, "bad .code BLZ compression footer");
		return NULL;
	}
	size_t dlen = len + add;
	uint8_t *out = (uint8_t *)malloc(dlen);
	if (!out) {
		snprintf(err, err_cap, "out of memory decompressing .code");
		return NULL;
	}
	memcpy(out, in, len);
	memset(out + len, 0, add);

	size_t stop = len - clen;
	size_t ip = len - hdr;
	size_t op = dlen;
	while (ip > stop) {
		uint8_t ctrl = in[--ip];
		for (int bit = 0; bit < 8 && ip > stop; bit++, ctrl <<= 1) {
			if (ctrl & 0x80u) {
				if (ip < stop + 2) {
					free(out);
					snprintf(err, err_cap, ".code BLZ stream truncated");
					return NULL;
				}
				unsigned hi = in[--ip];
				unsigned lo = in[--ip];
				unsigned n = (hi >> 4) + 3u;
				unsigned disp = (((hi & 0xFu) << 8) | lo) + 3u;
				if (op < n || op - n < stop || op - 1 + disp >= dlen) {
					free(out);
					snprintf(err, err_cap, ".code BLZ ref out of range");
					return NULL;
				}
				while (n--) {
					op--;
					out[op] = out[op + disp];
				}
			} else {
				if (op <= stop) {
					free(out);
					snprintf(err, err_cap, ".code BLZ literal out of range");
					return NULL;
				}
				out[--op] = in[--ip];
			}
		}
	}
	*out_len = dlen;
	return out;
}

struct code_seg {
	uint32_t addr, size, off;
};

static int resolve_seg(const struct code_seg *segs, int nseg,
		       uint32_t start, uint32_t end, size_t *off)
{
	int hits = 0;
	if (end <= start)
		return -1;
	for (int i = 0; i < nseg; i++) {
		if (start >= segs[i].addr && end <= segs[i].addr + segs[i].size) {
			*off = segs[i].off + (start - segs[i].addr);
			hits++;
		}
	}
	return hits == 1 ? 0 : -1;
}

int l3ds_nwm_validate_ncch(const uint8_t *raw, size_t raw_len, L3dsNwmInfo *info)
{
	L3dsNwmInfo local;
	if (!info)
		info = &local;
	memset(info, 0, sizeof(*info));

	if (!raw || raw_len < 0x800 || memcmp(raw + 0x100, "NCCH", 4) != 0) {
		snprintf(info->error, sizeof(info->error), "not an NCCH (.app) file");
		return -1;
	}
	info->title_id = le64(raw + 0x118);

	if (!(raw[0x18F] & 0x04u)) {
		snprintf(info->error, sizeof(info->error),
			 "NCCH is encrypted (NoCrypto flag unset)");
		return -1;
	}
	if (le32(raw + 0x180) < 0x400u) {
		snprintf(info->error, sizeof(info->error), "missing extended header");
		return -1;
	}
	size_t exefs = (size_t)le32(raw + 0x1A0) * 0x200u;
	if (exefs < 0x600 || exefs + 0x200 > raw_len) {
		snprintf(info->error, sizeof(info->error), "missing or truncated ExeFS");
		return -1;
	}

	size_t code_off = 0, code_sz = 0;
	for (int k = 0; k < 10; k++) {
		const uint8_t *e = raw + exefs + k * 16;
		if (memcmp(e, ".code\0\0\0", 8) == 0) {
			if (code_sz) {
				snprintf(info->error, sizeof(info->error),
					 "duplicate .code in ExeFS");
				return -1;
			}
			code_off = exefs + 0x200u + le32(e + 8);
			code_sz = le32(e + 12);
		}
	}
	if (!code_sz || code_off < exefs || code_off + code_sz > raw_len) {
		snprintf(info->error, sizeof(info->error), "no valid .code in ExeFS");
		return -1;
	}

	uint8_t *code = NULL;
	size_t code_len = 0;
	info->code_compressed = (raw[0x20D] & 1u) != 0;
	if (info->code_compressed) {
		code = blz_decompress(raw + code_off, code_sz, &code_len,
				      info->error, sizeof(info->error));
		if (!code)
			return -1;
	} else {
		code = (uint8_t *)malloc(code_sz);
		if (!code) {
			snprintf(info->error, sizeof(info->error), "out of memory");
			return -1;
		}
		memcpy(code, raw + code_off, code_sz);
		code_len = code_sz;
	}
	info->code_size = code_len;

	struct code_seg segs[3];
	int nseg = 0;
	size_t fo = 0;
	for (int h = 0; h < 3; h++) {
		const uint8_t *ci = raw + 0x210 + h * 0x10;
		uint32_t addr = le32(ci);
		uint32_t pages = le32(ci + 4);
		uint32_t size = le32(ci + 8);
		if ((uint64_t)size > (uint64_t)pages * 0x1000u ||
		    fo + size > code_len) {
			free(code);
			snprintf(info->error, sizeof(info->error),
				 "invalid .code segment info");
			return -1;
		}
		if (size)
			segs[nseg++] = (struct code_seg){ addr, size, (uint32_t)fo };
		fo += (size_t)pages * 0x1000u;
	}

	static const struct {
		const char *name;
		unsigned marker, db_dst, stub_dst;
		unsigned pair[4][2];
	} layouts[2] = {
		{ "newer", 0x04, 0x28, 0x34,
		  { { 0x3c, 0x38 }, { 0x30, 0x2c }, { 0x0c, 0x08 }, { 0x24, 0x20 } } },
		{ "older", 0x48, 0x0c, 0x18,
		  { { 0x28, 0x24 }, { 0x20, 0x1c }, { 0x3c, 0x38 }, { 0x14, 0x10 } } },
	};

	struct blob { size_t off, len; } found[4] = {{0}}, cand[8][4];
	int ncand = 0;
	const char *found_layout = NULL;
	size_t found_pool = 0;

	for (size_t pool = 0; pool + 4 <= code_len; pool += 4) {
		if (le32(code + pool) != AR6014_MAIN_DST)
			continue;
		for (unsigned l = 0; l < 2; l++) {
			unsigned maxoff = layouts[l].marker;
			if (layouts[l].db_dst > maxoff) maxoff = layouts[l].db_dst;
			if (layouts[l].stub_dst > maxoff) maxoff = layouts[l].stub_dst;
			for (int i = 0; i < 4; i++)
				for (int j = 0; j < 2; j++)
					if (layouts[l].pair[i][j] > maxoff)
						maxoff = layouts[l].pair[i][j];
			if (pool + maxoff + 4 > code_len)
				continue;
			if (le32(code + pool + layouts[l].marker) != AR6014_POOL_MARKER ||
			    le32(code + pool + layouts[l].db_dst) != AR6014_DB_DST ||
			    le32(code + pool + layouts[l].stub_dst) != AR6014_STUB_DST)
				continue;

			struct blob b[4];
			uint32_t ptr[4][2];
			int bad = 0;
			for (int i = 0; i < 4; i++) {
				ptr[i][0] = le32(code + pool + layouts[l].pair[i][0]);
				ptr[i][1] = le32(code + pool + layouts[l].pair[i][1]);
				if (resolve_seg(segs, nseg, ptr[i][0], ptr[i][1], &b[i].off) != 0)
					bad = 1;
				b[i].len = ptr[i][1] - ptr[i][0];
			}
			if (bad || ptr[3][1] != ptr[1][0])
				continue;
			for (int i = 0; i < 4 && !bad; i++)
				for (int j = i + 1; j < 4; j++)
					if (b[i].off < b[j].off + b[j].len &&
					    b[j].off < b[i].off + b[i].len)
						bad = 1;
			if (bad)
				continue;
			int dup = 0;
			for (int c = 0; c < ncand && c < 8; c++)
				if (memcmp(cand[c], b, sizeof(b)) == 0)
					dup = 1;
			if (dup)
				continue;
			if (ncand < 8)
				memcpy(cand[ncand], b, sizeof(b));
			memcpy(found, b, sizeof(b));
			found_layout = layouts[l].name;
			found_pool = pool;
			ncand++;
		}
	}
	free(code);

	if (ncand != 1) {
		snprintf(info->error, sizeof(info->error),
			 "found %d firmware literal pools (expected 1)", ncand);
		return -1;
	}

	info->valid = true;
	snprintf(info->layout_name, sizeof(info->layout_name), "%s", found_layout);
	info->pool_offset = found_pool;
	size_t total = 4; /* hi_dset_list_head u32 */
	for (int i = 0; i < 4; i++) {
		info->blob_sizes[i] = found[i].len;
		total += found[i].len;
	}
	info->container_size = 16u + 6u * 12u + total;
	return 0;
}

int l3ds_nwm_validate_file(const char *path, L3dsNwmInfo *info)
{
	if (info)
		memset(info, 0, sizeof(*info));
	FILE *f = fopen(path, "rb");
	if (!f) {
		if (info)
			snprintf(info->error, sizeof(info->error), "file not found");
		return -1;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	long sz = ftell(f);
	if (sz < 0x800 || (unsigned long)sz > NWM_MAX_FILE_SIZE ||
	    fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		if (info)
			snprintf(info->error, sizeof(info->error),
				 "unexpected file size (%ld)", sz);
		return -1;
	}
	uint8_t *buf = (uint8_t *)malloc((size_t)sz);
	if (!buf) {
		fclose(f);
		if (info)
			snprintf(info->error, sizeof(info->error), "out of memory");
		return -1;
	}
	if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
		free(buf);
		fclose(f);
		if (info)
			snprintf(info->error, sizeof(info->error), "read error");
		return -1;
	}
	fclose(f);
	int rc = l3ds_nwm_validate_ncch(buf, (size_t)sz, info);
	free(buf);
	return rc;
}

int l3ds_nwm_build_ncch(const uint8_t *raw_ncch_hdr,
			const uint8_t exheader[0x400],
			const uint8_t *code, size_t code_len,
			uint64_t title_id,
			uint8_t **out_buf, size_t *out_len)
{
	if (!exheader || !code || code_len == 0 || code_len > NWM_MAX_FILE_SIZE ||
	    !out_buf || !out_len)
		return -1;

	/* Layout:
	 *   0x000..0x1FF: NCCH header (0x200)
	 *   0x200..0x5FF: ExHeader SCI+ACI (0x400)
	 *   0x600..0x7FF: ExeFS header (0x200, single ".code" entry)
	 *   0x800..end  : .code padded to 0x200 media unit boundary
	 */
	size_t padded_code = (code_len + 0x1FFu) & ~(size_t)0x1FFu;
	size_t total = 0x800u + padded_code;
	uint8_t *buf = (uint8_t *)calloc(1, total);
	if (!buf)
		return -1;

	if (raw_ncch_hdr && memcmp(raw_ncch_hdr + 0x100, "NCCH", 4) == 0)
		memcpy(buf, raw_ncch_hdr, 0x200);
	else
		memcpy(buf + 0x100, "NCCH", 4);

	put32(buf + 0x104, (uint32_t)(total / 0x200u)); /* content size */
	if (title_id != 0) {
		put64(buf + 0x108, title_id);           /* partition ID */
		put64(buf + 0x118, title_id);           /* program ID */
	}
	put32(buf + 0x180, 0x400u);                     /* exheader size */
	buf[0x18E] = 0;                                 /* media unit = 0x200 */
	buf[0x18F] = (uint8_t)((buf[0x18F] & ~0x01u) | 0x04u); /* NoCrypto, no fixed key */
	put32(buf + 0x1A0, 3u);                         /* exefs offset = 0x600 */
	put32(buf + 0x1A4, (uint32_t)((0x200u + padded_code) / 0x200u));
	put32(buf + 0x1A8, 1u);                         /* exefs hash region */
	put32(buf + 0x1B0, 0u);                         /* no RomFS */
	put32(buf + 0x1B4, 0u);

	memcpy(buf + 0x200, exheader, 0x400);

	/* ExeFS entry 0: ".code\0\0\0" at offset 0, exact code_len */
	memcpy(buf + 0x600, ".code\0\0\0", 8);
	put32(buf + 0x608, 0u);
	put32(buf + 0x60C, (uint32_t)code_len);

	memcpy(buf + 0x800, code, code_len);

	*out_buf = buf;
	*out_len = total;
	return 0;
}

#ifdef __3DS__
static Result read_fs_handle_all(Handle fh, uint8_t **out, size_t *out_len)
{
	u64 size = 0;
	Result res = FSFILE_GetSize(fh, &size);
	if (R_FAILED(res))
		return res;
	if (size == 0 || size > NWM_MAX_FILE_SIZE)
		return (Result)0xC8804478u;

	uint8_t *buf = (uint8_t *)malloc((size_t)size);
	if (!buf)
		return (Result)0xD86007F9u;

	u64 pos = 0;
	while (pos < size) {
		u32 chunk = (size - pos > 0x10000u) ? 0x10000u : (u32)(size - pos);
		u32 got = 0;
		res = FSFILE_Read(fh, &got, pos, buf + pos, chunk);
		if (R_FAILED(res) || got == 0) {
			free(buf);
			return R_FAILED(res) ? res : (Result)0xC8804478u;
		}
		pos += got;
	}
	*out = buf;
	*out_len = (size_t)size;
	return 0;
}

static const char *g_nwm_logdir = NULL;
#define NWMLOG(...) do { if (g_nwm_logdir) l3ds_launcher_log(g_nwm_logdir, __VA_ARGS__); } while (0)

/* Open a read-only file inside ARCHIVE_SAVEDATA_AND_CONTENT (0x2345678A). */
static Result open_ncch_ro(u64 title_id, const u32 file_path[5], Handle *fh)
{
	u32 arch_path[4] = {
		(u32)(title_id & 0xFFFFFFFFu),
		(u32)(title_id >> 32),
		(u32)MEDIATYPE_NAND,
		0u
	};
	FS_Path ap = { PATH_BINARY, sizeof(arch_path), arch_path };
	FS_Path fp = { PATH_BINARY, 20u, file_path };
	return FSUSER_OpenFileDirectly(fh, ARCHIVE_SAVEDATA_AND_CONTENT,
				       ap, fp, FS_OPEN_READ, 0);
}

/* Minimal read-only fs:LDR fallback using a PXIPM programHandle. */
static Result read_code_via_fsldr(u64 prog_handle, uint8_t **code_out,
				  size_t *code_len_out)
{
	Handle fsldr = 0;
	Result res = srvGetServiceHandle(&fsldr, "fs:LDR");
	if (R_FAILED(res))
		return res;

	/* FS:Initialize (0x08010002) */
	u32 *cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(0x0801, 0, 2);
	cmd[1] = IPC_Desc_CurProcessId();
	res = svcSendSyncRequest(fsldr);
	if (R_SUCCEEDED(res))
		res = (Result)cmd[1];
	if (R_FAILED(res)) {
		svcCloseHandle(fsldr);
		return res;
	}

	struct {
		u32 content_type;
		char name[8];
	} fp_data;
	fp_data.content_type = 1; /* exefs:/.code */
	memcpy(fp_data.name, ".code\0\0\0", 8);

	/* FS:OpenFileDirectly (0x08030204), strictly FS_OPEN_READ */
	cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(0x0803, 8, 4);
	cmd[1] = 0;                                   /* transaction */
	cmd[2] = (u32)ARCHIVE_SAVEDATA_AND_CONTENT2;  /* 0x2345678E */
	cmd[3] = PATH_BINARY;
	cmd[4] = sizeof(prog_handle);
	cmd[5] = PATH_BINARY;
	cmd[6] = sizeof(fp_data);
	cmd[7] = FS_OPEN_READ;                        /* strictly read-only */
	cmd[8] = 0;
	cmd[9] = IPC_Desc_StaticBuffer(sizeof(prog_handle), 2);
	cmd[10] = (u32)&prog_handle;
	cmd[11] = IPC_Desc_StaticBuffer(sizeof(fp_data), 0);
	cmd[12] = (u32)&fp_data;

	res = svcSendSyncRequest(fsldr);
	Handle fh = 0;
	if (R_SUCCEEDED(res)) {
		res = (Result)cmd[1];
		if (R_SUCCEEDED(res))
			fh = cmd[3];
	}
	svcCloseHandle(fsldr);
	if (R_FAILED(res))
		return res;

	res = read_fs_handle_all(fh, code_out, code_len_out);
	FSFILE_Close(fh);
	return res;
}

static int try_dump_nwm_title(u64 title_id, uint8_t **ncch_out, size_t *ncch_len,
			      Result *r_code_out, Result *r_exh_out)
{
	uint8_t raw_hdr[0x200];
	bool has_raw_hdr = false;
	uint8_t exheader[0x400];
	bool has_exh = false;
	uint8_t *code = NULL;
	size_t code_len = 0;

	NWMLOG("nwm: try %016llX", (unsigned long long)title_id);
	/* 1. Try optional raw NCCH header (HeaderAccessType = 2) */
	{
		static const u32 fp_hdr[5] = { 0, 0, 3, 2, 0 };
		Handle fh = 0;
		if (R_SUCCEEDED(open_ncch_ro(title_id, fp_hdr, &fh))) {
			u32 got = 0;
			if (R_SUCCEEDED(FSFILE_Read(fh, &got, 0, raw_hdr, sizeof(raw_hdr))) &&
			    got == sizeof(raw_hdr))
				has_raw_hdr = true;
			FSFILE_Close(fh);
		}
	}

	/* 2. Try decrypted ExHeader (HeaderAccessType = 0) via fs:USER */
	Result r_exh = (Result)0xD8E007F7u;
	{
		static const u32 fp_exh[5] = { 0, 0, 3, 0, 0 };
		Handle fh = 0;
		r_exh = open_ncch_ro(title_id, fp_exh, &fh);
		if (R_SUCCEEDED(r_exh)) {
			u32 got = 0;
			r_exh = FSFILE_Read(fh, &got, 0, exheader, sizeof(exheader));
			if (R_SUCCEEDED(r_exh) && got == sizeof(exheader))
				has_exh = true;
			FSFILE_Close(fh);
		}
	}

	NWMLOG("nwm: hdr=%d exh=%08lX", has_raw_hdr, (unsigned long)r_exh);
	/* 3. Try decrypted ExeFS .code via fs:USER (type=1 Code, then type=2 ExeFS) */
	Result r_code = (Result)0xD8E007F7u;
	for (u32 ntype = 1; ntype <= 2 && !code; ntype++) {
		u32 fp_code[5] = { 0, 0, ntype, 0x646F632Eu, 0x00000065u }; /* ".code\0\0\0" */
		Handle fh = 0;
		r_code = open_ncch_ro(title_id, fp_code, &fh);
		if (R_SUCCEEDED(r_code)) {
			r_code = read_fs_handle_all(fh, &code, &code_len);
			FSFILE_Close(fh);
		}
	}

	NWMLOG("nwm: code=%08lX len=%lu", (unsigned long)r_code, (unsigned long)code_len);
	/* 4. Read-only PXIPM (+ optional fs:LDR) fallback if either piece failed.
	 * pxi:pm and fs:LDR allow very few sessions and are normally held by pm/loader;
	 * with the default blocking srv policy srvGetServiceHandle() then waits FOREVER
	 * (real-HW hang 2026-12-05). Use non-blocking lookups so we fail fast instead. */
	Result r_pxi = (Result)0xD8E007F7u;
	if (!has_exh || !code) {
		srvSetBlockingPolicy(true);
		r_pxi = pxiPmInit();
		NWMLOG("nwm: pxiPmInit=%08lX", (unsigned long)r_pxi);
	}
	if ((!has_exh || !code) && R_SUCCEEDED(r_pxi)) {
		FS_ProgramInfo pi = { .programId = title_id, .mediaType = MEDIATYPE_NAND };
		FS_ProgramInfo ui = { .programId = title_id, .mediaType = MEDIATYPE_NAND };
		u64 prog_handle = 0;
		Result rp = PXIPM_RegisterProgram(&prog_handle, &pi, &ui);
		if (R_SUCCEEDED(rp)) {
			if (!has_exh) {
				ExHeader_Info exhi;
				memset(&exhi, 0, sizeof(exhi));
				r_exh = PXIPM_GetProgramInfo(&exhi, prog_handle);
				if (R_SUCCEEDED(r_exh)) {
					memcpy(exheader, &exhi, sizeof(exheader));
					has_exh = true;
				}
			}
			if (!code)
				r_code = read_code_via_fsldr(prog_handle, &code, &code_len);
			(void)PXIPM_UnregisterProgram(prog_handle);
		} else if (!has_exh) {
			r_exh = rp;
		}
		pxiPmExit();
	}
	srvSetBlockingPolicy(false);
	NWMLOG("nwm: after pxi exh=%08lX code=%08lX", (unsigned long)r_exh, (unsigned long)r_code);

	*r_code_out = r_code;
	*r_exh_out = r_exh;

	if (!has_exh || !code) {
		free(code);
		return -1;
	}

	int rc = l3ds_nwm_build_ncch(has_raw_hdr ? raw_hdr : NULL, exheader,
				     code, code_len, title_id,
				     ncch_out, ncch_len);
	free(code);
	return rc;
}
#endif

void l3ds_nwm_set_log_dir(const char *sd_linux_dir)
{
#ifdef __3DS__
	g_nwm_logdir = sd_linux_dir;
#else
	(void)sd_linux_dir;
#endif
}

int l3ds_nwm_dump_from_horizon(bool is_new3ds, const char *out_path,
			       L3dsNwmInfo *info)
{
	if (info)
		memset(info, 0, sizeof(*info));
	if (!out_path || !*out_path)
		return -1;

#ifdef __3DS__
	uint64_t tids[3];
	int ntids = 0;
	if (is_new3ds) {
		tids[ntids++] = L3DS_TID_NWM_N3DS_SAFE;
		tids[ntids++] = L3DS_TID_NWM_O3DS_SAFE;
		tids[ntids++] = L3DS_TID_NWM_NORMAL;
	} else {
		tids[ntids++] = L3DS_TID_NWM_O3DS_SAFE;
		tids[ntids++] = L3DS_TID_NWM_NORMAL;
	}

	Result last_rc = 0, last_re = 0;
	uint64_t last_tid = tids[0];

	for (int i = 0; i < ntids; i++) {
		uint8_t *ncch = NULL;
		size_t ncch_len = 0;
		Result rc = 0, re = 0;
		last_tid = tids[i];
		if (try_dump_nwm_title(tids[i], &ncch, &ncch_len, &rc, &re) != 0) {
			last_rc = rc;
			last_re = re;
			continue;
		}

		L3dsNwmInfo check;
		if (l3ds_nwm_validate_ncch(ncch, ncch_len, &check) != 0) {
			free(ncch);
			if (info)
				*info = check;
			continue;
		}

		char werr[128] = {0};
		if (l3ds_write_file_atomic(out_path, ncch, ncch_len,
					   werr, sizeof(werr)) != 0) {
			free(ncch);
			if (info)
				snprintf(info->error, sizeof(info->error),
					 "SD write failed: %s", werr);
			return -1;
		}
		free(ncch);
		check.title_id = tids[i];
		if (info)
			*info = check;
		return 0;
	}

	if (info && info->error[0] == '\0') {
		snprintf(info->error, sizeof(info->error),
			 "NWM %08lX read failed (code=0x%08lX exh=0x%08lX)",
			 (unsigned long)(last_tid & 0xFFFFFFFFu),
			 (unsigned long)last_rc, (unsigned long)last_re);
	}
	return -1;
#else
	(void)is_new3ds;
	if (info)
		snprintf(info->error, sizeof(info->error),
			 "Horizon FS unavailable on host");
	return -1;
#endif
}
