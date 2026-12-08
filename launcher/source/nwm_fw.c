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
#include "crypto_util.h"
#include "sd_install.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __3DS__
#include <malloc.h>
#include <3ds.h>
#include "settings.h"
#endif

#define AR6014_MAIN_DST    0x00524C00u
#define AR6014_STUB_DST    0x00527000u
#define AR6014_DB_DST      0x0053FE18u
#define AR6014_POOL_MARKER 0x000003EDu
#define NWM_MAX_FILE_SIZE  (8u << 20) /* SAFE_MODE NWM is < 1 MiB */
#define NWM_RES_BAD_EXEFS_READ ((int32_t)0xE0C046F9u)
#define NWM_DUMP_BUDGET_MS UINT64_C(15000)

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

	if (ncand != 1) {
		free(code);
		snprintf(info->error, sizeof(info->error),
			 "found %d firmware literal pools (expected 1)", ncand);
		return -1;
	}

	{
		uint8_t d[L3DS_SHA256_LEN];
		L3dsSha256Ctx c;
		l3ds_sha256(code, code_len, d);
		l3ds_hex_encode(d, sizeof(d), info->code_sha256);
		l3ds_sha256_init(&c);
		for (int i = 0; i < 4; i++)
			l3ds_sha256_update(&c, code + found[i].off, found[i].len);
		l3ds_sha256_final(&c, d);
		l3ds_hex_encode(d, sizeof(d), info->fw_sha256);
	}
	free(code);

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

int32_t l3ds_nwm_read_all_cb(uint64_t size, L3dsNwmReadFn read_fn, void *ctx,
			     uint8_t **out, size_t *out_len)
{
	if (!read_fn || !out || !out_len)
		return (int32_t)0xE0E007F2u;
	*out = NULL;
	*out_len = 0;

	if (size == 0 || size > NWM_MAX_FILE_SIZE)
		return (int32_t)0xC8804478u;

	uint8_t *buf = (uint8_t *)malloc((size_t)size);
	if (!buf)
		return (int32_t)0xD86007F9u;

	/* Retail Process9 SHA-256-verifies ExeFS sections on read and returns
	 * 0xE0C046F9 (IncorrectExeFSReadSize) unless offset==0 and len==size.
	 * Match braindump, DSP1, and Luma loader by issuing a single full-size
	 * read first. */
	uint32_t got = 0;
	int32_t first_res = read_fn(ctx, &got, 0, buf, (uint32_t)size);
	if (first_res >= 0) {
		if (got == (uint32_t)size) {
			*out = buf;
			*out_len = (size_t)size;
			return 0;
		}
		if (got == 0 || got > (uint32_t)size) {
			free(buf);
			return (int32_t)0xC8804478u;
		}
		/* Short read: continue draining remaining bytes like Luma IFile_Read. */
		uint64_t pos = got;
		while (pos < size) {
			uint32_t cg = 0;
			uint32_t left = (uint32_t)(size - pos);
			int32_t r = read_fn(ctx, &cg, pos, buf + pos, left);
			if (r < 0 || cg == 0 || cg > left) {
				free(buf);
				return r < 0 ? r : (int32_t)0xC8804478u;
			}
			pos += cg;
		}
		*out = buf;
		*out_len = (size_t)size;
		return 0;
	}

	/* On 0xE0C046F9, smaller chunks violate the same whole-file rule. */
	if (first_res == NWM_RES_BAD_EXEFS_READ || size <= 0x10000u) {
		free(buf);
		return first_res;
	}

	/* Fallback for other errors (e.g. hypothetical IPC buffer cap): 64 KiB chunks. */
	uint64_t pos = 0;
	int32_t chunk_res = 0;
	while (pos < size) {
		uint32_t chunk = (size - pos > 0x10000u) ? 0x10000u : (uint32_t)(size - pos);
		uint32_t cg = 0;
		chunk_res = read_fn(ctx, &cg, pos, buf + pos, chunk);
		if (chunk_res < 0 || cg == 0 || cg > chunk) {
			free(buf);
			if (pos > 0)
				return chunk_res < 0 ? chunk_res : (int32_t)0xC8804478u;
			return first_res;
		}
		pos += cg;
	}
	*out = buf;
	*out_len = (size_t)size;
	return 0;
}

