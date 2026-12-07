#pragma once
/*
 * /linux/boot_trace.txt: magic-guarded multi-sector breadcrumb file written
 * by firm_linux_loader (ARM9) during boot. Each 512-byte sector starts with
 * "L3DS-TRACE-V1:". Slots: 0 latest loader stage, 1 last seamless boot,
 * 2 last chainload boot, 3 seamless kernel watcher status, 4.. kernel
 * printk ring up to userspace (seamless boots only, 24 KiB).
 */
#include <stdbool.h>
#include <stddef.h>

#define L3DS_TRACE_MAGIC "L3DS-TRACE-V1:"
#define L3DS_TRACE_SECTORS 56
#define L3DS_TRACE_SLOT_LATEST 0
#define L3DS_TRACE_SLOT_SEAMLESS 1
#define L3DS_TRACE_SLOT_CHAINLOAD 2
#define L3DS_TRACE_SLOT_WATCH 3
#define L3DS_TRACE_SLOT_RING 4

/* Build the pre-allocated file image (L3DS_TRACE_SECTORS * 512 bytes). If
 * old_image/old_len is given (current file contents), the chainload slot is
 * carried over so its history survives a seamless launch. */
int l3ds_boot_trace_image(char *out, size_t out_len, const char *first_line,
			  const char *old_image, size_t old_len);

/* Size of the text buffer l3ds_boot_trace_decode needs for a full image. */
#define L3DS_TRACE_TEXT_CAP 40960

/* Decode a trace file image into readable text (NUL-terminated). Returns
 * the number of sectors with a valid magic. *summary gets a one-line
 * description of the last seamless boot (kernel stage reached). */
int l3ds_boot_trace_decode(const char *img, size_t len, char *out, size_t out_cap,
			   char *summary, size_t summary_cap);

/* Name for a kernel stage value (KSTAGE_* in firm_linux_loader). */
const char *l3ds_kstage_name(unsigned stage);
