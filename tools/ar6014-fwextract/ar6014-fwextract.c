// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ar6014-fwextract - build the ath6kl "AR6014FW" firmware container from the
 * Nintendo 3DS NWM (WiFi) system module, dumped and decrypted by the user
 * from their own console with GodMode9.
 *
 * Input:  a decrypted NCCH (.app) of title 00040130-00002D03 (SAFE_MODE NWM),
 *         20002D03 (New 3DS SAFE_MODE NWM) or 00002D02 (NWM).
 * Output: the container read by the AR6014 support in ath6kl (init.c,
 *         ath6kl_upload_ar6014_firmware):
 *
 *   "AR6014FW", u32 version (1), u32 nparts,
 *   nparts * { u32 method, u32 addr, u32 len },   method: 0 write, 1 LZ, 2 exec
 *   data blobs concatenated in part order (exec parts carry none)
 *
 * How the blobs are found (3dbrew "NWM Services" - "Wi-Fi chip and firmware",
 * GBATEK "3DS Files - Module NWM"): the firmware is embedded in the NWM .code
 * and referenced from an ARM11 literal pool that starts with the main
 * firmware load address 0x00524C00, followed by 0x000003ED and (end, start)
 * pointer pairs. Two pool layouts exist across NWM versions. The pointers are
 * virtual addresses that are mapped back to .code offsets with the code-set
 * info from the NCCH extended header. The upload sequence mirrors NWM:
 *
 *   write stub data -> 0x524C00, write stub code -> 0x527000,
 *   execute 0x927000 (stub, reads the calibration EEPROM),
 *   LZ-download main "type1" firmware -> 0x524C00,
 *   write the dataset/patch database -> 0x53FE18,
 *   host_interest[0x18] (hi_dset_list_head) = 0x53FE18.
 *
 * Every offset and size is bounds-checked; on any doubt the tool refuses to
 * write anything rather than guess.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AR6014_MAIN_DST		0x00524C00u
#define AR6014_STUB_DST		0x00527000u
#define AR6014_STUB_EXEC	0x00927000u
#define AR6014_DB_DST		0x0053FE18u
#define AR6014_HI_BASE		0x00520000u
#define AR6014_POOL_MARKER	0x000003EDu

enum { M_WRITE = 0, M_LZ = 1, M_EXEC = 2 };

static const char *prog = "ar6014-fwextract";

static void die(const char *fmt, const char *arg)
{
	fprintf(stderr, "%s: ", prog);
	fprintf(stderr, fmt, arg);
	fputc('\n', stderr);
	exit(1);
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static uint8_t *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long sz;

	if (!f)
		die("cannot open %s", path);
	if (fseek(f, 0, SEEK_END) || (sz = ftell(f)) < 0 || fseek(f, 0, SEEK_SET))
		die("cannot size %s", path);
	if (sz > 64L << 20)
		die("%s is implausibly large for an NWM .app", path);
	buf = malloc(sz ? sz : 1);
	if (!buf || fread(buf, 1, sz, f) != (size_t)sz)
		die("cannot read %s", path);
	fclose(f);
	*len = sz;
	return buf;
}

/*
 * 3DS ExeFS .code "backwards LZ" decompression. The last 8 bytes are a
 * footer: u32 (header_len << 24 | compressed_len), u32 extra size. Data is
 * consumed from the end towards the start; anything before the compressed
 * region is stored verbatim. Reads from `in`, writes to a separate buffer.
 */
static uint8_t *blz_decompress(const uint8_t *in, size_t len, size_t *outlen)
{
	uint32_t btb, add, clen, hdr;
	size_t dlen, ip, op, stop;
	uint8_t *out;

	if (len < 8)
		die("%s", ".code too small to be compressed");
	btb = le32(in + len - 8);
	add = le32(in + len - 4);
	clen = btb & 0xFFFFFF;
	hdr = btb >> 24;
	if (hdr < 8 || hdr > clen || clen > len || add > (64u << 20))
		die("%s", "bad .code compression footer");
	dlen = len + add;
	out = malloc(dlen);
	if (!out)
		die("%s", "out of memory");
	memcpy(out, in, len);
	memset(out + len, 0, add);

	stop = len - clen;
	ip = len - hdr;
	op = dlen;
	while (ip > stop) {
		uint8_t ctrl = in[--ip];
		for (int bit = 0; bit < 8 && ip > stop; bit++, ctrl <<= 1) {
			if (ctrl & 0x80) {
				unsigned hi, lo, n, disp;

				if (ip < stop + 2)
					die("%s", ".code LZ stream truncated");
				hi = in[--ip];
				lo = in[--ip];
				n = (hi >> 4) + 3;
				disp = (((hi & 0xF) << 8) | lo) + 3;
				if (op < n || op - n < stop || op - 1 + disp >= dlen)
					die("%s", ".code LZ reference out of range");
				while (n--) {
					op--;
					out[op] = out[op + disp];
				}
			} else {
				if (op <= stop)
					die("%s", ".code LZ literal out of range");
				out[--op] = in[--ip];
			}
		}
	}
	if (op != stop)
		fprintf(stderr, "%s: warning: .code LZ stream ended at 0x%zx, expected 0x%zx\n",
			prog, op, stop);
	*outlen = dlen;
	return out;
}

