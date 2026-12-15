/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Read-only Horizon OS clock & User Time Offset handoff for Linux.
 *
 * On Nintendo 3DS, Linux's 3dsmcu-rtc driver reads raw MCU hardware registers
 * (0x30..0x36). Horizon OS does not modify those raw registers when the user
 * changes the clock in System Settings (e.g. DST shifts); instead Horizon
 * stores a signed 64-bit millisecond offset (displayed - raw_rtc) in CFG
 * savegame block 0x00030001.
 *
 * We read osGetTime() and CFG block 0x00030001 strictly read-only and write
 * /linux/clock.txt on the SD card so Linux can adjust its system clock early
 * at boot without ever modifying the raw hardware RTC or NAND.
 */
#include "clock_sync.h"
#include "sd_install.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#endif

int64_t l3ds_clock_os_ms_to_unix_sec(uint64_t os_time_ms)
{
	if (os_time_ms < L3DS_EPOCH_1900_TO_1970_MS)
		return -1;
	return (int64_t)((os_time_ms - L3DS_EPOCH_1900_TO_1970_MS) / 1000ULL);
}

int64_t l3ds_clock_decode_le64(const uint8_t raw[8])
{
	uint64_t u = 0;
	for (int i = 0; i < 8; i++)
		u |= ((uint64_t)raw[i]) << (i * 8);
	return (int64_t)u;
}

int64_t l3ds_clock_offset_ms_to_sec(int64_t offset_ms, bool *valid_out)
{
	if (offset_ms < -L3DS_CLOCK_MAX_ABS_OFFSET_MS ||
	    offset_ms > L3DS_CLOCK_MAX_ABS_OFFSET_MS) {
		if (valid_out)
			*valid_out = false;
		return 0;
	}
	if (valid_out)
		*valid_out = true;
	if (offset_ms >= 0)
		return (offset_ms + 500LL) / 1000LL;
	return (offset_ms - 500LL) / 1000LL;
}

bool l3ds_clock_read_horizon(L3dsClockSnapshot *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));

#ifdef __3DS__
	uint64_t now_ms = osGetTime();
	int64_t ep = l3ds_clock_os_ms_to_unix_sec(now_ms);
	if (ep >= L3DS_CLOCK_MIN_VALID_EPOCH) {
		out->horizon_epoch = ep;
		out->valid = true;
	}

	if (R_SUCCEEDED(cfguInit())) {
		uint8_t raw[8] = {0};
		if (R_SUCCEEDED(CFGU_GetConfigInfoBlk2(sizeof(raw),
						       L3DS_CFG_BLK_USER_TIME_OFFSET,
						       raw))) {
			int64_t off_ms = l3ds_clock_decode_le64(raw);
			bool ok = false;
			int64_t off_sec = l3ds_clock_offset_ms_to_sec(off_ms, &ok);
			if (ok) {
				out->offset_ms = off_ms;
				out->offset_sec = off_sec;
				out->offset_valid = true;
			}
		}
		cfguExit();
	}
	return out->valid || out->offset_valid;
#else
	return false;
#endif
}

int l3ds_clock_format_file(const L3dsClockSnapshot *snap, char *buf, size_t cap)
{
	if (!snap || !buf || cap == 0)
		return -1;
	int n = snprintf(
		buf, cap,
		"# Written read-only by linux3ds-enhanced launcher from Horizon OS.\n"
		"# HORIZON_EPOCH: Horizon displayed clock (Unix sec) when launcher ran.\n"
		"# RTC_OFFSET_SEC: CFG block 0x00030001 (displayed - raw MCU RTC), in seconds.\n"
		"HORIZON_EPOCH=%" PRId64 "\n"
		"RTC_OFFSET_SEC=%" PRId64 "\n"
		"RTC_OFFSET_VALID=%d\n",
		snap->valid ? snap->horizon_epoch : (int64_t)0,
		snap->offset_valid ? snap->offset_sec : (int64_t)0,
		snap->offset_valid ? 1 : 0);
	if (n < 0 || (size_t)n >= cap)
		return -1;
	return n;
}

int l3ds_clock_write_sd(const char *linux_dir, const L3dsClockSnapshot *snap)
{
	if (!linux_dir || !*linux_dir || !snap)
		return -1;
	if (!snap->valid && !snap->offset_valid)
		return -1;
	char path[256];
	int pn = snprintf(path, sizeof(path), "%s/clock.txt", linux_dir);
	if (pn < 0 || (size_t)pn >= sizeof(path))
		return -1;
	char buf[384];
	int n = l3ds_clock_format_file(snap, buf, sizeof(buf));
	if (n < 0)
		return -1;
	return l3ds_write_file_atomic(path, buf, (size_t)n, NULL, 0);
}
