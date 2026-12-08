/* Boot trace (/linux/boot_trace.txt) pre-allocation and decoding. */
#include "boot_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEC 512u
#define MAGIC_LEN 14u

static bool sector_ok(const char *img, size_t len, unsigned i)
{
	return (size_t)(i + 1u) * SEC <= len &&
	       memcmp(img + (size_t)i * SEC, L3DS_TRACE_MAGIC, MAGIC_LEN) == 0;
}

int l3ds_boot_trace_image(char *out, size_t out_len, const char *first_line,
			  const char *old_image, size_t old_len)
{
	if (!out || out_len < (size_t)L3DS_TRACE_SECTORS * SEC)
		return -1;
	for (unsigned i = 0; i < L3DS_TRACE_SECTORS; i++) {
		char *s = out + (size_t)i * SEC;
		memset(s, ' ', SEC);
		memcpy(s, L3DS_TRACE_MAGIC, MAGIC_LEN);
		const char *txt = NULL;
		char tmp[64];
		if (i == L3DS_TRACE_SLOT_LATEST && first_line) {
			txt = first_line;
		} else if (i == L3DS_TRACE_SLOT_CHAINLOAD && old_image &&
			   sector_ok(old_image, old_len, i)) {
			memcpy(s, old_image + (size_t)i * SEC, SEC);
			continue;
		} else {
			snprintf(tmp, sizeof(tmp), "slot=%u empty", i);
			txt = tmp;
		}
		size_t n = strlen(txt);
		if (n > SEC - MAGIC_LEN - 1u)
			n = SEC - MAGIC_LEN - 1u;
		memcpy(s + MAGIC_LEN, txt, n);
		s[SEC - 1u] = '\n';
	}
	return 0;
}

const char *l3ds_kstage_name(unsigned st)
{
	switch (st & 0xFFu) {
	case 0x00: return "kernel never started (no stage written)";
	case 0x10: return "zImage decompressor started";
	case 0x11: return "decompressor finished, jumping to kernel";
	case 0x20: return "kernel head.S (stext, MMU off)";
	case 0x28: return "paging_init / map_io";
	case 0x30: return "setup_arch done, ring console up";
	case 0x38: return "IRQ controller init";
	case 0x50: return "init_machine (devices being created)";
	case 0x60: return "userspace asked for the SD card (trace complete)";
	case 0x61: return "SD driver owns the card";
	case 0x70: return "late_initcall (almost at userspace)";
	case 0x80: return "userspace: /init started";
	case 0x81: return "userspace: S05sd asking for the SD card";
	case 0x82: return "userspace: SD block device present, mounting";
	case 0x83: return "userspace: SD mounted (ARM9 watcher released)";
	case 0x8E: return "userspace: SD block device never appeared";
	case 0x8F: return "userspace: SD mount failed, card given back to ARM9";
	default:
		if ((st & 0xFFu) > 0x81u && (st & 0xFFu) <= 0xEFu)
			return "userspace step";
		return "unknown stage";
	}
}

/* copy payload of a sector, trimming trailing blanks/newlines */
static size_t payload(const char *img, unsigned i, char *dst, size_t cap, bool trim)
{
	const char *p = img + (size_t)i * SEC + MAGIC_LEN;
	size_t n = SEC - MAGIC_LEN - 1u;
	if (trim)
		while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\n' || p[n - 1] == '\r'))
			n--;
	if (n >= cap)
		n = cap - 1u;
	memcpy(dst, p, n);
	dst[n] = '\0';
	return n;
}

static void appendf(char *out, size_t cap, size_t *pos, const char *fmt, const char *arg)
{
	if (*pos >= cap)
		return;
	int w = snprintf(out + *pos, cap - *pos, fmt, arg);
	if (w > 0)
		*pos += (size_t)w < cap - *pos ? (size_t)w : cap - *pos - 1u;
}

static unsigned parse_hex_field(const char *s, const char *key, bool *found)
{
	const char *p = strstr(s, key);
	*found = false;
	if (!p)
		return 0;
	*found = true;
	return (unsigned)strtoul(p + strlen(key), NULL, 16);
}

