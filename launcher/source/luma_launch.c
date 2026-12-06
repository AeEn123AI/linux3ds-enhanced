/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Seamless Luma3DS firmlaunch helper (modeled on Igor-Domin/open_agb_firm).
 *
 * - Verifies running Luma3DS version, exact commit, release flag, and SD boot mode.
 * - Reads (NEVER writes) /luma/config.ini to verify enable_external_firm_and_modules=1.
 * - Atomically backs up any pre-existing foreign /luma/agb.firm to
 *   /luma/agb.firm.linux3ds-old, writes /linux/.agb_active marker with SHA-256,
 *   and installs the model-matched synthetic AGB_FIRM wrapper.
 * - Calls PMAPP_LaunchFIRMSetParams(0x00000202, 0x1000, params).
 * - Immediately rolls back if PM rejects the launch; Linux S05sd and launcher
 *   startup both clean up/restore /luma/agb.firm afterward.
 */
#include "luma_launch.h"
#include "boot_trace.h"
#include "crypto_util.h"
#include "sd_install.h"
#include "settings.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef __3DS__
#include <3ds.h>
#endif

#define LUMA_SYSINFO_TYPE         0x10000
#define LUMA_PARAM_VERSION        0
#define LUMA_PARAM_COMMIT         1
#define LUMA_PARAM_IS_RELEASE     0x200
#define LUMA_PARAM_IS_SD_MODE     0x203

#define WRAPPER_MARKER_S3         "L3DS-AGBW-V1-S3"
#define WRAPPER_ACTIVE_NAME       "agb.firm"
#define WRAPPER_BACKUP_NAME       "agb.firm.linux3ds-old"
#define WRAPPER_MARKER_FILE       ".agb_active"

static const struct {
	uint8_t major, minor, rev;
	uint32_t commit;
	const char *tag;
} k_supported_luma[] = {
	{ 13, 3, 3, UINT32_C(0x55D694FB), "v13.3.3" },
	{ 13, 4, 0, UINT32_C(0xB3282131), "v13.4"   },
	{ 13, 5, 0, UINT32_C(0xA50BF165), "v13.5"   },
};

bool l3ds_luma_check_release(uint32_t version, uint32_t commit,
			     bool is_release, bool is_sd_mode,
			     L3dsLumaStatus *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	out->queried = true;
	out->major = (uint8_t)(version >> 24);
	out->minor = (uint8_t)((version >> 16) & 0xFFu);
	out->revision = (uint8_t)((version >> 8) & 0xFFu);
	out->commit = commit;
	out->is_release = is_release;
	out->is_sd_mode = is_sd_mode;

	if (!is_sd_mode) {
		snprintf(out->reason, sizeof(out->reason),
			 "Luma must boot from SD card (CTRNAND Luma unsupported). "
			 "Use START+POWER -> linux3ds_enhanced.");
		return false;
	}

	for (size_t i = 0; i < sizeof(k_supported_luma) / sizeof(k_supported_luma[0]); i++) {
		if (is_release &&
		    out->major == k_supported_luma[i].major &&
		    out->minor == k_supported_luma[i].minor &&
		    out->revision == k_supported_luma[i].rev &&
		    out->commit == k_supported_luma[i].commit) {
			out->supported = true;
			out->matched_tag = k_supported_luma[i].tag;
			snprintf(out->reason, sizeof(out->reason),
				 "Verified Luma3DS %s (SD mode)", out->matched_tag);
			return true;
		}
	}

	snprintf(out->reason, sizeof(out->reason),
		 "Found Luma v%u.%u.%u (%08lX%s). Seamless boot requires official "
		 "Luma v13.3.3, v13.4, or v13.5. Use START+POWER -> linux3ds_enhanced.",
		 (unsigned)out->major, (unsigned)out->minor, (unsigned)out->revision,
		 (unsigned long)out->commit, is_release ? "" : " dev");
	return false;
}