#ifdef __3DS__
_Static_assert(sizeof(ExHeader_Info) == 0x400, "ExHeader_Info must be 0x400 bytes");
_Static_assert(sizeof(FS_ProgramInfo) == 16, "FS_ProgramInfo must be 16 bytes");

#define L3DS_SERVICEOP_STEAL_CLIENT_SESSION 0u
#define L3DS_SYSMODULE_CXI_COOKIE_HI        0xEEEE0000u

static const char *g_nwm_logdir = NULL;
#define NWMLOG(...) do { if (g_nwm_logdir) l3ds_launcher_log(g_nwm_logdir, __VA_ARGS__); } while (0)

static bool has_luma_kext(void)
{
	/* Luma3DS k11_extension GetSystemInfoHook(out, 0x20000, 0) returns 1.
	 * Stock Horizon and Azahar do not, preventing svc 0xB0 outside Luma. */
	s64 out = 0;
	return svcGetSystemInfo(&out, 0x20000, 0) == 1;
}

/* Luma3DS custom SVC 0xB0: svcControlService(ServiceOp op, void *arg1, const char *arg2).
 * Luma's svcHandler.s dispatches alteredSvcTable[0xB0] without checking the ExHeader SVC ACL.
 * Caller MUST verify has_luma_kext() first. */
static __attribute__((target("arm"), noinline)) Result
l3ds_svc_control_service(u32 op, Handle *out, const char *name)
{
	register u32 r0 __asm__("r0") = op;
	register u32 r1 __asm__("r1") = (u32)out;
	register u32 r2 __asm__("r2") = (u32)name;
	__asm__ __volatile__(
		"svc 0xB0"
		: "+r"(r0), "+r"(r1), "+r"(r2)
		:
		: "r3", "r12", "memory", "cc");
	return (Result)r0;
}

static u64 elapsed_ms(u64 t0)
{
	return osGetTime() - t0;
}

static bool budget_exceeded(u64 t0)
{
	return elapsed_ms(t0) >= NWM_DUMP_BUDGET_MS;
}

static int32_t fs_read_cb(void *ctx, uint32_t *got, uint64_t offset,
			  void *buf, uint32_t len)
{
	Handle fh = *(const Handle *)ctx;
	u32 n = 0;
	Result r = FSFILE_Read(fh, &n, (u64)offset, buf, (u32)len);
	*got = (uint32_t)n;
	return (int32_t)r;
}

static Result read_fs_handle_all(Handle fh, uint8_t **out, size_t *out_len,
				 Result *sz_res_out, u64 *sz_out)
{
	u64 size = 0;
	Result res = FSFILE_GetSize(fh, &size);
	if (sz_res_out)
		*sz_res_out = res;
	if (sz_out)
		*sz_out = size;
	if (R_FAILED(res))
		return res;
	return (Result)l3ds_nwm_read_all_cb(size, fs_read_cb, &fh, out, out_len);
}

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
	*fh = 0;
	return FSUSER_OpenFileDirectly(fh, ARCHIVE_SAVEDATA_AND_CONTENT,
				       ap, fp, FS_OPEN_READ, 0);
}