int l3ds_boot_trace_decode(const char *img, size_t len, char *out, size_t out_cap,
			   char *summary, size_t summary_cap)
{
	static const char *const names[4] = {
		"latest loader stage", "last SEAMLESS boot (HOME Menu)",
		"last CHAINLOAD boot (START)", "seamless kernel watcher"
	};
	char line[SEC];
	size_t pos = 0;
	int valid = 0;
	unsigned nsec = (unsigned)(len / SEC);

	if (!out || out_cap == 0)
		return -1;
	out[0] = '\0';
	if (summary && summary_cap)
		summary[0] = '\0';
	if (nsec > L3DS_TRACE_SECTORS)
		nsec = L3DS_TRACE_SECTORS;

	for (unsigned i = 0; i < nsec && i < L3DS_TRACE_SLOT_RING; i++) {
		if (!sector_ok(img, len, i))
			continue;
		valid++;
		payload(img, i, line, sizeof(line), true);
		appendf(out, out_cap, &pos, "[%s]\n", names[i]);
		appendf(out, out_cap, &pos, "%s\n", line);
		if (i == L3DS_TRACE_SLOT_WATCH && strncmp(line, "watch=", 6) == 0) {
			bool f;
			unsigned st = parse_hex_field(line, "kstage=", &f);
			appendf(out, out_cap, &pos, "  -> kernel reached: %s", l3ds_kstage_name(st));
			appendf(out, out_cap, &pos, "%s\n", (st & 0x80000000u) ? " (PANIC)" : "");
			unsigned w2 = parse_hex_field(line, "w2=", &f);
			if (f && w2) {
				/* W2_ST_* from firm_linux_loader linux_config.h */
				char w2s[96];
				snprintf(w2s, sizeof(w2s), "%s%s%s%s%s%s",
					 (w2 & 0x01u) ? " waiting" : "",
					 (w2 & 0x02u) ? " retook-SD" : "",
					 (w2 & 0x04u) ? " SD-reinit-FAILED" : "",
					 (w2 & 0x08u) ? " saw-panic" : "",
					 (w2 & 0x10u) ? " exited" : "",
					 (w2 & 0x20u) ? " kernel-gave-SD-back" : "");
				appendf(out, out_cap, &pos, "  -> ARM9 phase 2:%s\n", w2s);
			}
			if (summary && summary_cap)
				snprintf(summary, summary_cap, "seamless kernel stage 0x%02X: %s%s",
					 st & 0xFFu, l3ds_kstage_name(st),
					 (st & 0x80000000u) ? " (PANIC)" : "");
		}
	}
	if (summary && summary_cap && !summary[0] && sector_ok(img, len, L3DS_TRACE_SLOT_SEAMLESS)) {
		payload(img, L3DS_TRACE_SLOT_SEAMLESS, line, sizeof(line), true);
		if (strncmp(line, "slot=", 5) != 0) {
			char st[48] = {0};
			const char *p = strstr(line, "stage=");
			if (p)
				sscanf(p + 6, "%47s", st);
			snprintf(summary, summary_cap, "seamless loader stage %s (no kernel watcher data)",
				 st[0] ? st : "?");
		}
	}

	bool ring_hdr = false;
	for (unsigned i = L3DS_TRACE_SLOT_RING; i < nsec; i++) {
		if (!sector_ok(img, len, i))
			continue;
		valid++;
		payload(img, i, line, sizeof(line), false);
		if (strncmp(line, "slot=", 5) == 0)
			continue;
		if (!ring_hdr) {
			appendf(out, out_cap, &pos, "%s", "[kernel log ring, seamless boot]\n");
			ring_hdr = true;
		}
		appendf(out, out_cap, &pos, "%s", line);
	}
	if (ring_hdr) {
		/* trim trailing padding of the last ring sector */
		while (pos > 0 && (out[pos - 1] == ' ' || out[pos - 1] == '\n'))
			out[--pos] = '\0';
		appendf(out, out_cap, &pos, "%s", "\n");
	}
	return valid;
}
