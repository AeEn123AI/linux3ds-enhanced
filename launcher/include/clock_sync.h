/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_CLOCK_SYNC_H
#define L3DS_CLOCK_SYNC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Milliseconds between 1900-01-01 00:00:00 (Horizon osGetTime epoch) and
 * 1970-01-01 00:00:00 (Unix epoch): 70 years including 17 leap years. */
#define L3DS_EPOCH_1900_TO_1970_MS 2208988800000ULL

/* Minimum plausible Unix epoch (2000-01-01 00:00:00 UTC). */
#define L3DS_CLOCK_MIN_VALID_EPOCH 946684800LL

/* Maximum plausible absolute UserTimeOffset (+/- 100 years in ms). */
#define L3DS_CLOCK_MAX_ABS_OFFSET_MS 3155760000000LL

/* Read-only Horizon CFG Savegame block ID for User Time Offset (8 bytes,
 * little-endian signed int64_t milliseconds: displayed_time - raw_rtc). */
#define L3DS_CFG_BLK_USER_TIME_OFFSET 0x00030001u

typedef struct {
	bool valid;            /* true if horizon_epoch is >= 2000-01-01 */
	int64_t horizon_epoch; /* Unix seconds from Horizon osGetTime() */
	bool offset_valid;     /* true if CFG block 0x00030001 was read cleanly */
	int64_t offset_ms;     /* raw signed ms from CFG block 0x00030001 */
	int64_t offset_sec;    /* rounded seconds (displayed - raw MCU RTC) */
} L3dsClockSnapshot;

/* Convert Horizon osGetTime() milliseconds since 1900-01-01 to Unix seconds.
 * Returns -1 if os_time_ms precedes 1970-01-01. */
int64_t l3ds_clock_os_ms_to_unix_sec(uint64_t os_time_ms);

/* Decode a little-endian 8-byte signed integer (CFG block 0x00030001). */
int64_t l3ds_clock_decode_le64(const uint8_t raw[8]);

/* Convert raw signed UserTimeOffset milliseconds to rounded seconds.
 * Sets *valid_out to false if |offset_ms| exceeds +/-100 years. */
int64_t l3ds_clock_offset_ms_to_sec(int64_t offset_ms, bool *valid_out);

/* Read Horizon current time (osGetTime) and read-only User Time Offset
 * (CFGU_GetConfigInfoBlk2 block 0x00030001). Returns true if valid.
 * Strictly read-only on CFG/NAND. No-op (returns false) on host builds. */
bool l3ds_clock_read_horizon(L3dsClockSnapshot *out);

/* Format /linux/clock.txt contents into buf. Returns byte length, or -1 on error. */
int l3ds_clock_format_file(const L3dsClockSnapshot *snap, char *buf, size_t cap);

/* Atomically write <linux_dir>/clock.txt on SD. Returns 0 on success. */
int l3ds_clock_write_sd(const char *linux_dir, const L3dsClockSnapshot *snap);

#endif