/* Non-blocking service open with optional Luma session-steal fallback.
 *
 * Per libctru srv.h and Luma sm/source/services.c:179:
 *  - srvSetBlockingPolicy(true) makes srvGetServiceHandleDirect return
 *    0xD0401834 (WOULDBLOCK) when maxSessions is full, instead of hanging.
 *  - srvGetServiceHandleDirect STILL blocks if a service is unregistered
 *    (0xD0406401), so we check srvIsServiceRegistered() first.
 *  - Luma ControlService.c:90 returns positive 0x09401BFE when not found
 *    (R_SUCCEEDED() is true!), so steal requires (r == 0 && h != 0).
 *  - Closing a stolen handle via svcCloseHandle() only decrements our handle
 *    table refcount; the original owner's handle stays intact. */
static Result open_service_nb(const char *name, Handle *out, bool *stolen_out,
			      bool kext)
{
	*out = 0;
	*stolen_out = false;

	Handle env_h = envGetHandle(name);
	if (env_h != 0) {
		Handle dup = 0;
		Result r_dup = svcDuplicateHandle(&dup, env_h);
		if (R_SUCCEEDED(r_dup) && dup != 0) {
			NWMLOG("nwm: svc %s env=0", name);
			*out = dup;
			return 0;
		}
		NWMLOG("nwm: svc %s env_dup=%08lX", name, (unsigned long)r_dup);
	}

	Result last_res = (Result)0xD88007FAu;
	bool registered = false;
	Result r_reg = srvIsServiceRegistered(&registered, name);
	if (R_FAILED(r_reg)) {
		NWMLOG("nwm: svc %s is_reg=%08lX", name, (unsigned long)r_reg);
		last_res = r_reg;
	} else if (!registered) {
		NWMLOG("nwm: svc %s not registered", name);
		last_res = (Result)0xD0406401u;
	} else {
		Handle h = 0;
		srvSetBlockingPolicy(true);
		Result r_dir = srvGetServiceHandleDirect(&h, name);
		srvSetBlockingPolicy(false);
		NWMLOG("nwm: svc %s direct=%08lX", name, (unsigned long)r_dir);
		if (R_SUCCEEDED(r_dir) && h != 0) {
			*out = h;
			return 0;
		}
		last_res = R_FAILED(r_dir) ? r_dir : (Result)0xD8E007F7u;
	}

	if (kext) {
		Handle sh = 0;
		Result r_steal = l3ds_svc_control_service(
			L3DS_SERVICEOP_STEAL_CLIENT_SESSION, &sh, name);
		NWMLOG("nwm: svc %s steal=%08lX h=%08lX", name,
		       (unsigned long)r_steal, (unsigned long)sh);
		if (r_steal == 0 && sh != 0) {
			*out = sh;
			*stolen_out = true;
			return 0;
		}
		if (R_FAILED(r_steal))
			last_res = r_steal;
	}

	return last_res;
}

static Result ipc_reg_program(Handle h, u64 *prog_handle, u64 title_id)
{
	/* Both Loader (cmd 2) and PxiPM (cmd 2) use identical IPC header 0x00020200. */
	FS_ProgramInfo pi;
	memset(&pi, 0, sizeof(pi));
	pi.programId = title_id;
	pi.mediaType = MEDIATYPE_NAND;

	u32 *cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(0x2, 8, 0);
	memcpy(&cmd[1], &pi, sizeof(pi));
	memcpy(&cmd[5], &pi, sizeof(pi));

	Result res = svcSendSyncRequest(h);
	if (R_FAILED(res))
		return res;
	res = (Result)cmd[1];
	if (R_SUCCEEDED(res))
		*prog_handle = ((u64)cmd[3] << 32) | cmd[2];
	return res;
}

static Result ipc_unreg_program(Handle h, u64 prog_handle)
{
	/* Both Loader (cmd 3) and PxiPM (cmd 3) use identical IPC header 0x00030080. */
	u32 *cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(0x3, 2, 0);
	cmd[1] = (u32)(prog_handle & 0xFFFFFFFFu);
	cmd[2] = (u32)(prog_handle >> 32);

	Result res = svcSendSyncRequest(h);
	if (R_FAILED(res))
		return res;
	return (Result)cmd[1];
}