struct seg { uint32_t addr, size, off; };

/* map [start, end) virtual addresses to exactly one .code segment */
static int resolve(const struct seg *segs, int nseg, uint32_t start,
		   uint32_t end, size_t *off)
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

struct layout {
	const char *name;
	unsigned marker, db_dst, stub_dst;
	/* (start-pointer, end-pointer) offsets from the pool's 0x524C00 word,
	 * in order: stub data, stub code, main type1, database */
	unsigned pair[4][2];
};

static const struct layout layouts[] = {
	{ "newer", 0x04, 0x28, 0x34,
	  { { 0x3c, 0x38 }, { 0x30, 0x2c }, { 0x0c, 0x08 }, { 0x24, 0x20 } } },
	{ "older", 0x48, 0x0c, 0x18,
	  { { 0x28, 0x24 }, { 0x20, 0x1c }, { 0x3c, 0x38 }, { 0x14, 0x10 } } },
};

struct blob { size_t off, len; };

int main(int argc, char **argv)
{
	const char *labels[4] = { "stub data", "stub code", "main type1", "database" };
	uint8_t *raw, *code;
	size_t rawlen, codelen, exefs, codeoff = 0, codesz = 0;
	struct seg segs[3];
	int nseg = 0, ncand = 0;
	struct blob found[4] = { 0 }, cand[8][4];
	const char *found_layout = NULL;
	size_t found_pool = 0;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <decrypted nwm .app> <fw-ar6014.bin>\n", prog);
		return 2;
	}
	raw = read_file(argv[1], &rawlen);

	/* --- NCCH header --- */
	if (rawlen < 0x600 || memcmp(raw + 0x100, "NCCH", 4))
		die("%s is not an NCCH (.app) file", argv[1]);
	if (!(raw[0x18F] & 0x04))
		die("%s is still encrypted - run GodMode9's \"decrypt\" on it first", argv[1]);
	if (le32(raw + 0x180) < 0x400)
		die("%s has no extended header", argv[1]);
	exefs = (size_t)le32(raw + 0x1A0) * 0x200;
	if (!exefs || exefs + 0x200 > rawlen)
		die("%s has no ExeFS", argv[1]);

	/* --- ExeFS: find .code by name --- */
	for (int k = 0; k < 10; k++) {
		const uint8_t *e = raw + exefs + k * 16;
		if (!memcmp(e, ".code\0\0\0", 8)) {
			if (codesz)
				die("%s", "more than one .code in the ExeFS");
			codeoff = exefs + 0x200 + le32(e + 8);
			codesz = le32(e + 12);
		}
	}
	if (!codesz || codeoff < exefs || codeoff + codesz > rawlen)
		die("%s", "no valid .code in the ExeFS");

	if (raw[0x20D] & 1) {
		code = blz_decompress(raw + codeoff, codesz, &codelen);
	} else {
		code = malloc(codesz);
		if (!code)
			die("%s", "out of memory");
		memcpy(code, raw + codeoff, codesz);
		codelen = codesz;
	}
	fprintf(stderr, ".code: %zu bytes%s\n", codelen,
		(raw[0x20D] & 1) ? " (decompressed)" : "");

	/* --- code set info: text, rodata, data at 0x210/0x220/0x230 --- */
	{
		size_t fo = 0;
		for (int h = 0; h < 3; h++) {
			const uint8_t *ci = raw + 0x210 + h * 0x10;
			uint32_t addr = le32(ci), pages = le32(ci + 4), size = le32(ci + 8);
			if ((uint64_t)size > (uint64_t)pages * 0x1000 || fo + size > codelen)
				die("%s", "invalid or truncated .code segment info");
			if (size)
				segs[nseg++] = (struct seg){ addr, size, (uint32_t)fo };
			fo += (size_t)pages * 0x1000;
		}
	}

	/* --- literal pool search --- */
	for (size_t pool = 0; pool + 4 <= codelen; pool += 4) {
		if (le32(code + pool) != AR6014_MAIN_DST)
			continue;
		for (unsigned l = 0; l < sizeof(layouts) / sizeof(layouts[0]); l++) {
			const struct layout *L = &layouts[l];
			struct blob b[4];
			uint32_t ptr[4][2];
			unsigned maxoff = L->marker;
			int bad = 0, dup = 0;

			for (int i = 0; i < 4; i++)
				for (int j = 0; j < 2; j++)
					if (L->pair[i][j] > maxoff)
						maxoff = L->pair[i][j];
			if (L->db_dst > maxoff) maxoff = L->db_dst;
			if (L->stub_dst > maxoff) maxoff = L->stub_dst;
			if (pool + maxoff + 4 > codelen)
				continue;

			if (le32(code + pool + L->marker) != AR6014_POOL_MARKER ||
			    le32(code + pool + L->db_dst) != AR6014_DB_DST ||
			    le32(code + pool + L->stub_dst) != AR6014_STUB_DST)
				continue;
			for (int i = 0; i < 4; i++) {
				ptr[i][0] = le32(code + pool + L->pair[i][0]);
				ptr[i][1] = le32(code + pool + L->pair[i][1]);
				if (resolve(segs, nseg, ptr[i][0], ptr[i][1], &b[i].off))
					bad = 1;
				b[i].len = ptr[i][1] - ptr[i][0];
			}
			/* NWM stores the database immediately before the stub code */
			if (bad || ptr[3][1] != ptr[1][0])
				continue;
			/* blobs must not overlap */
			for (int i = 0; i < 4 && !bad; i++)
				for (int j = i + 1; j < 4; j++)
					if (b[i].off < b[j].off + b[j].len &&
					    b[j].off < b[i].off + b[i].len)
						bad = 1;
			if (bad)
				continue;
			/* the same blobs may be referenced by several pools */
			for (int c = 0; c < ncand && c < 8; c++)
				if (!memcmp(cand[c], b, sizeof(b)))
					dup = 1;
			if (dup)
				continue;
			if (ncand < 8)
				memcpy(cand[ncand], b, sizeof(b));
			memcpy(found, b, sizeof(b));
			found_layout = L->name;
			found_pool = pool;
			ncand++;
		}
	}
	if (ncand != 1) {
		fprintf(stderr, "%s: found %d distinct firmware layouts, refusing to guess\n",
			prog, ncand);
		return 1;
	}
	fprintf(stderr, "NWM %s literal pool at .code+0x%zx\n", found_layout, found_pool);
	for (int i = 0; i < 4; i++)
		fprintf(stderr, "  %-10s .code+0x%06zx size 0x%05zx\n", labels[i],
			found[i].off, found[i].len);

	/* --- container --- */
	{
		struct { uint32_t method, addr; const uint8_t *data; size_t len; } parts[6];
		uint8_t hi_val[4], hdr[16], desc[12];
		size_t total = 0;
		FILE *f;
		int np = 0;

		put32(hi_val, AR6014_DB_DST);
		parts[np++] = (typeof(parts[0])){ M_WRITE, AR6014_MAIN_DST, code + found[0].off, found[0].len };
		parts[np++] = (typeof(parts[0])){ M_WRITE, AR6014_STUB_DST, code + found[1].off, found[1].len };
		parts[np++] = (typeof(parts[0])){ M_EXEC,  AR6014_STUB_EXEC, NULL, 0 };
		parts[np++] = (typeof(parts[0])){ M_LZ,    AR6014_MAIN_DST, code + found[2].off, found[2].len };
		parts[np++] = (typeof(parts[0])){ M_WRITE, AR6014_DB_DST, code + found[3].off, found[3].len };
		parts[np++] = (typeof(parts[0])){ M_WRITE, AR6014_HI_BASE + 0x18, hi_val, 4 };

		f = fopen(argv[2], "wb");
		if (!f)
			die("cannot create %s", argv[2]);
		memcpy(hdr, "AR6014FW", 8);
		put32(hdr + 8, 1);
		put32(hdr + 12, np);
		fwrite(hdr, 1, 16, f);
		for (int i = 0; i < np; i++) {
			put32(desc, parts[i].method);
			put32(desc + 4, parts[i].addr);
			put32(desc + 8, parts[i].len);
			fwrite(desc, 1, 12, f);
		}
		for (int i = 0; i < np; i++) {
			if (parts[i].len && fwrite(parts[i].data, 1, parts[i].len, f) != parts[i].len)
				die("write error on %s", argv[2]);
			total += parts[i].len;
		}
		if (fclose(f))
			die("write error on %s", argv[2]);
		fprintf(stderr, "wrote %s: %zu bytes, %d parts\n", argv[2],
			16 + np * 12 + total, np);
	}
	free(code);
	free(raw);
	return 0;
}