static char *trim_ws(char *s)
{
	while (*s && isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = '\0';
	return s;
}

int l3ds_luma_check_ext_firm_config(const char *config_ini_path,
				    char *err, size_t err_cap)
{
	if (!config_ini_path || !*config_ini_path) {
		if (err) snprintf(err, err_cap, "Luma config path empty");
		return -1;
	}
	struct stat st;
	if (stat(config_ini_path, &st) != 0 || !S_ISREG(st.st_mode)) {
		if (err) snprintf(err, err_cap,
				  "Missing %s (is Luma3DS booting from SD?)",
				  config_ini_path);
		return -1;
	}
	FILE *f = fopen(config_ini_path, "rb");
	if (!f) {
		if (err) snprintf(err, err_cap, "Cannot read %s: %s",
				  config_ini_path, strerror(errno));
		return -1;
	}

	char line[512];
	bool in_boot = false;
	bool found = false;
	bool enabled = false;
	unsigned lineno = 0;

	while (fgets(line, sizeof(line), f)) {
		lineno++;
		size_t len = strlen(line);
		if (len == sizeof(line) - 1u && line[len - 1u] != '\n' && !feof(f)) {
			fclose(f);
			if (err) snprintf(err, err_cap,
					  "Luma config line %u too long", lineno);
			return -1;
		}
		char *p = line;
		if (lineno == 1 && len >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0)
			p += 3;
		p = trim_ws(p);
		if (*p == '\0' || *p == '#' || *p == ';')
			continue;
		if (*p == '[') {
			char *close = strchr(p + 1, ']');
			if (!close) {
				fclose(f);
				if (err) snprintf(err, err_cap,
						  "Malformed [section] on line %u", lineno);
				return -1;
			}
			*close = '\0';
			in_boot = (strcasecmp(trim_ws(p + 1), "boot") == 0);
			continue;
		}
		if (!in_boot)
			continue;
		char *eq = strchr(p, '=');
		if (!eq)
			continue;
		*eq = '\0';
		char *key = trim_ws(p);
		if (strcasecmp(key, "enable_external_firm_and_modules") != 0)
			continue;
		if (found) {
			fclose(f);
			if (err) snprintf(err, err_cap,
					  "Duplicate enable_external_firm_and_modules in Luma config");
			return -1;
		}
		found = true;
		char *val = eq + 1;
		for (char *c = val; *c; c++) {
			if (*c == '#' || *c == ';') {
				*c = '\0';
				break;
			}
		}
		val = trim_ws(val);
		if (strcmp(val, "1") == 0) {
			enabled = true;
		} else if (strcmp(val, "0") == 0) {
			enabled = false;
		} else {
			fclose(f);
			if (err) snprintf(err, err_cap,
					  "Invalid enable_external_firm_and_modules value");
			return -1;
		}
	}
	fclose(f);

	if (!found || !enabled) {
		if (err) snprintf(err, err_cap,
				  "Hold SELECT on power-on, enable 'loading external "
				  "FIRMs and modules', press START to save.");
		return -1;
	}
	return 0;
}

bool l3ds_luma_probe(const char *luma_config_path, L3dsLumaStatus *status)
{
	if (!status)
		return false;
	memset(status, 0, sizeof(*status));

#ifdef __3DS__
	s64 ver = 0, commit = 0, rel = 0, sd = 0;
	Result r1 = svcGetSystemInfo(&ver, LUMA_SYSINFO_TYPE, LUMA_PARAM_VERSION);
	Result r2 = svcGetSystemInfo(&commit, LUMA_SYSINFO_TYPE, LUMA_PARAM_COMMIT);
	Result r3 = svcGetSystemInfo(&rel, LUMA_SYSINFO_TYPE, LUMA_PARAM_IS_RELEASE);
	Result r4 = svcGetSystemInfo(&sd, LUMA_SYSINFO_TYPE, LUMA_PARAM_IS_SD_MODE);
	if (R_FAILED(r1) || R_FAILED(r2) || R_FAILED(r3) || R_FAILED(r4) ||
	    (ver == 0 && commit == 0)) {
		snprintf(status->reason, sizeof(status->reason),
			 "Luma3DS runtime not detected (emulator or stock FW). "
			 "On console, requires Luma v13.3.3, v13.4, or v13.5.");
		return false;
	}
	if (!l3ds_luma_check_release((uint32_t)ver, (uint32_t)commit,
				     rel == 1, sd == 1, status))
		return false;

	char cfg_err[192] = {0};
	if (l3ds_luma_check_ext_firm_config(luma_config_path,
					    cfg_err, sizeof(cfg_err)) == 0) {
		status->ext_firm_enabled = true;
		return true;
	}
	status->ext_firm_enabled = false;
	snprintf(status->reason, sizeof(status->reason), "%s", cfg_err);
	return false;
#else
	(void)luma_config_path;
	snprintf(status->reason, sizeof(status->reason), "Host build (no Luma runtime)");
	return false;
#endif
}

bool l3ds_wrapper_is_ours(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	/* Header + sec1 (0x800) + sec2 (0x200) + first 0x100 of sec3 (< 16 KiB) */
	uint8_t head[16384];
	size_t n = fread(head, 1, sizeof(head), f);
	fclose(f);
	if (n < 0x400 || memcmp(head, "FIRM", 4) != 0)
		return false;

	const char *needle = WRAPPER_MARKER_S3;
	size_t nlen = strlen(needle);
	for (size_t i = 0; i + nlen <= n; i++) {
		if (memcmp(head + i, needle, nlen) == 0)
			return true;
	}
	return false;
}

static bool file_exists_reg(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int parse_marker(const char *marker_path, char sha_out[65], bool *had_backup)
{
	sha_out[0] = '\0';
	*had_backup = false;
	FILE *f = fopen(marker_path, "rb");
	if (!f)
		return -1;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char *t = trim_ws(line);
		if (strncmp(t, "sha256=", 7) == 0)
			snprintf(sha_out, 65, "%s", t + 7);
		else if (strncmp(t, "backup=", 7) == 0)
			*had_backup = (atoi(t + 7) != 0);
	}
	fclose(f);
	return 0;
}

static int restore_or_remove(const char *active, const char *backup,
			     const char *marker, const char *expected_sha,
			     bool expect_backup, bool *did_action,
			     char *err, size_t err_cap)
{
	if (did_action) *did_action = false;
	bool active_exists = file_exists_reg(active);
	bool backup_exists = file_exists_reg(backup);

	if (active_exists) {
		bool owned = false;
		if (expected_sha && strlen(expected_sha) == 64) {
			char cur_sha[65];
			if (l3ds_sha256_file(active, cur_sha, NULL) == 0 &&
			    strcmp(cur_sha, expected_sha) == 0)
				owned = true;
		}
		if (!owned && l3ds_wrapper_is_ours(active))
			owned = true;

		if (!owned) {
			if (backup_exists) {
				if (err) snprintf(err, err_cap,
						  "Foreign /luma/agb.firm present alongside backup; refusing to overwrite");
				return -1;
			}
			/* Active agb.firm belongs to someone else; just remove stale marker */
			(void)remove(marker);
			return 0;
		}

		if (backup_exists) {
			char restore_err[128] = {0};
			if (l3ds_copy_file_verified(backup, active, NULL,
						    restore_err, sizeof(restore_err)) != 0) {
				if (err) snprintf(err, err_cap,
						  "Failed restoring backup: %s", restore_err);
				return -1;
			}
			(void)remove(backup);
			if (did_action) *did_action = true;
		} else {
			if (expect_backup) {
				if (err) snprintf(err, err_cap,
						  "Expected backup %s is missing", backup);
				return -1;
			}
			if (remove(active) != 0 && errno != ENOENT) {
				if (err) snprintf(err, err_cap,
						  "Failed removing temp agb.firm: %s",
						  strerror(errno));
				return -1;
			}
			if (did_action) *did_action = true;
		}
	} else if (backup_exists) {
		char restore_err[128] = {0};
		if (l3ds_copy_file_verified(backup, active, NULL,
					    restore_err, sizeof(restore_err)) != 0) {
			if (err) snprintf(err, err_cap,
					  "Failed restoring backup: %s", restore_err);
			return -1;
		}
		(void)remove(backup);
		if (did_action) *did_action = true;
	}

	if (file_exists_reg(marker)) {
		(void)remove(marker);
		if (did_action) *did_action = true;
	}
	return 0;
}

int l3ds_wrapper_recover(const char *luma_dir, const char *linux_dir,
			 bool *recovered, char *err, size_t err_cap)
{
	if (recovered) *recovered = false;
	char active[280], backup[280], marker[280], tmp[280];
	snprintf(active, sizeof(active), "%s/" WRAPPER_ACTIVE_NAME, luma_dir);
	snprintf(backup, sizeof(backup), "%s/" WRAPPER_BACKUP_NAME, luma_dir);
	snprintf(tmp, sizeof(tmp), "%s/" WRAPPER_ACTIVE_NAME ".tmp", luma_dir);
	snprintf(marker, sizeof(marker), "%s/" WRAPPER_MARKER_FILE, linux_dir);

	if (file_exists_reg(tmp))
		(void)remove(tmp);

	bool has_marker = file_exists_reg(marker);
	bool has_backup = file_exists_reg(backup);
	bool active_ours = file_exists_reg(active) && l3ds_wrapper_is_ours(active);

	if (!has_marker && !has_backup && !active_ours)
		return 0;

	char expected_sha[65] = {0};
	bool had_backup = false;
	if (has_marker)
		(void)parse_marker(marker, expected_sha, &had_backup);

	return restore_or_remove(active, backup, marker, expected_sha,
				 had_backup && has_backup, recovered, err, err_cap);
}

int l3ds_wrapper_install(const char *luma_dir, const char *linux_dir,
			 const char *wrapper_src_path,
			 L3dsWrapperTx *tx, char *err, size_t err_cap)
{
	if (!luma_dir || !linux_dir || !wrapper_src_path || !tx) {
		if (err) snprintf(err, err_cap, "invalid wrapper transaction args");
		return -1;
	}
	memset(tx, 0, sizeof(*tx));
	snprintf(tx->active_path, sizeof(tx->active_path),
		 "%s/" WRAPPER_ACTIVE_NAME, luma_dir);
	snprintf(tx->backup_path, sizeof(tx->backup_path),
		 "%s/" WRAPPER_BACKUP_NAME, luma_dir);
	snprintf(tx->marker_path, sizeof(tx->marker_path),
		 "%s/" WRAPPER_MARKER_FILE, linux_dir);

	if (!l3ds_wrapper_is_ours(wrapper_src_path)) {
		if (err) snprintf(err, err_cap,
				  "bundled AGB wrapper missing or invalid: %s",
				  wrapper_src_path);
		return -1;
	}

	/* Recover any leftover state before beginning a fresh transaction. */
	if (l3ds_wrapper_recover(luma_dir, linux_dir, NULL, err, err_cap) != 0)
		return -1;

	/* Ensure /luma and /linux exist on SD. */
	if (l3ds_mkdir_p(luma_dir) != 0 || l3ds_mkdir_p(linux_dir) != 0) {
		if (err) snprintf(err, err_cap, "cannot create /luma or /linux dir");
		return -1;
	}

	/* If a pre-existing foreign /luma/agb.firm exists, back it up and verify! */
	if (file_exists_reg(tx->active_path) && !l3ds_wrapper_is_ours(tx->active_path)) {
		if (file_exists_reg(tx->backup_path)) {
			if (err) snprintf(err, err_cap,
					  "backup %s already exists; refusing to overwrite",
					  tx->backup_path);
			return -1;
		}
		if (l3ds_copy_file_verified(tx->active_path, tx->backup_path, NULL,
					    err, err_cap) != 0)
			return -1;
		tx->backed_up_existing = true;
	}

	/* Compute source wrapper SHA-256 and write marker BEFORE installing wrapper,
	 * so even a sudden power loss mid-write can recover safely. */
	if (l3ds_sha256_file(wrapper_src_path, tx->wrapper_sha256, NULL) != 0) {
		if (tx->backed_up_existing)
			(void)remove(tx->backup_path);
		if (err) snprintf(err, err_cap, "cannot hash %s", wrapper_src_path);
		return -1;
	}

	char marker_body[160];
	int ml = snprintf(marker_body, sizeof(marker_body),
			  "sha256=%s\nbackup=%d\n",
			  tx->wrapper_sha256, tx->backed_up_existing ? 1 : 0);
	if (l3ds_write_file_atomic(tx->marker_path, marker_body, (size_t)ml,
				   err, err_cap) != 0) {
		if (tx->backed_up_existing)
			(void)remove(tx->backup_path);
		return -1;
	}

	char installed_sha[65];
	if (l3ds_copy_file_verified(wrapper_src_path, tx->active_path,
				    installed_sha, err, err_cap) != 0 ||
	    strcmp(installed_sha, tx->wrapper_sha256) != 0) {
		char rb_err[128] = {0};
		(void)restore_or_remove(tx->active_path, tx->backup_path,
					tx->marker_path, tx->wrapper_sha256,
					tx->backed_up_existing, NULL,
					rb_err, sizeof(rb_err));
		if (err && err[0] == '\0')
			snprintf(err, err_cap, "wrapper copy verification failed");
		return -1;
	}

	tx->installed = true;
	return 0;
}

int l3ds_wrapper_rollback(const L3dsWrapperTx *tx, char *err, size_t err_cap)
{
	if (!tx)
		return -1;
	return restore_or_remove(tx->active_path, tx->backup_path, tx->marker_path,
				 tx->wrapper_sha256, tx->backed_up_existing,
				 NULL, err, err_cap);
}

void l3ds_build_firmlaunch_params(uint8_t params[L3DS_PM_PARAM_BYTES],
				  uint32_t flags)
{
	memset(params, 0, L3DS_PM_PARAM_BYTES);
	uint8_t *req = params + L3DS_PM_REQUEST_OFFSET;
	memcpy(req, "L3DSBOOT", 8);
	req[8] = 1; /* version */
	req[12] = (uint8_t)(flags & 0xFFu);
	req[13] = (uint8_t)((flags >> 8) & 0xFFu);
	req[14] = (uint8_t)((flags >> 16) & 0xFFu);
	req[15] = (uint8_t)((flags >> 24) & 0xFFu);
}

bool l3ds_launch_linux_seamless(bool is_new3ds,
				const char *luma_dir,
				const char *linux_dir,
				const char *wrapper_romfs_path,
				char *err, size_t err_cap)
{
	(void)is_new3ds;
	char cfg_path[280];
	snprintf(cfg_path, sizeof(cfg_path), "%s/config.ini", luma_dir);

	L3dsLumaStatus st;
	if (!l3ds_luma_probe(cfg_path, &st)) {
		if (err) snprintf(err, err_cap, "%s", st.reason);
		return false;
	}

#ifdef __3DS__
	static uint8_t params[L3DS_PM_PARAM_BYTES] __attribute__((aligned(0x1000)));
	l3ds_build_firmlaunch_params(params, is_new3ds ? 1u : 0u);

	Result res = pmAppInit();
	if (R_FAILED(res)) {
		if (err) snprintf(err, err_cap,
				  "pm:app unavailable (0x%08lX). Install as CIA "
				  "or use START+POWER -> linux3ds_enhanced.",
				  (unsigned long)res);
		return false;
	}

	/* Block HOME & sleep during the transient /luma/agb.firm window. */
	aptSetHomeAllowed(false);
	aptSetSleepAllowed(false);

	/* Log any pre-existing /luma/agb.firm before backing it up / replacing it. */
	{
		char act[280];
		struct stat ast;
		snprintf(act, sizeof(act), "%s/" WRAPPER_ACTIVE_NAME, luma_dir);
		if (stat(act, &ast) == 0 && S_ISREG(ast.st_mode)) {
			l3ds_launcher_log(linux_dir,
					  "launch: existing agb.firm size=%lu ours=%d",
					  (unsigned long)ast.st_size,
					  l3ds_wrapper_is_ours(act) ? 1 : 0);
		}
	}

	L3dsWrapperTx tx;
	if (l3ds_wrapper_install(luma_dir, linux_dir, wrapper_romfs_path,
				 &tx, err, err_cap) != 0) {
		pmAppExit();
		aptSetSleepAllowed(true);
		aptSetHomeAllowed(true);
		return false;
	}

	/* Pre-allocate the multi-sector magic-guarded SD breadcrumb file so
	 * firm_linux_loader can record boot stages, ARM11 registers and (on
	 * this seamless boot) the kernel's early log without enabling FatFs
	 * write code (_FS_READONLY=1 stays on). The chainload slot of the
	 * previous file is carried over. */
	{
		struct stat wst;
		unsigned long wsz = (stat(tx.active_path, &wst) == 0) ? (unsigned long)wst.st_size : 0UL;
		char tpath[280];
		char first[200];
		snprintf(first, sizeof(first),
			 "stage=00_PRE_FIRMLAUNCH n3ds=%d luma=%s "
			 "agb_sz=%lu sha=%.16s bak=%d\n",
			 is_new3ds ? 1 : 0,
			 st.matched_tag ? st.matched_tag : "?",
			 wsz, tx.wrapper_sha256,
			 tx.backed_up_existing ? 1 : 0);
		snprintf(tpath, sizeof(tpath), "%s/boot_trace.txt", linux_dir);
		size_t img_len = (size_t)L3DS_TRACE_SECTORS * 512u;
		char *img = malloc(img_len);
		char *old = malloc(img_len);
		size_t old_len = 0;
		if (old) {
			FILE *of = fopen(tpath, "rb");
			if (of) {
				old_len = fread(old, 1, img_len, of);
				fclose(of);
			}
		}
		if (img && l3ds_boot_trace_image(img, img_len, first, old, old_len) == 0)
			(void)l3ds_write_file_atomic(tpath, img, img_len, NULL, 0);
		free(img);
		free(old);

		l3ds_launcher_log(linux_dir,
				  "launch: installed agb.firm size=%lu sha=%.16s backup=%d; "
				  "calling PMAPP_LaunchFIRMSetParams(0x%08X)",
				  wsz, tx.wrapper_sha256,
				  tx.backed_up_existing ? 1 : 0,
				  (unsigned)L3DS_AGB_FIRM_TID_LOW);
	}

	res = PMAPP_LaunchFIRMSetParams(L3DS_AGB_FIRM_TID_LOW,
					L3DS_PM_PARAM_BYTES, params);
	if (R_FAILED(res)) {
		char rb_err[128] = {0};
		int rb = l3ds_wrapper_rollback(&tx, rb_err, sizeof(rb_err));
		pmAppExit();
		aptSetSleepAllowed(true);
		aptSetHomeAllowed(true);
		if (err) {
			if (rb == 0)
				snprintf(err, err_cap,
					 "PMAPP_LaunchFIRMSetParams failed (0x%08lX). "
					 "/luma/agb.firm was cleanly restored.",
					 (unsigned long)res);
			else
				snprintf(err, err_cap,
					 "Firmlaunch failed (0x%08lX); rollback error: %s",
					 (unsigned long)res, rb_err);
		}
		return false;
	}

	/* Service APT so PM terminates this process promptly and performs firmlaunch. */
	while (aptMainLoop())
		svcSleepThread(10000000LL);
	pmAppExit();
	return true;
#else
	(void)linux_dir;
	(void)wrapper_romfs_path;
	if (err) snprintf(err, err_cap, "Firmlaunch only runs on 3DS hardware");
	return false;
#endif
}