static Result ipc_loader_get_info(Handle h, uint8_t exheader[0x400], u64 prog_handle)
{
	u32 *cmd = getThreadCommandBuffer();
	u32 *sbuf = getThreadStaticBuffers();

	cmd[0] = IPC_MakeHeader(0x4, 2, 0);
	cmd[1] = (u32)(prog_handle & 0xFFFFFFFFu);
	cmd[2] = (u32)(prog_handle >> 32);

	u32 saved[2] = { sbuf[0], sbuf[1] };
	sbuf[0] = IPC_Desc_StaticBuffer(0x400, 0);
	sbuf[1] = (u32)exheader;

	Result res = svcSendSyncRequest(h);
	/* Always restore TLS static buffers even on transport error. */
	sbuf[0] = saved[0];
	sbuf[1] = saved[1];

	if (R_FAILED(res))
		return res;
	return (Result)cmd[1];
}

static Result ipc_pxipm_get_info(Handle h, uint8_t exheader[0x400], u64 prog_handle)
{
	/* Align to 0x400 so the 0x400-byte buffer sits in a single 4 KiB page
	 * for IPC_Desc_PXIBuffer translation. */
	uint8_t *aligned = (uint8_t *)memalign(0x400, 0x400);
	if (!aligned)
		return (Result)0xD86007F9u;
	memset(aligned, 0, 0x400);

	u32 *cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(0x1, 2, 2);
	cmd[1] = (u32)(prog_handle & 0xFFFFFFFFu);
	cmd[2] = (u32)(prog_handle >> 32);
	cmd[3] = IPC_Desc_PXIBuffer(0x400, 0, false);
	cmd[4] = (u32)aligned;

	Result res = svcSendSyncRequest(h);
	if (R_SUCCEEDED(res))
		res = (Result)cmd[1];
	if (R_SUCCEEDED(res))
		memcpy(exheader, aligned, 0x400);
	free(aligned);
	return res;
}

/* Strictly read-only fs:LDR read using a Process9 programHandle on
 * ARCHIVE_SAVEDATA_AND_CONTENT2 (0x2345678E), matching Luma loader.c:203. */
static Result read_code_via_fsldr(u64 prog_handle, bool kext,
				  uint8_t **code_out, size_t *code_len_out,
				  char *src_out, size_t src_cap)
{
	Handle fsldr = 0;
	bool stolen = false;
	Result res = open_service_nb("fs:LDR", &fsldr, &stolen, kext);
	if (R_FAILED(res))
		return res;

	/* CRITICAL: Only call FS:Initialize (0x08010002) on a freshly opened
	 * session. A stolen session belongs to Luma's loader sysmodule, which
	 * already initialized it with loader's PID; re-initializing it would
	 * overwrite loader's session PID binding. */
	if (!stolen) {
		u32 *cmd = getThreadCommandBuffer();
		cmd[0] = IPC_MakeHeader(0x0801, 0, 2);
		cmd[1] = IPC_Desc_CurProcessId();
		res = svcSendSyncRequest(fsldr);
		if (R_SUCCEEDED(res))
			res = (Result)cmd[1];
		NWMLOG("nwm: fsldr init=%08lX", (unsigned long)res);
		if (R_FAILED(res)) {
			svcCloseHandle(fsldr);
			return res;
		}
	}

	struct {
		u32 content_type;
		char name[8];
	} fp_data;
	_Static_assert(sizeof(fp_data) == 12, "fs:LDR ContentPath must be 12 bytes");
	memcpy(fp_data.name, ".code\0\0\0", 8);

	Result last_err = (Result)0xD8E007F7u;
	/* Luma loader.c uses content_type=1 (.code); try 2 (ExeFS) as backup. */
	for (u32 ctype = 1; ctype <= 2; ctype++) {
		fp_data.content_type = ctype;

		/* FS:OpenFileDirectly (0x08030204), strictly FS_OPEN_READ. */
		u32 *cmd = getThreadCommandBuffer();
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

		Result r_open = svcSendSyncRequest(fsldr);
		Handle fh = 0;
		if (R_SUCCEEDED(r_open)) {
			r_open = (Result)cmd[1];
			if (R_SUCCEEDED(r_open))
				fh = cmd[3];
		}
		if (R_SUCCEEDED(r_open) && fh == 0)
			r_open = (Result)0xD8E007F7u;

		Result r_sz = 0, r_rd = r_open;
		u64 fsz = 0;
		uint8_t *buf = NULL;
		size_t blen = 0;
		if (R_SUCCEEDED(r_open)) {
			r_rd = read_fs_handle_all(fh, &buf, &blen, &r_sz, &fsz);
			FSFILE_Close(fh);
		}
		NWMLOG("nwm: fsldr%s t=%lu open=%08lX sz_r=%08lX sz=%llu rd=%08lX got=%lu",
		       stolen ? "*" : "", (unsigned long)ctype,
		       (unsigned long)r_open, (unsigned long)r_sz,
		       (unsigned long long)fsz, (unsigned long)r_rd,
		       (unsigned long)blen);

		if (R_SUCCEEDED(r_rd) && buf && blen > 0) {
			svcCloseHandle(fsldr);
			*code_out = buf;
			*code_len_out = blen;
			if (src_out && src_cap)
				snprintf(src_out, src_cap, "fs:LDR%s(t%lu)",
					 stolen ? "*" : "", (unsigned long)ctype);
			return 0;
		}
		free(buf);
		last_err = r_rd;
	}

	svcCloseHandle(fsldr);
	return last_err;
}

