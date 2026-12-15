/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Linux 3DS Seamless Launcher (Horizon OS / libctru).
 *
 * Installs/updates /linux/ and fallback /luma/payloads/linux3ds_enhanced.firm from
 * romfs:/, extracts the console's own NWM WiFi firmware read-only, auto-imports
 * saved Horizon WiFi connection slots read-only, presents a touch + button
 * settings menu, and firmlaunches into Linux via Luma3DS's external AGB_FIRM
 * compatibility wrapper (zero START+POWER needed).
 *
 * NAND SAFETY: Strictly read-only on all NAND/CFG/AC/title archives. Writes
 * only to allowed paths on the SD card (sdmc:/linux/, /luma/payloads/,
 * temporary /luma/agb.firm with backup/restore, /gm9/scripts/).
 */
#include "clock_sync.h"
#include "crypto_util.h"
#include "dtb_patch.h"
#include "luma_launch.h"
#include "nwm_fw.h"
#include "sd_install.h"
#include "settings.h"
#include "ui.h"
#include "boot_trace.h"
#include "wifi_cfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __3DS__
#include <3ds.h>
#endif

static bool is_reg_file(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void load_base_bootargs(L3dsAppState *app)
{
	const char *dtb_name = app->is_new3ds ? "nintendo3ds_ktr.dtb" : "nintendo3ds_ctr.dtb";
	char path[160];
	snprintf(path, sizeof(path), "%s/linux/%s", app->romfs_root, dtb_name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(path, sizeof(path), "%s/%s", app->linux_dir, dtb_name);
		f = fopen(path, "rb");
	}
	if (!f)
		return;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz > 0 && sz < (512 << 10)) {
		uint8_t *buf = (uint8_t *)malloc((size_t)sz);
		if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
			(void)l3ds_dtb_get_bootargs(buf, (size_t)sz,
						    app->base_bootargs,
						    sizeof(app->base_bootargs));
		}
		free(buf);
	}
	fclose(f);
}

void l3ds_app_refresh_status(L3dsAppState *app)
{
	app->sd_files_ok = l3ds_sd_files_up_to_date(app->romfs_root, app->sd_root,
						    app->bundle_version,
						    sizeof(app->bundle_version));
	(void)l3ds_nwm_validate_file(app->nwm_path, &app->nwm);
	app->has_wpa_conf = is_reg_file(app->wpa_conf_path);

	char luma_cfg[128], agb_act[128], agb_bak[128];
	snprintf(luma_cfg, sizeof(luma_cfg), "%s/config.ini", app->luma_dir);
	snprintf(agb_act, sizeof(agb_act), "%s/agb.firm", app->luma_dir);
	snprintf(agb_bak, sizeof(agb_bak), "%s/agb.firm.linux3ds-old", app->luma_dir);
	(void)l3ds_luma_probe(luma_cfg, &app->luma);
	app->agb_has_backup = is_reg_file(agb_bak);
	app->agb_is_ours = is_reg_file(agb_act) && l3ds_wrapper_is_ours(agb_act);

	l3ds_read_last_boot(app->linux_dir, &app->last_boot);
	l3ds_read_ssh_info(app->linux_dir, &app->ssh);
	l3ds_alpine_probe_status(app->linux_dir, &app->alpine);
	if (l3ds_sd_stat_space(app->sd_root, &app->sd_free_bytes, &app->sd_total_bytes) != 0) {
		app->sd_free_bytes = 0;
		app->sd_total_bytes = 0;
	}
	load_base_bootargs(app);
}