static bool pair_validates(const uint8_t exheader[0x400],
			   const uint8_t *code, size_t code_len,
			   u64 title_id, char *err_out, size_t err_cap)
{
	uint8_t *tmp = NULL;
	size_t tmp_len = 0;
	if (l3ds_nwm_build_ncch(NULL, exheader, code, code_len, title_id,
				&tmp, &tmp_len) != 0) {
		if (err_out && err_cap)
			snprintf(err_out, err_cap, "build_ncch failed");
		return false;
	}
	L3dsNwmInfo chk;
	int rc = l3ds_nwm_validate_ncch(tmp, tmp_len, &chk);
	free(tmp);
	if (rc != 0 && err_out && err_cap)
		snprintf(err_out, err_cap, "%s", chk.error);
	return rc == 0;
}

static void log_exheader_summary(const char *tag, Result r_info,
				 const uint8_t exheader[0x400])
{
	if (R_FAILED(r_info)) {
		NWMLOG("nwm: %s get_info=%08lX", tag, (unsigned long)r_info);
		return;
	}
	u64 exh_tid = le64(exheader + 0x200); /* aci.local_caps.title_id */
	unsigned comp = (unsigned)(exheader[0x0D] & 1u);
	u32 tsz = le32(exheader + 0x18);
	u32 rsz = le32(exheader + 0x28);
	u32 dsz = le32(exheader + 0x38);
	NWMLOG("nwm: %s get_info=0 tid=%016llX comp=%u t=%lX r=%lX d=%lX",
	       tag, (unsigned long long)exh_tid, comp,
	       (unsigned long)tsz, (unsigned long)rsz, (unsigned long)dsz);
}

static void try_reg_service_tier(const char *svc_name, bool is_loader,
				 u64 title_id, bool kext, u64 t0,
				 uint8_t exheader[0x400], bool *has_exh,
				 Result *r_exh, char exh_src[16],
				 uint8_t **code, size_t *code_len,
				 Result *r_code, char code_src[16])
{
	if (budget_exceeded(t0)) {
		NWMLOG("nwm: skip %s (budget exceeded)", svc_name);
		return;
	}
	Handle h = 0;
	bool stolen = false;
	Result r_open = open_service_nb(svc_name, &h, &stolen, kext);
	if (R_FAILED(r_open)) {
		if (!*has_exh)
			*r_exh = r_open;
		return;
	}

	u64 prog_handle = 0;
	Result r_reg = ipc_reg_program(h, &prog_handle, title_id);
	NWMLOG("nwm: %s%s reg_prog=%08lX ph=%016llX",
	       svc_name, stolen ? "*" : "",
	       (unsigned long)r_reg, (unsigned long long)prog_handle);
	if (R_FAILED(r_reg)) {
		if (!*has_exh)
			*r_exh = r_reg;
		svcCloseHandle(h);
		return;
	}

	if (!*has_exh) {
		Result r_info = is_loader
			? ipc_loader_get_info(h, exheader, prog_handle)
			: ipc_pxipm_get_info(h, exheader, prog_handle);
		log_exheader_summary(svc_name, r_info, exheader);
		*r_exh = r_info;
		if (R_SUCCEEDED(r_info)) {
			*has_exh = true;
			snprintf(exh_src, 16, "%s%s", svc_name, stolen ? "*" : "");
		}
	}

	bool is_cxi_cookie = is_loader &&
		((u32)(prog_handle >> 32) == L3DS_SYSMODULE_CXI_COOKIE_HI);
	if (is_cxi_cookie) {
		NWMLOG("nwm: Loader returned external CXI cookie; skip fs:LDR");
	} else {
		/* If fs:USER already gave us .code, verify it pairs with this ExHeader
		 * while prog_handle is still live; if not, re-read via fs:LDR. */
		if (*code && *has_exh) {
			char verr[128] = {0};
			if (!pair_validates(exheader, *code, *code_len, title_id,
					    verr, sizeof(verr))) {
				NWMLOG("nwm: %s code failed validation (%s); trying fs:LDR",
				       code_src, verr);
				free(*code);
				*code = NULL;
				*code_len = 0;
			}
		}
		if (!*code && !budget_exceeded(t0)) {
			*r_code = read_code_via_fsldr(prog_handle, kext,
						      code, code_len,
						      code_src, 16);
		}
	}

	Result r_unreg = ipc_unreg_program(h, prog_handle);
	if (R_FAILED(r_unreg))
		NWMLOG("nwm: %s unreg=%08lX", svc_name, (unsigned long)r_unreg);
	svcCloseHandle(h);
}