int l3ds_app_apply_all(L3dsAppState *app, bool write_wpa, char *err, size_t err_cap)
{
	if (l3ds_mkdir_p(app->linux_dir) != 0) {
		if (err) snprintf(err, err_cap, "cannot create /linux on SD");
		return -1;
	}
	if (l3ds_settings_save_ini(&app->settings, app->ini_path) != 0) {
		if (err) snprintf(err, err_cap, "failed saving launcher.ini");
		return -1;
	}
	if (l3ds_settings_export_config_txt(&app->settings, &app->wifi,
					    app->config_txt_path) != 0) {
		if (err) snprintf(err, err_cap, "failed saving config.txt");
		return -1;
	}

	/* Refresh /linux/clock.txt with Horizon time + CFG User Time Offset (read-only). */
	{
		L3dsClockSnapshot clk;
		if (l3ds_clock_read_horizon(&clk))
			(void)l3ds_clock_write_sd(app->linux_dir, &clk);
	}

	if (write_wpa) {
		static char wpa_buf[4096];
		int n = l3ds_wifi_format_wpa_conf(&app->wifi,
						  app->settings.wifi_slot,
						  &app->settings.manual,
						  app->settings.country,
						  wpa_buf, sizeof(wpa_buf));
		if (n > 0) {
			int rc = l3ds_write_file_atomic(app->wpa_conf_path,
							wpa_buf, strlen(wpa_buf),
							err, err_cap);
			l3ds_memzero(wpa_buf, sizeof(wpa_buf));
			if (rc != 0)
				return -1;
		} else {
			l3ds_memzero(wpa_buf, sizeof(wpa_buf));
		}
	}

	/* Write per-SSID static IP / DNS / MTU / proxy profiles if we have CFG slots */
	if (app->wifi.valid_count > 0 &&
	    app->wifi.source != L3DS_WIFI_SRC_ACI_SSID_ONLY) {
		static char np_buf[2048];
		if (l3ds_wifi_format_net_profiles(&app->wifi,
						  app->settings.wifi_slot,
						  app->settings.apply_static_ip,
						  app->settings.apply_proxy,
						  np_buf, sizeof(np_buf)) == 0) {
			(void)l3ds_write_file_atomic(app->net_profiles_path,
						     np_buf, strlen(np_buf),
						     NULL, 0);
		}
		l3ds_memzero(np_buf, sizeof(np_buf));
	}

	/* Patch /chosen/bootargs on both DTBs from pristine romfs copies */
	static const char *const dtbs[2] = {
		"nintendo3ds_ctr.dtb", "nintendo3ds_ktr.dtb"
	};
	const char *font_arg = l3ds_font_bootarg(app->settings.console_font);
	for (int i = 0; i < 2; i++) {
		char src[160], dst[160];
		snprintf(src, sizeof(src), "%s/linux/%s", app->romfs_root, dtbs[i]);
		snprintf(dst, sizeof(dst), "%s/%s", app->linux_dir, dtbs[i]);
		if (is_reg_file(src)) {
			if (l3ds_dtb_patch_file(src, dst,
						app->settings.log_level,
						font_arg,
						app->settings.cmdline_extra,
						err, err_cap) != 0)
				return -1;
		}
	}
	return 0;
}

#ifdef __3DS__
static void detect_console_model(L3dsAppState *app)
{
	bool n3ds = false;
	if (R_SUCCEEDED(APT_CheckNew3DS(&n3ds)))
		app->is_new3ds = n3ds;

	u8 model = 0xFF;
	if (R_SUCCEEDED(cfguInit())) {
		(void)CFGU_GetSystemModel(&model);
		cfguExit();
	}
	switch (model) {
	case CFG_MODEL_3DS:    snprintf(app->model_name, sizeof(app->model_name), "O3DS"); break;
	case CFG_MODEL_3DSXL:  snprintf(app->model_name, sizeof(app->model_name), "O3DS XL"); break;
	case CFG_MODEL_N3DS:   snprintf(app->model_name, sizeof(app->model_name), "N3DS"); break;
	case CFG_MODEL_2DS:    snprintf(app->model_name, sizeof(app->model_name), "O2DS"); break;
	case CFG_MODEL_N3DSXL: snprintf(app->model_name, sizeof(app->model_name), "N3DS XL"); break;
	case CFG_MODEL_N2DSXL: snprintf(app->model_name, sizeof(app->model_name), "N2DS XL"); break;
	default:
		snprintf(app->model_name, sizeof(app->model_name), "%s",
			 app->is_new3ds ? "N3DS" : "O3DS");
		break;
	}
}