static int try_dump_nwm_title(u64 title_id, bool kext, u64 t0,
			      uint8_t **ncch_out, size_t *ncch_len,
			      char src_out[32],
			      Result *r_code_out, Result *r_exh_out)
{
	_Alignas(8) uint8_t exheader[0x400];
	bool has_exh = false;
	uint8_t *code = NULL;
	size_t code_len = 0;
	char code_src[16] = "none";
	char exh_src[16] = "none";
	Result r_code = (Result)0xD8E007F7u;
	Result r_exh = (Result)0xD8E007F7u;

	NWMLOG("nwm: try %016llX (t=%llums)",
	       (unsigned long long)title_id, (unsigned long long)elapsed_ms(t0));

	/* Tier C1: decrypted ExeFS .code via fs:USER ARCHIVE_SAVEDATA_AND_CONTENT
	 * (0x2345678A, FS_OPEN_READ). Try type=2 (ExeFS, used by braindump/DSP1)
	 * first, then type=1 (Code), issuing a single full-size FSFILE_Read(). */
	static const u32 ntypes[2] = { 2u, 1u };
	for (int k = 0; k < 2 && !code && !budget_exceeded(t0); k++) {
		u32 ntype = ntypes[k];
		u32 fp_code[5] = { 0, 0, ntype, 0x646F632Eu, 0x00000065u }; /* ".code\0\0\0" */
		Handle fh = 0;
		Result r_open = open_ncch_ro(title_id, fp_code, &fh);
		Result r_sz = 0, r_rd = r_open;
		u64 fsz = 0;
		if (R_SUCCEEDED(r_open) && fh != 0) {
			r_rd = read_fs_handle_all(fh, &code, &code_len, &r_sz, &fsz);
			FSFILE_Close(fh);
		} else if (R_SUCCEEDED(r_open)) {
			r_open = r_rd = (Result)0xD8E007F7u;
		}
		NWMLOG("nwm: fsuser t=%lu open=%08lX sz_r=%08lX sz=%llu rd=%08lX got=%lu",
		       (unsigned long)ntype, (unsigned long)r_open,
		       (unsigned long)r_sz, (unsigned long long)fsz,
		       (unsigned long)r_rd, (unsigned long)code_len);
		r_code = r_rd;
		if (R_SUCCEEDED(r_rd) && code && code_len > 0)
			snprintf(code_src, sizeof(code_src), "fs:USER(t%lu)",
				 (unsigned long)ntype);
	}

	/* Tier E1/E2 (+ C2): Luma's "Loader" service (maxSessions=2; pm holds 1,
	 * so slot 2 is normally free without stealing; steals if busy). */
	if (!has_exh || !code) {
		try_reg_service_tier("Loader", true, title_id, kext, t0,
				     exheader, &has_exh, &r_exh, exh_src,
				     &code, &code_len, &r_code, code_src);
	}

	/* Tier E3 (+ C2): "PxiPM" directly or stolen via Luma svcControlService.
	 * Also recovers if Loader returned an external CXI cookie (0xEEEE0000). */
	if ((!has_exh || !code) && !budget_exceeded(t0)) {
		try_reg_service_tier("PxiPM", false, title_id, kext, t0,
				     exheader, &has_exh, &r_exh, exh_src,
				     &code, &code_len, &r_code, code_src);
	}

	/* Tier E4 (compat only): legacy fs:USER type=3 ExHeader probe.
	 * On retail Horizon 0x2345678A has no type=3 path (0xE0E046BE InvalidPath),
	 * so this only runs when both Loader and PxiPM failed. */
	if (!has_exh && !budget_exceeded(t0)) {
		static const u32 fp_exh[5] = { 0, 0, 3, 0, 0 };
		Handle fh = 0;
		Result r_leg = open_ncch_ro(title_id, fp_exh, &fh);
		if (R_SUCCEEDED(r_leg) && fh != 0) {
			u32 got = 0;
			r_leg = FSFILE_Read(fh, &got, 0, exheader, sizeof(exheader));
			if (R_SUCCEEDED(r_leg) && got == sizeof(exheader)) {
				has_exh = true;
				r_exh = 0;
				snprintf(exh_src, sizeof(exh_src), "fs:USER(t3)");
			}
			FSFILE_Close(fh);
		}
		NWMLOG("nwm: fsuser exh_legacy=%08lX", (unsigned long)r_leg);
	}

	/* Ensure blocking policy is always restored to libctru default. */
	srvSetBlockingPolicy(false);

	*r_code_out = r_code;
	*r_exh_out = r_exh;

	if (!has_exh || !code) {
		NWMLOG("nwm: miss %016llX has_exh=%d(%08lX) has_code=%d(%08lX)",
		       (unsigned long long)title_id,
		       has_exh, (unsigned long)r_exh,
		       code != NULL, (unsigned long)r_code);
		free(code);
		return -1;
	}

	int rc = l3ds_nwm_build_ncch(NULL, exheader, code, code_len, title_id,
				     ncch_out, ncch_len);
	free(code);
	if (rc == 0 && src_out)
		snprintf(src_out, 32, "%s+%s", code_src, exh_src);
	return rc;
}
#endif

const char *l3ds_nwm_result_hint(uint32_t res)
{
	/* Decoded from the Result bit fields (level/summary/module/description,
	 * 3dbrew "Error codes"); the meanings are what we saw on retail HW. */
	switch (res) {
	case 0: return "ok";
	case 0xE0E046BEu: return "FS InvalidArgument/702 invalid path: no ExHeader/NCCH-header path via fs:USER";
	case 0xE0C046F9u: return "FS NotSupported/761 IncorrectExeFSReadSize: .code not readable via fs:USER (FSPXI only)";
	case 0xD0401834u: return "OS WouldBlock/52: service port full, no free session (non-blocking srv)";
	case 0xD8E007F7u: return "not attempted / not found";
	case 0xD8E06406u: return "SRV/6 access denied: service not in our ExHeader";
	case 0xC8804478u: return "FS NotFound/120: title or file not found / short read";
	default: return "unknown";
	}
}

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

	bool kext = has_luma_kext();
	u64 t0 = osGetTime();
	NWMLOG("nwm: start is_n3ds=%d kext=%d budget=%llums",
	       is_new3ds ? 1 : 0, kext ? 1 : 0,
	       (unsigned long long)NWM_DUMP_BUDGET_MS);

	Result last_rc = 0, last_re = 0;
	uint64_t last_tid = tids[0];
	bool timed_out = false;

	for (int i = 0; i < ntids; i++) {
		if (budget_exceeded(t0)) {
			timed_out = true;
			NWMLOG("nwm: timeout budget exceeded (%llums)",
			       (unsigned long long)elapsed_ms(t0));
			break;
		}
		uint8_t *ncch = NULL;
		size_t ncch_len = 0;
		char src[32] = {0};
		Result rc = 0, re = 0;
		last_tid = tids[i];
		if (try_dump_nwm_title(tids[i], kext, t0, &ncch, &ncch_len,
				       src, &rc, &re) != 0) {
			last_rc = rc;
			last_re = re;
			continue;
		}

		L3dsNwmInfo check;
		if (l3ds_nwm_validate_ncch(ncch, ncch_len, &check) != 0) {
			NWMLOG("nwm: validate %016llX (%s) failed: %s",
			       (unsigned long long)tids[i], src, check.error);
			free(ncch);
			if (info)
				*info = check;
			continue;
		}

		char werr[128] = {0};
		if (l3ds_write_file_atomic(out_path, ncch, ncch_len,
					   werr, sizeof(werr)) != 0) {
			NWMLOG("nwm: atomic write failed: %s", werr);
			free(ncch);
			if (info)
				snprintf(info->error, sizeof(info->error),
					 "SD write failed: %s", werr);
			return -1;
		}
		free(ncch);
		check.title_id = tids[i];
		snprintf(check.source, sizeof(check.source), "%s", src);
		NWMLOG("nwm: ok %016llX via %s (%s pool, code=%zu, ncch=%zu, fw=%zu, t=%llums)",
		       (unsigned long long)tids[i], check.source,
		       check.layout_name, check.code_size, ncch_len,
		       check.container_size, (unsigned long long)elapsed_ms(t0));
		NWMLOG("nwm: sha256 code=%s fw=%s", check.code_sha256, check.fw_sha256);
		if (info)
			*info = check;
		return 0;
	}

	if (info && info->error[0] == '\0') {
		if (timed_out) {
			snprintf(info->error, sizeof(info->error),
				 "NWM dump timed out after %llu ms",
				 (unsigned long long)elapsed_ms(t0));
		} else {
			snprintf(info->error, sizeof(info->error),
				 "NWM %08lX read failed (code=0x%08lX exh=0x%08lX)",
				 (unsigned long)(last_tid & 0xFFFFFFFFu),
				 (unsigned long)last_rc, (unsigned long)last_re);
		}
		NWMLOG("nwm: failed: code=%08lX (%s) exh=%08lX (%s)",
		       (unsigned long)last_rc, l3ds_nwm_result_hint((uint32_t)last_rc),
		       (unsigned long)last_re, l3ds_nwm_result_hint((uint32_t)last_re));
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