int main(void)
{
	gfxInit(GSP_BGR8_OES, GSP_BGR8_OES, false);
	Result romfs_res = romfsInit();

	static L3dsAppState app;
	memset(&app, 0, sizeof(app));
	snprintf(app.romfs_root, sizeof(app.romfs_root), "romfs:");
	snprintf(app.sd_root, sizeof(app.sd_root), "sdmc:");
	snprintf(app.linux_dir, sizeof(app.linux_dir), "sdmc:/linux");
	snprintf(app.luma_dir, sizeof(app.luma_dir), "sdmc:/luma");
	snprintf(app.ini_path, sizeof(app.ini_path), "sdmc:/linux/launcher.ini");
	snprintf(app.config_txt_path, sizeof(app.config_txt_path), "sdmc:/linux/config.txt");
	snprintf(app.wpa_conf_path, sizeof(app.wpa_conf_path), "sdmc:/linux/wpa_supplicant.conf");
	snprintf(app.net_profiles_path, sizeof(app.net_profiles_path), "sdmc:/linux/net_profiles.conf");
	snprintf(app.nwm_path, sizeof(app.nwm_path), "sdmc:/linux/nwm.app");

	detect_console_model(&app);

	/* 1. Immediately recover/restore any leftover temporary /luma/agb.firm */
	char rec_err[128] = {0};
	int rec_rc = l3ds_wrapper_recover(app.luma_dir, app.linux_dir,
					  &app.agb_recovered_on_start,
					  rec_err, sizeof(rec_err));
	if (rec_rc == 0 && app.agb_recovered_on_start) {
		l3ds_launcher_log(app.linux_dir, "startup: recovered/removed temp /luma/agb.firm");
	} else if (rec_rc != 0) {
		l3ds_launcher_log(app.linux_dir, "startup: agb.firm recovery failed: %s", rec_err);
	} else {
		struct stat ast;
		if (stat("sdmc:/luma/agb.firm", &ast) == 0 && S_ISREG(ast.st_mode)) {
			l3ds_launcher_log(app.linux_dir,
					  "startup: foreign /luma/agb.firm present (size=%lu, untouched)",
					  (unsigned long)ast.st_size);
		}
	}
	/* Decode the loader/kernel boot trace of the previous boot(s) into
	 * logs/boot_trace_last.txt (viewable under Tools -> View Logs). */
	{
		size_t cap = (size_t)L3DS_TRACE_SECTORS * 512u;
		char *img = malloc(cap);
		char *txt = malloc(L3DS_TRACE_TEXT_CAP);
		FILE *tf = fopen("sdmc:/linux/boot_trace.txt", "rb");
		if (tf && img && txt) {
			size_t n = fread(img, 1, cap, tf);
			char summary[160];
			int valid = l3ds_boot_trace_decode(img, n, txt, L3DS_TRACE_TEXT_CAP, summary, sizeof(summary));
			if (valid > 0) {
				char opath[300];
				snprintf(opath, sizeof(opath), "%s/logs/boot_trace_last.txt", app.linux_dir);
				(void)l3ds_write_file_atomic(opath, txt, strlen(txt), NULL, 0);
				char first[200] = {0};
				const char *nl = strchr(txt, '\n');
				if (nl) {
					const char *l2 = nl + 1;
					const char *e = strchr(l2, '\n');
					size_t fl = e ? (size_t)(e - l2) : strlen(l2);
					if (fl >= sizeof(first))
						fl = sizeof(first) - 1u;
					memcpy(first, l2, fl);
				}
				l3ds_launcher_log(app.linux_dir, "startup: prev boot_trace (%d sectors): %s",
						  valid, first);
				if (summary[0])
					l3ds_launcher_log(app.linux_dir, "startup: %s", summary);
			}
		}
		if (tf)
			fclose(tf);
		free(img);
		free(txt);
	}

	/* 2. Load saved settings (launcher.ini over config.txt) */
	l3ds_settings_load(&app.settings, app.ini_path, app.config_txt_path);

	/* Snapshot Horizon clock + read-only CFG User Time Offset to /linux/clock.txt
	 * so Linux corrects the raw MCU RTC offset at early boot (even offline). */
	{
		L3dsClockSnapshot clk;
		if (l3ds_clock_read_horizon(&clk)) {
			(void)l3ds_clock_write_sd(app.linux_dir, &clk);
			l3ds_launcher_log(app.linux_dir,
					  "clock: horizon_epoch=%lld rtc_offset_sec=%lld (valid=%d raw_ms=%lld)",
					  (long long)clk.horizon_epoch,
					  (long long)clk.offset_sec,
					  clk.offset_valid ? 1 : 0,
					  (long long)clk.offset_ms);
		}
	}

	/* 3. Refresh status & run automatic first-run / version-update setup */
	l3ds_app_refresh_status(&app);
	if (R_SUCCEEDED(romfs_res) &&
	    (!app.sd_files_ok || !app.settings.setup_completed)) {
		l3ds_ui_run_auto_setup(&app, false, false);
	} else {
		/* Always load read-only Horizon WiFi slots for UI display */
		(void)l3ds_wifi_read_console(&app.wifi, app.linux_dir);
		if (app.settings.country[0] == '\0') {
			char cc[4];
			if (l3ds_wifi_read_country(cc))
				snprintf(app.settings.country,
					 sizeof(app.settings.country), "%s", cc);
		}
		if (!app.has_wpa_conf && app.wifi.valid_count > 0 &&
		    app.wifi.source != L3DS_WIFI_SRC_ACI_SSID_ONLY) {
			(void)l3ds_app_apply_all(&app, true, NULL, 0);
			app.has_wpa_conf = is_reg_file(app.wpa_conf_path);
		}
	}

	if (app.agb_recovered_on_start) {
		snprintf(app.toast, sizeof(app.toast),
			 "Restored /luma/agb.firm from previous session.");
		app.toast_color = COL_EMERALD_LT;
		app.toast_until_ms = osGetTime() + 6000u;
	}

	/* 4. Interactive touch + button menu */
	l3ds_ui_run(&app);

	/* Refresh /linux/clock.txt on exit so HORIZON_EPOCH stays fresh for START+POWER boots. */
	{
		L3dsClockSnapshot clk;
		if (l3ds_clock_read_horizon(&clk))
			(void)l3ds_clock_write_sd(app.linux_dir, &clk);
	}

	/* 5. Wipe sensitive key material in RAM before exiting */
	l3ds_wifi_import_clear(&app.wifi);
	l3ds_wifi_manual_clear(&app.settings.manual);
	l3ds_memzero(app.settings.root_password, sizeof(app.settings.root_password));

	if (R_SUCCEEDED(romfs_res))
		romfsExit();
	gfxExit();
	return 0;
}
#endif
