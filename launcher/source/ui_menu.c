/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui.h"
#include "tux_img.h"
#include "crypto_util.h"
#include "distro.h"
#include "dtb_patch.h"
#include "net_dl.h"
#include "sd_install.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __3DS__
#include <3ds.h>
#endif

#define VISIBLE_ROWS 5
#define ROW_X        10
#define ROW_Y0       75
#define ROW_W        294
#define ROW_H        26
#define ROW_STEP     28

static const L3dsRect k_btn_boot = { 10, 8, 240, 32 };
static const L3dsRect k_btn_exit = { 256, 8, 54, 32 };
static const L3dsRect k_tab_rects[L3DS_TAB_COUNT] = {
	{ 10,  46, 73, 22 },
	{ 86,  46, 73, 22 },
	{ 162, 46, 73, 22 },
	{ 238, 46, 72, 22 },
};
static const char *const k_tab_labels[L3DS_TAB_COUNT] = {
	"WiFi", "Boot", "SSH", "Tools"
};

#ifdef __3DS__
static const char *const k_countries[] = {
	"", "GB", "US", "DE", "FR", "ES", "IT", "NL", "SE", "CA", "AU", "JP"
};

static const char *const k_timezones[] = {
	"UTC",
	"GMT0BST,M3.5.0/1,M10.5.0",
	"CET-1CEST,M3.5.0,M10.5.0/3",
	"EST5EDT,M3.2.0,M11.1.0",
	"CST6CDT,M3.2.0,M11.1.0",
	"MST7MDT,M3.2.0,M11.1.0",
	"PST8PDT,M3.2.0,M11.1.0",
	"JST-9",
	"AEST-10AEDT,M10.1.0,M4.1.0/3",
};

static const uint8_t k_manual_secs[] = {
	L3DS_SEC_WPA2_AES,
	L3DS_SEC_WPA_AES,
	L3DS_SEC_WPA2_TKIP,
	L3DS_SEC_WPA_TKIP,
	L3DS_SEC_WEP_128,
	L3DS_SEC_WEP_64,
	L3DS_SEC_WEP_152,
	L3DS_SEC_OPEN,
};
#endif

static uint64_t now_ms(void)
{
#ifdef __3DS__
	return osGetTime();
#else
	return 0;
#endif
}

#ifdef __3DS__
static void set_toast(L3dsAppState *app, L3dsColor col, const char *msg)
{
	snprintf(app->toast, sizeof(app->toast), "%s", msg);
	app->toast_color = col;
	app->toast_until_ms = now_ms() + 4500u;
}

static bool file_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}
#endif

static int tab_item_count(L3dsMenuTab tab)
{
	switch (tab) {
	case L3DS_TAB_WIFI:  return 7;
	case L3DS_TAB_BOOT:  return 13;
	case L3DS_TAB_SSH:   return 6;
	case L3DS_TAB_TOOLS: return 8;
	default:             return 0;
	}
}

static void get_item_text(const L3dsAppState *app, L3dsMenuTab tab, int idx,
			  char *label, size_t lcap,
			  char *val, size_t vcap,
			  L3dsColor *val_col, bool *is_action)
{
	const L3dsSettings *s = &app->settings;
	*val_col = COL_SKY;
	*is_action = false;
	val[0] = '\0';

	if (tab == L3DS_TAB_WIFI) {
		switch (idx) {
		case 0:
			snprintf(label, lcap, "WiFi Slot");
			snprintf(val, vcap, "%s", l3ds_slot_sel_label(s->wifi_slot));
			break;
		case 1:
			snprintf(label, lcap, "Re-import 3DS WiFi");
			snprintf(val, vcap, "Run >");
			*val_col = COL_EMERALD_LT; *is_action = true;
			break;
		case 2:
			snprintf(label, lcap, "Manual SSID");
			snprintf(val, vcap, "%s", s->manual.ssid[0] ? s->manual.ssid : "(not set)");
			if (!s->manual.ssid[0]) *val_col = COL_TEXT_MUTED;
			break;
		case 3:
			snprintf(label, lcap, "Manual Password");
			snprintf(val, vcap, "%s", s->manual.passphrase[0] ? "********" : "(empty)");
			*val_col = s->manual.passphrase[0] ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		case 4:
			snprintf(label, lcap, "Manual Security");
			snprintf(val, vcap, "%s", l3ds_wifi_sec_name(s->manual.security));
			break;
		case 5:
			snprintf(label, lcap, "Country Code");
			snprintf(val, vcap, "%s", s->country[0] ? s->country : "Auto/World");
			break;
		case 6:
			snprintf(label, lcap, "Scan-Only Test");
			snprintf(val, vcap, "%s", s->scan_only ? "ON" : "OFF");
			*val_col = s->scan_only ? COL_AMBER : COL_TEXT_MUTED;
			break;
		}
	} else if (tab == L3DS_TAB_BOOT && idx == 0) {
		snprintf(label, lcap, "Linux Distro");
		if (s->distro == L3DS_DISTRO_ALPINE)
			snprintf(val, vcap, "Alpine Linux >");
		else
			snprintf(val, vcap, "Minimal (offl) >");
		*val_col = l3ds_distro_is_alpine(s->distro) ? COL_SKY : COL_EMERALD_LT;
		*is_action = true;
	} else if (tab == L3DS_TAB_BOOT && idx == 1) {
		snprintf(label, lcap, "Start Screen");
		snprintf(val, vcap, "%s", l3ds_ui_label(s->ui_mode));
		*val_col = s->ui_mode == L3DS_UI_CONSOLE ? COL_EMERALD_LT
			 : l3ds_ui_is_desktop(s->ui_mode) ? COL_AMBER : COL_SKY;
	} else if (tab == L3DS_TAB_BOOT) {
		switch (idx - 2) {
		case 0:
			snprintf(label, lcap, "Boot Mode");
			snprintf(val, vcap, "%s",
				 s->boot_mode == L3DS_BOOT_AUTO_WIFI ? "Auto WiFi test" : "Shell");
			*val_col = COL_EMERALD_LT;
			break;
		case 1:
			snprintf(label, lcap, "Shell Auto-WiFi");
			snprintf(val, vcap, "%s", s->shell_wifi ? "ON (bg)" : "OFF");
			*val_col = s->shell_wifi ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		case 2:
			snprintf(label, lcap, "Kernel Log Level");
			snprintf(val, vcap, "%d / 7", s->log_level);
			break;
		case 3:
			snprintf(label, lcap, "WiFi Debug Logs");
			{
				static const char *const dn[4] = { "0 Off", "1 Normal", "2 Verbose", "3 All" };
				snprintf(val, vcap, "%s", dn[s->wifi_debug & 3]);
			}
			break;
		case 4:
			snprintf(label, lcap, "Redact Other SSIDs");
			snprintf(val, vcap, "%s", s->redact_scan ? "ON" : "OFF");
			*val_col = s->redact_scan ? COL_EMERALD_LT : COL_AMBER;
			break;
		case 5:
			snprintf(label, lcap, "Extra Cmdline");
			snprintf(val, vcap, "%.60s", s->cmdline_extra[0] ? s->cmdline_extra : "(none)");
			if (!s->cmdline_extra[0]) *val_col = COL_TEXT_MUTED;
			break;
		case 6:
			snprintf(label, lcap, "Console Font");
			snprintf(val, vcap, "%s", l3ds_font_label(s->console_font));
			break;
		case 7:
			snprintf(label, lcap, "Bottom Screen");
			snprintf(val, vcap, "%s", l3ds_bottom_label(s->bottom_mode));
			break;
		case 8:
			snprintf(label, lcap, "LCD Brightness");
			if (s->brightness == 0)
				snprintf(val, vcap, "Keep Horizon");
			else
				snprintf(val, vcap, "Level %d / 5", s->brightness);
			break;
		case 9:
			snprintf(label, lcap, "Timezone");
			snprintf(val, vcap, "%s", l3ds_tz_display_label(s->timezone));
			*val_col = strcmp(s->timezone, "UTC") == 0 ? COL_EMERALD_LT : COL_SKY;
			break;
		case 10:
			snprintf(label, lcap, "NTP Time Sync");
			snprintf(val, vcap, "%s", s->ntp_enable ? "ON (WiFi)" : "OFF");
			*val_col = s->ntp_enable ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		}
	} else if (tab == L3DS_TAB_SSH) {
		switch (idx) {
		case 0:
			snprintf(label, lcap, "SSH Server (22)");
			snprintf(val, vcap, "%s", s->ssh_enable ? "ON" : "OFF");
			*val_col = s->ssh_enable ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		case 1:
			snprintf(label, lcap, "Set Root Password");
			snprintf(val, vcap, "%s", s->root_password[0] ? "********" : "Edit >");
			*val_col = s->root_password[0] ? COL_EMERALD_LT : COL_SKY;
			break;
		case 2:
			snprintf(label, lcap, "Clear Root Password");
			snprintf(val, vcap, "Clear");
			*val_col = s->root_password[0] ? COL_AMBER : COL_TEXT_MUTED;
			*is_action = true;
			break;
		case 3:
			snprintf(label, lcap, "Use 3DS Static IP");
			snprintf(val, vcap, "%s", s->apply_static_ip ? "ON" : "OFF");
			*val_col = s->apply_static_ip ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		case 4:
			snprintf(label, lcap, "Use 3DS Proxy");
			snprintf(val, vcap, "%s", s->apply_proxy ? "ON" : "OFF");
			*val_col = s->apply_proxy ? COL_EMERALD_LT : COL_TEXT_MUTED;
			break;
		case 5:
			snprintf(label, lcap, "SSH Key & IP Info");
			snprintf(val, vcap, "View >");
			*val_col = COL_SKY; *is_action = true;
			break;
		}
	} else if (tab == L3DS_TAB_TOOLS) {
		switch (idx) {
		case 0:
			snprintf(label, lcap, "Distro Picker");
			if (app->alpine.img_installed) {
				snprintf(val, vcap, "Alpine Ready >");
				*val_col = COL_EMERALD_LT;
			} else if (app->alpine.stage_ready) {
				snprintf(val, vcap, "Staged >");
				*val_col = COL_SKY;
			} else if (app->alpine.stage_partial) {
				snprintf(val, vcap, "Resume >");
				*val_col = COL_AMBER;
			} else {
				snprintf(val, vcap, "Pick / DL >");
				*val_col = COL_SKY;
			}
			*is_action = true;
			break;
		case 1:
			snprintf(label, lcap, "View Last Boot Log");
			snprintf(val, vcap, "%s", app->last_boot.found ? app->last_boot.dir_name : "none");
			*val_col = app->last_boot.found ? COL_SKY : COL_TEXT_MUTED;
			*is_action = true;
			break;
		case 2:
			snprintf(label, lcap, "Re-run Auto Setup");
			snprintf(val, vcap, "Run >");
			*val_col = COL_EMERALD_LT; *is_action = true;
			break;
		case 3:
			snprintf(label, lcap, "Dump NWM Firmware");
			snprintf(val, vcap, "%s", app->nwm.valid ? "OK (Re-dump)" : "Dump >");
			*val_col = app->nwm.valid ? COL_EMERALD_LT : COL_AMBER;
			*is_action = true;
			break;
		case 4:
			snprintf(label, lcap, "Restore agb.firm");
			snprintf(val, vcap, "%s",
				 (app->agb_has_backup || app->agb_is_ours) ? "Pending" : "Clean");
			*val_col = (app->agb_has_backup || app->agb_is_ours) ? COL_AMBER : COL_TEXT_MUTED;
			*is_action = true;
			break;
		case 5:
			snprintf(label, lcap, "Save Settings Now");
			snprintf(val, vcap, "Save >");
			*val_col = COL_SKY; *is_action = true;
			break;
		case 6:
			snprintf(label, lcap, "Reset to Defaults");
			snprintf(val, vcap, "Reset >");
			*val_col = COL_AMBER; *is_action = true;
			break;
		case 7:
			snprintf(label, lcap, "Uninstall from SD");
			snprintf(val, vcap, "Remove >");
			*val_col = COL_RED; *is_action = true;
			break;
		}
	}
}

static void draw_top_header(const L3dsAppState *app, L3dsSurface *top)
{
	ui_fill_rect(top, 0, 0, top->w, 30, COL_HEADER);
	ui_draw_hline(top, 0, 30, top->w, COL_EMERALD);

	/* Tux (launcher/assets/gen_tux.py) */
	ui_draw_image4(top, 13, 4, TUX_IMG_W, TUX_IMG_H, tux_img);

	ui_draw_text(top, 41, 6, L3DS_FONT_LG, COL_TEXT, "linux3ds");
	{
		int tx = 41 + ui_text_width(L3DS_FONT_LG, "linux3ds") + 4;
		ui_draw_text(top, tx, 9, L3DS_FONT_MD, COL_EMERALD_LT, "enhanced");
		tx += ui_text_width(L3DS_FONT_MD, "enhanced") + 8;
		ui_draw_text(top, tx, 11, L3DS_FONT_SM, COL_TEXT_MUTED, "v" L3DS_LAUNCHER_VERSION);
	}

	/* Right-aligned model + Luma status badges */
	char luma_lbl[28];
	L3dsColor lbg, lfg, lbdr;
	if (app->luma.supported && app->luma.ext_firm_enabled) {
		snprintf(luma_lbl, sizeof(luma_lbl), "Luma %s OK", app->luma.matched_tag);
		lbg = COL_EMERALD_BG; lfg = COL_EMERALD_LT; lbdr = COL_EMERALD;
	} else if (app->luma.supported) {
		snprintf(luma_lbl, sizeof(luma_lbl), "ExtFIRM OFF");
		lbg = COL_AMBER_BG; lfg = COL_AMBER; lbdr = COL_AMBER;
	} else if (app->luma.queried) {
		snprintf(luma_lbl, sizeof(luma_lbl), "Luma v%u.%u",
			 app->luma.major, app->luma.minor);
		lbg = COL_AMBER_BG; lfg = COL_AMBER; lbdr = COL_AMBER;
	} else {
		snprintf(luma_lbl, sizeof(luma_lbl), "No Luma");
		lbg = COL_CARD; lfg = COL_TEXT_MUTED; lbdr = COL_BORDER;
	}
	int lw = ui_text_width(L3DS_FONT_SM, luma_lbl) + 10;
	int lx = top->w - 10 - lw;
	ui_draw_badge(top, lx, 8, luma_lbl, lbg, lfg, lbdr);

	int mw = ui_text_width(L3DS_FONT_SM, app->model_name) + 10;
	ui_draw_badge(top, lx - mw - 6, 8, app->model_name,
		      COL_SKY_BG, COL_SKY, COL_SKY);
}

static void draw_top_status_pills(const L3dsAppState *app, L3dsSurface *top)
{
	/* Compact 4-pill system readiness bar at y=38..59 */
	int y = 38;
	int x = 10;
	const char *sd_t = app->sd_files_ok ? "SD: OK" : "SD: Setup";
	ui_draw_badge(top, x, y, sd_t,
		      app->sd_files_ok ? COL_EMERALD_BG : COL_AMBER_BG,
		      app->sd_files_ok ? COL_EMERALD_LT : COL_AMBER,
		      app->sd_files_ok ? COL_EMERALD : COL_AMBER);
	x += ui_text_width(L3DS_FONT_SM, sd_t) + 16;

	const char *fw_t = app->nwm.valid ? "NWM FW: OK" : "NWM FW: Missing";
	ui_draw_badge(top, x, y, fw_t,
		      app->nwm.valid ? COL_EMERALD_BG : COL_RED_BG,
		      app->nwm.valid ? COL_EMERALD_LT : COL_RED,
		      app->nwm.valid ? COL_EMERALD : COL_RED);
	x += ui_text_width(L3DS_FONT_SM, fw_t) + 16;

	char wf_t[24];
	if (app->settings.wifi_slot == L3DS_SLOT_SEL_MANUAL && app->settings.manual.ssid[0])
		snprintf(wf_t, sizeof(wf_t), "WiFi: Manual");
	else if (app->wifi.valid_count > 0)
		snprintf(wf_t, sizeof(wf_t), "WiFi: %d slot%s",
			 app->wifi.valid_count, app->wifi.valid_count == 1 ? "" : "s");
	else if (app->has_wpa_conf)
		snprintf(wf_t, sizeof(wf_t), "WiFi: conf");
	else
		snprintf(wf_t, sizeof(wf_t), "WiFi: none");
	bool wf_ok = (app->wifi.valid_count > 0 || app->has_wpa_conf ||
		      (app->settings.wifi_slot == L3DS_SLOT_SEL_MANUAL && app->settings.manual.ssid[0]));
	ui_draw_badge(top, x, y, wf_t,
		      wf_ok ? COL_EMERALD_BG : COL_AMBER_BG,
		      wf_ok ? COL_EMERALD_LT : COL_AMBER,
		      wf_ok ? COL_EMERALD : COL_AMBER);
	x += ui_text_width(L3DS_FONT_SM, wf_t) + 16;

	const char *nand_t = "NAND: LOCKED";
	ui_draw_badge(top, top->w - 10 - (ui_text_width(L3DS_FONT_SM, nand_t) + 10),
		      y, nand_t, COL_EMERALD_BG, COL_EMERALD_LT, COL_EMERALD);
}

static void draw_top_wifi_panel(const L3dsAppState *app, L3dsSurface *top)
{
	ui_fill_round_rect(top, 10, 60, 380, 152, 6, COL_CARD, COL_BORDER);
	ui_draw_wifi_icon(top, 26, 79, COL_SKY);
	ui_draw_text(top, 42, 68, L3DS_FONT_MD, COL_TEXT, "Saved 3DS WiFi Slots (read-only)");

	char src_lbl[32];
	if (app->wifi.source == L3DS_WIFI_SRC_CFG)
		snprintf(src_lbl, sizeof(src_lbl), "CFG NAND");
	else if (app->wifi.source == L3DS_WIFI_SRC_SD_TEST_CFG)
		snprintf(src_lbl, sizeof(src_lbl), "SD test CFG");
	else if (app->wifi.source == L3DS_WIFI_SRC_ACI_SSID_ONLY)
		snprintf(src_lbl, sizeof(src_lbl), "ac:i SSID only");
	else
		snprintf(src_lbl, sizeof(src_lbl), "Not loaded");
	ui_draw_text(top, 380 - ui_text_width(L3DS_FONT_SM, src_lbl), 70,
		     L3DS_FONT_SM, COL_TEXT_MUTED, src_lbl);
	ui_draw_hline(top, 20, 86, 360, COL_BORDER);

	for (int i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
		int ry = 92 + i * 32;
		const L3dsWifiSlot *sl = &app->wifi.slots[i];
		bool active = (app->settings.wifi_slot == L3DS_SLOT_SEL_ALL && sl->valid) ||
			      (app->settings.wifi_slot == (L3dsWifiSlotSelection)(i + 1));
		ui_fill_round_rect(top, 18, ry, 364, 27, 4,
				   active ? COL_CARD_ALT : COL_BG_TOP,
				   active ? COL_SKY : COL_BORDER);
		char num[16];
		snprintf(num, sizeof(num), "S%d", i + 1);
		ui_draw_text(top, 26, ry + 7, L3DS_FONT_MD,
			     sl->valid ? COL_EMERALD_LT : COL_TEXT_MUTED, num);
		if (sl->valid) {
			ui_draw_text_clip(top, 50, ry + 3, 178, L3DS_FONT_MD,
					  COL_TEXT, sl->ssid_display);
			char meta[64];
			snprintf(meta, sizeof(meta), "%s%s%s%s",
				 sl->use_dhcp ? "DHCP" : "Static IP",
				 sl->use_proxy ? " + Proxy" : "",
				 sl->from_wps ? " [WPS]" : "",
				 sl->ssid_only ? " (no key)" :
				 (sl->psk_verified ? " (PSK ok)" :
				  (sl->security == L3DS_SEC_OPEN ? "" : " (key set)")));
			ui_draw_text_clip(top, 50, ry + 15, 220, L3DS_FONT_SM,
					  COL_TEXT_MUTED, meta);
			const char *sn = sl->ssid_only ? "SSID" : l3ds_wifi_sec_name(sl->security);
			int sw = ui_text_width(L3DS_FONT_SM, sn) + 10;
			ui_draw_badge(top, 374 - sw, ry + 6, sn,
				      sl->security >= L3DS_SEC_WPA2_TKIP ? COL_EMERALD_BG : COL_AMBER_BG,
				      sl->security >= L3DS_SEC_WPA2_TKIP ? COL_EMERALD_LT : COL_AMBER,
				      COL_BORDER);
		} else {
			ui_draw_text(top, 50, ry + 8, L3DS_FONT_SM, COL_TEXT_MUTED, "(empty slot)");
		}
	}

	char foot[96];
	snprintf(foot, sizeof(foot), "Active: %s  |  Country: %s  |  Keys masked",
		 l3ds_slot_sel_label(app->settings.wifi_slot),
		 app->settings.country[0] ? app->settings.country : "World");
	ui_draw_text_clip(top, 20, 194, 360, L3DS_FONT_SM, COL_TEXT_SUB, foot);
}

static void draw_top_boot_panel(const L3dsAppState *app, L3dsSurface *top)
{
	const L3dsSettings *s = &app->settings;
	const L3dsDistroInfo *di = l3ds_distro_info(s->distro);
	ui_fill_round_rect(top, 10, 60, 380, 152, 6, COL_CARD, COL_BORDER);
	ui_draw_text(top, 22, 69, L3DS_FONT_MD, COL_TEXT, "Distro, Kernel & Display");
	ui_draw_hline(top, 20, 86, 360, COL_BORDER);

	char line[96];
	snprintf(line, sizeof(line), "Distro: %-22s  Mode: %s",
		 di->name,
		 s->boot_mode == L3DS_BOOT_AUTO_WIFI
			 ? "WiFi test"
			 : (s->shell_wifi ? "Shell+WiFi" : "Shell"));
	ui_draw_text_clip(top, 22, 94, 356, L3DS_FONT_SM,
			  l3ds_distro_is_alpine(s->distro) ? COL_SKY : COL_EMERALD_LT, line);

	snprintf(line, sizeof(line), "Start: %-9s Font: %-12.12s Bottom: %s",
		 s->ui_mode == L3DS_UI_BROWSER ? "Browser"
		 : s->ui_mode == L3DS_UI_XFCE ? "XFCE"
		 : s->ui_mode == L3DS_UI_ICEWM ? "IceWM" : "Console",
		 l3ds_font_label(s->console_font),
		 l3ds_bottom_label(s->bottom_mode));
	ui_draw_text(top, 22, 109, L3DS_FONT_SM, COL_TEXT_SUB, line);

	snprintf(line, sizeof(line), "Log: %d  WiFiDbg: %d  Bright: %-7s  Redact: %s",
		 s->log_level, s->wifi_debug,
		 s->brightness ? (char[]){'L','v','l',' ',(char)('0'+s->brightness),0} : "Horizon",
		 s->redact_scan ? "ON" : "OFF");
	ui_draw_text(top, 22, 124, L3DS_FONT_SM, COL_TEXT_SUB, line);

	ui_draw_text(top, 22, 143, L3DS_FONT_SM, COL_SKY,
		     "Effective /chosen/bootargs (patched in DTB before boot):");
	ui_fill_round_rect(top, 20, 157, 360, 44, 4, COL_BG_TOP, COL_BORDER);

	char composed[512];
	const char *base = app->base_bootargs[0]
				   ? app->base_bootargs
				   : "rdinit=/init loglevel=6 panic=0";
	if (l3ds_dtb_compose_bootargs(base, s->log_level,
				      l3ds_font_bootarg(s->console_font),
				      s->cmdline_extra,
				      composed, sizeof(composed)) != 0)
		snprintf(composed, sizeof(composed), "(cmdline too long)");
	ui_draw_text_wrapped(top, 26, 162, 348, 3, 12, L3DS_FONT_SM,
			     COL_EMERALD_LT, composed);
}

static void draw_top_ssh_panel(const L3dsAppState *app, L3dsSurface *top)
{
	const L3dsSettings *s = &app->settings;
	ui_fill_round_rect(top, 10, 60, 380, 152, 6, COL_CARD, COL_BORDER);
	ui_draw_text(top, 22, 69, L3DS_FONT_MD, COL_TEXT, "SSH Server & Network Profile");
	ui_draw_hline(top, 20, 86, 360, COL_BORDER);

	char line[120];
	snprintf(line, sizeof(line), "Dropbear SSH : %s (port 22)",
		 s->ssh_enable ? "ENABLED" : "DISABLED");
	ui_draw_text(top, 22, 94, L3DS_FONT_SM,
		     s->ssh_enable ? COL_EMERALD_LT : COL_TEXT_MUTED, line);

	if (app->last_boot.last_ip[0])
		snprintf(line, sizeof(line), "Last IP      : ssh root@%s", app->last_boot.last_ip);
	else
		snprintf(line, sizeof(line), "Last IP      : (none recorded yet)");
	ui_draw_text(top, 22, 109, L3DS_FONT_SM, COL_SKY, line);

	if (app->ssh.has_host_key)
		snprintf(line, sizeof(line), "Host key     : ed25519 sha256:%s...",
			 app->ssh.host_key_fp);
	else
		snprintf(line, sizeof(line), "Host key     : (generated on first Linux boot)");
	ui_draw_text(top, 22, 124, L3DS_FONT_SM, COL_TEXT_SUB, line);

	snprintf(line, sizeof(line), "Auth keys    : %d in /linux/authorized_keys",
		 app->ssh.authorized_key_count);
	ui_draw_text(top, 22, 139, L3DS_FONT_SM,
		     app->ssh.has_authorized_keys ? COL_EMERALD_LT : COL_TEXT_MUTED, line);

	snprintf(line, sizeof(line), "Root password: %s",
		 s->root_password[0] ? "SET (masked, stored in config.txt)" : "not set");
	ui_draw_text(top, 22, 154, L3DS_FONT_SM,
		     s->root_password[0] ? COL_EMERALD_LT : COL_AMBER, line);

	ui_draw_hline(top, 20, 171, 360, COL_BORDER);
	const L3dsWifiSlot *ps = l3ds_wifi_primary_slot(&app->wifi, s->wifi_slot);
	if (ps) {
		char ip[16], gw[16];
		l3ds_format_ipv4(ps->ip, ip);
		l3ds_format_ipv4(ps->gateway, gw);
		if (!ps->use_dhcp && s->apply_static_ip)
			snprintf(line, sizeof(line), "Slot %u IP: %s gw %s  MTU %u",
				 ps->slot_index + 1u, ip, gw, ps->mtu);
		else
			snprintf(line, sizeof(line), "Slot %u IP: DHCP  |  MTU %u",
				 ps->slot_index + 1u, ps->mtu);
		ui_draw_text(top, 22, 178, L3DS_FONT_SM, COL_TEXT_SUB, line);

		if (ps->use_proxy && s->apply_proxy)
			snprintf(line, sizeof(line), "Proxy: %s:%u%s",
				 ps->proxy_host, ps->proxy_port,
				 ps->proxy_auth ? " (auth masked)" : "");
		else
			snprintf(line, sizeof(line), "Proxy: none");
		ui_draw_text_clip(top, 22, 193, 356, L3DS_FONT_SM, COL_TEXT_MUTED, line);
	} else {
		ui_draw_text(top, 22, 182, L3DS_FONT_SM, COL_TEXT_MUTED,
			     "IP/Proxy: DHCP default (no Horizon slot selected)");
	}
}

static void draw_top_tools_panel(const L3dsAppState *app, L3dsSurface *top)
{
	ui_fill_round_rect(top, 10, 60, 380, 152, 6, COL_CARD, COL_BORDER);
	ui_draw_text(top, 22, 69, L3DS_FONT_MD, COL_TEXT, "System Status & Seamless Boot");
	ui_draw_hline(top, 20, 86, 360, COL_BORDER);

	char line[256];
	snprintf(line, sizeof(line), "SD bundle : %s (%s)",
		 app->sd_files_ok ? "Up to date" : "Needs install/update",
		 app->bundle_version[0] ? app->bundle_version : "dev");
	ui_draw_text_clip(top, 22, 94, 356, L3DS_FONT_SM,
			  app->sd_files_ok ? COL_EMERALD_LT : COL_AMBER, line);

	if (app->nwm.valid) {
		snprintf(line, sizeof(line), "NWM FW    : OK (%08lX, %s pool, %u KB)",
			 (unsigned long)(app->nwm.title_id & 0xFFFFFFFFu),
			 app->nwm.layout_name,
			 (unsigned)((app->nwm.container_size + 512u) / 1024u));
		ui_draw_text_clip(top, 22, 109, 356, L3DS_FONT_SM, COL_EMERALD_LT, line);
	} else {
		snprintf(line, sizeof(line), "NWM FW    : Missing (%s)",
			 app->nwm.error[0] ? app->nwm.error : "run Dump NWM or GM9");
		ui_draw_text_clip(top, 22, 109, 356, L3DS_FONT_SM, COL_RED, line);
	}

	snprintf(line, sizeof(line), "agb.firm  : %s",
		 app->agb_has_backup ? "Backup pending restore" :
		 (app->agb_is_ours ? "Temp wrapper present" :
		  (app->agb_recovered_on_start ? "Recovered cleanly on start" : "Clean (stock NAND)")));
	ui_draw_text_clip(top, 22, 124, 356, L3DS_FONT_SM, COL_TEXT_SUB, line);

	ui_draw_text_wrapped(top, 22, 140, 356, 2, 12, L3DS_FONT_SM,
			     (app->luma.supported && app->luma.ext_firm_enabled)
				     ? COL_EMERALD_LT
				     : COL_AMBER,
			     app->luma.reason);

	ui_draw_hline(top, 20, 168, 360, COL_BORDER);
	if (app->last_boot.found) {
		snprintf(line, sizeof(line),
			 "Last boot #%s: sdio=%s  fw=%s  wlan0=%s",
			 app->last_boot.dir_name,
			 app->last_boot.sdio[0] ? app->last_boot.sdio : "?",
			 app->last_boot.firmware[0] ? app->last_boot.firmware : "?",
			 app->last_boot.wlan0[0] ? app->last_boot.wlan0 : "?");
		ui_draw_text_clip(top, 22, 175, 356, L3DS_FONT_SM, COL_TEXT_SUB, line);
		snprintf(line, sizeof(line),
			 "  scan=%s  assoc=%s  ip=%s  http=%s",
			 app->last_boot.scan[0] ? app->last_boot.scan : "-",
			 app->last_boot.assoc[0] ? app->last_boot.assoc : "-",
			 app->last_boot.last_ip[0] ? app->last_boot.last_ip : "-",
			 app->last_boot.http[0] ? app->last_boot.http : "-");
		ui_draw_text_clip(top, 22, 190, 356, L3DS_FONT_SM, COL_SKY, line);
	} else {
		ui_draw_text(top, 22, 177, L3DS_FONT_SM, COL_TEXT_MUTED,
			     "No Linux boot logs yet (/linux/logs/).");
		ui_draw_text(top, 22, 191, L3DS_FONT_SM, COL_TEXT_MUTED,
			     "Use: hold START at power-on -> linux3ds_enhanced.");
	}
}

void l3ds_ui_render_main(const L3dsAppState *app, L3dsMenuTab tab,
			 int selected, int scroll,
			 L3dsSurface *top, L3dsSurface *bot)
{
	/* ---- TOP SCREEN ---- */
	ui_fill_gradient_v(top, COL_BG_TOP, COL_BG_BOT);
	draw_top_header(app, top);
	draw_top_status_pills(app, top);

	switch (tab) {
	case L3DS_TAB_WIFI:  draw_top_wifi_panel(app, top); break;
	case L3DS_TAB_BOOT:  draw_top_boot_panel(app, top); break;
	case L3DS_TAB_SSH:   draw_top_ssh_panel(app, top); break;
	default:             draw_top_tools_panel(app, top); break;
	}

	/* Top footer bar (toast or controls hint) */
	ui_fill_rect(top, 0, 219, top->w, 21, COL_HEADER);
	ui_draw_hline(top, 0, 218, top->w, COL_BORDER);
	if (app->toast[0] && (app->toast_until_ms == 0 || now_ms() < app->toast_until_ms)) {
		ui_draw_text_clip(top, 12, 224, 376, L3DS_FONT_SM,
				  app->toast_color, app->toast);
	} else {
		ui_draw_text(top, 12, 224, L3DS_FONT_SM, COL_TEXT_MUTED,
			     "[START] Boot Linux   [L/R] Switch Tab   [A] Edit   [B] Exit");
	}

	/* ---- BOTTOM SCREEN (touch + buttons) ---- */
	ui_fill_gradient_v(bot, COL_BG_TOP, COL_BG_BOT);

	/* Primary BOOT LINUX button + EXIT button */
	bool ready_seamless = app->luma.supported && app->luma.ext_firm_enabled;
#if L3DS_SEAMLESS_WORKING
	ui_fill_round_rect(bot, k_btn_boot.x, k_btn_boot.y, k_btn_boot.w, k_btn_boot.h,
			   7,
			   ready_seamless ? COL_EMERALD : COL_EMERALD_DK,
			   COL_EMERALD_LT);
	const char *boot_txt = ready_seamless ? ">_  BOOT LINUX" : ">_  BOOT LINUX (check)";
	int btw = ui_text_width(L3DS_FONT_LG, boot_txt);
	ui_draw_text(bot, k_btn_boot.x + (k_btn_boot.w - btw) / 2,
		     k_btn_boot.y + 7, L3DS_FONT_LG, COL_TEXT, boot_txt);
#else
	/* Seamless boot is not confirmed working on hardware yet: say so on
	 * the button itself (two lines to fit 240 px). */
	ui_fill_round_rect(bot, k_btn_boot.x, k_btn_boot.y, k_btn_boot.w, k_btn_boot.h,
			   7, COL_EMERALD_DK, COL_AMBER);
	const char *boot_txt = ready_seamless ? ">_  BOOT LINUX" : ">_  BOOT LINUX (check)";
	const char *warn_txt = "(not working, use START+POWER)";
	int btw = ui_text_width(L3DS_FONT_MD, boot_txt);
	int wtw = ui_text_width(L3DS_FONT_SM, warn_txt);
	ui_draw_text(bot, k_btn_boot.x + (k_btn_boot.w - btw) / 2,
		     k_btn_boot.y + 3, L3DS_FONT_MD, COL_TEXT, boot_txt);
	ui_draw_text(bot, k_btn_boot.x + (k_btn_boot.w - wtw) / 2,
		     k_btn_boot.y + 18, L3DS_FONT_SM, COL_AMBER, warn_txt);
#endif

	ui_fill_round_rect(bot, k_btn_exit.x, k_btn_exit.y, k_btn_exit.w, k_btn_exit.h,
			   7, COL_CARD, COL_BORDER);
	int etw = ui_text_width(L3DS_FONT_MD, "EXIT");
	ui_draw_text(bot, k_btn_exit.x + (k_btn_exit.w - etw) / 2,
		     k_btn_exit.y + 10, L3DS_FONT_MD, COL_TEXT_SUB, "EXIT");

	/* Tab bar */
	for (int t = 0; t < L3DS_TAB_COUNT; t++) {
		L3dsRect r = k_tab_rects[t];
		bool act = ((int)tab == t);
		ui_fill_round_rect(bot, r.x, r.y, r.w, r.h, 5,
				   act ? COL_SKY_BG : COL_CARD,
				   act ? COL_SKY : COL_BORDER);
		int tw = ui_text_width(L3DS_FONT_MD, k_tab_labels[t]);
		ui_draw_text(bot, r.x + (r.w - tw) / 2, r.y + 5,
			     L3DS_FONT_MD, act ? COL_TEXT : COL_TEXT_MUTED,
			     k_tab_labels[t]);
	}

	/* Scrollable menu rows */
	int total = tab_item_count(tab);
	for (int v = 0; v < VISIBLE_ROWS; v++) {
		int idx = scroll + v;
		if (idx >= total)
			break;
		int ry = ROW_Y0 + v * ROW_STEP;
		bool sel = (idx == selected);

		ui_fill_round_rect(bot, ROW_X, ry, ROW_W, ROW_H, 5,
				   sel ? COL_ROW_SEL : COL_CARD,
				   sel ? COL_ROW_SEL_BDR : COL_BORDER);
		if (sel)
			ui_fill_rect(bot, ROW_X + 1, ry + 4, 3, ROW_H - 8, COL_SKY);

		char label[48], val[64];
		L3dsColor vcol = COL_SKY;
		bool is_act = false;
		get_item_text(app, tab, idx, label, sizeof(label),
			      val, sizeof(val), &vcol, &is_act);

		ui_draw_text_clip(bot, ROW_X + 10, ry + 7, 152,
				  L3DS_FONT_MD, sel ? COL_TEXT : COL_TEXT_SUB, label);

		int vw = ui_text_width(L3DS_FONT_SM, val);
		if (vw > 122) vw = 122;
		ui_draw_text_clip(bot, ROW_X + ROW_W - 10 - vw, ry + 8, 122,
				  L3DS_FONT_SM, vcol, val);
	}

	/* Vertical scrollbar if more rows than visible */
	if (total > VISIBLE_ROWS) {
		int sx = 309, sy = ROW_Y0, sh = VISIBLE_ROWS * ROW_STEP - 2;
		ui_fill_round_rect(bot, sx, sy, 5, sh, 2, COL_CARD, COL_BORDER);
		int th = (sh * VISIBLE_ROWS) / total;
		if (th < 18) th = 18;
		int max_sc = total - VISIBLE_ROWS;
		int ty = sy + ((sh - th) * scroll) / (max_sc > 0 ? max_sc : 1);
		ui_fill_round_rect(bot, sx, ty, 5, th, 2, COL_SKY, COL_SKY);
	}

	/* Bottom footer hint */
	ui_fill_rect(bot, 0, 219, bot->w, 21, COL_HEADER);
	ui_draw_hline(bot, 0, 218, bot->w, COL_BORDER);
	char bh[64];
	snprintf(bh, sizeof(bh), "Tap row or D-Pad+A  |  %d/%d  |  L/R: tab",
		 selected + 1, total);
	ui_draw_text(bot, 10, 224, L3DS_FONT_SM, COL_TEXT_MUTED, bh);
}

static void fmt_bytes_mb(uint64_t bytes, char *out, size_t cap)
{
	if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
		unsigned tenths = (unsigned)((bytes * 10ULL) / (1024ULL * 1024ULL * 1024ULL));
		snprintf(out, cap, "%u.%u GB", tenths / 10u, tenths % 10u);
	} else {
		unsigned mb = (unsigned)(bytes / (1024ULL * 1024ULL));
		snprintf(out, cap, "%u MB", mb);
	}
}

void l3ds_ui_render_distro_picker(const L3dsAppState *app, int selected,
				  bool first_run,
				  L3dsSurface *top, L3dsSurface *bot)
{
	if (selected < 0 || selected >= L3DS_DISTRO_COUNT)
		selected = 0;
	const L3dsDistroInfo *di = l3ds_distro_info((L3dsDistroId)selected);
	bool alpine_sel = l3ds_distro_is_alpine(di->id);

	/* ---- TOP SCREEN: Detailed requirements card ---- */
	ui_fill_gradient_v(top, COL_BG_TOP, COL_BG_BOT);
	draw_top_header(app, top);

	ui_fill_round_rect(top, 10, 38, 380, 174, 6, COL_CARD,
			   alpine_sel ? COL_SKY : COL_EMERALD);
	ui_draw_text_clip(top, 22, 46, 260, L3DS_FONT_LG,
			  alpine_sel ? COL_SKY : COL_EMERALD_LT, di->name);

	const char *badge = alpine_sel ? "HTTPS + ext4" : "Offline Default";
	int bw = ui_text_width(L3DS_FONT_SM, badge) + 10;
	ui_draw_badge(top, 380 - bw, 48, badge,
		      alpine_sel ? COL_SKY_BG : COL_EMERALD_BG,
		      alpine_sel ? COL_SKY : COL_EMERALD_LT,
		      alpine_sel ? COL_SKY : COL_EMERALD);

	ui_draw_text_clip(top, 22, 66, 356, L3DS_FONT_SM, COL_TEXT_SUB, di->tagline);
	ui_draw_hline(top, 20, 81, 360, COL_BORDER);

	char line[128], free_str[24];
	fmt_bytes_mb(app->sd_free_bytes, free_str, sizeof(free_str));

	snprintf(line, sizeof(line), "Download size : %s", di->dl_req_label);
	ui_draw_text_clip(top, 22, 88, 356, L3DS_FONT_SM, COL_TEXT, line);

	uint64_t need_b = 0;
	bool space_ok = !alpine_sel ||
		l3ds_distro_calc_space(app->sd_free_bytes, di->img_mb,
				       (uint64_t)di->est_dl_mb * 1024ULL * 1024ULL,
				       app->alpine.img_installed ? app->alpine.img_bytes : 0ULL,
				       &need_b);
	snprintf(line, sizeof(line), "SD space      : %s  (SD free: %s)",
		 di->sd_req_label, app->sd_free_bytes ? free_str : "?");
	ui_draw_text_clip(top, 22, 104, 356, L3DS_FONT_SM,
			  (app->sd_free_bytes && !space_ok) ? COL_RED : COL_TEXT_SUB, line);

	snprintf(line, sizeof(line), "RAM required  : %s", di->ram_req);
	ui_draw_text_clip(top, 22, 120, 356, L3DS_FONT_SM, COL_TEXT_SUB, line);

	snprintf(line, sizeof(line), "3DS support   : %s", di->hw_support);
	ui_draw_text_clip(top, 22, 136, 356, L3DS_FONT_SM, COL_EMERALD_LT, line);

	ui_draw_hline(top, 20, 154, 360, COL_BORDER);
	if (alpine_sel) {
		ui_draw_text_clip(top, 22, 161, 356, L3DS_FONT_SM, COL_EMERALD_LT,
				  "Verify: TLS (bundled CA) + SHA-256 + Alpine RSA sigs");
		const char *st_txt = "Status: Not downloaded yet (loop-mounted ext4, no repartition)";
		L3dsColor st_col = COL_TEXT_MUTED;
		if (app->alpine.stage_ready) {
			st_txt = "Status: Staged on SD (builds ext4 image on next Linux boot)";
			st_col = COL_SKY;
		} else if (app->alpine.img_installed) {
			st_txt = "Status: /linux/alpine/rootfs.img installed on SD";
			st_col = COL_EMERALD_LT;
		} else if (app->alpine.stage_partial) {
			st_txt = "Status: Partial download found (A resumes, X clean retry)";
			st_col = COL_AMBER;
		}
		ui_draw_text_clip(top, 22, 177, 356, L3DS_FONT_SM, st_col, st_txt);
		ui_draw_text_clip(top, 22, 193, 356, L3DS_FONT_SM, COL_TEXT_MUTED,
				  "Boots to shell; run 'l3ds-desktop xfce|icewm' for GUI");
	} else {
		ui_draw_text_clip(top, 22, 161, 356, L3DS_FONT_SM, COL_EMERALD_LT,
				  "Works completely offline (bundled inside this CIA).");
		ui_draw_text_clip(top, 22, 177, 356, L3DS_FONT_SM, COL_TEXT_SUB,
				  "Fast boot from initramfs + read-only squashfs desktop.");
		ui_draw_text_clip(top, 22, 193, 356, L3DS_FONT_SM, COL_TEXT_MUTED,
				  "You can download Alpine later anytime from Boot/Tools.");
	}

	ui_fill_rect(top, 0, 219, top->w, 21, COL_HEADER);
	ui_draw_hline(top, 0, 218, top->w, COL_BORDER);
	ui_draw_text_clip(top, 12, 224, 376, L3DS_FONT_SM, COL_TEXT_MUTED,
			  first_run
				  ? "First-Run Distro Picker  |  [A] Choose  [B] Keep Minimal (Offline)"
				  : "Distro Picker  |  [A] Select/Download  [X] Retry/Remove  [B] Back");

	/* ---- BOTTOM SCREEN: Option cards + action buttons ---- */
	ui_fill_gradient_v(bot, COL_BG_TOP, COL_BG_BOT);
	ui_draw_text(bot, 12, 8, L3DS_FONT_MD, COL_TEXT,
		     first_run ? "Choose Linux Distro (First Run)" : "Choose Linux Distro");

	for (int i = 0; i < L3DS_DISTRO_COUNT; i++) {
		const L3dsDistroInfo *opt = l3ds_distro_info((L3dsDistroId)i);
		int ry = 34 + i * 58;
		bool sel = (i == selected);
		bool active = ((int)app->settings.distro == i);

		ui_fill_round_rect(bot, 10, ry, 300, 50, 5,
				   sel ? COL_ROW_SEL : COL_CARD,
				   sel ? COL_ROW_SEL_BDR : COL_BORDER);
		if (sel)
			ui_fill_rect(bot, 11, ry + 6, 3, 38, COL_SKY);

		ui_draw_text_clip(bot, 20, ry + 6, 182, L3DS_FONT_MD,
				  sel ? COL_TEXT : COL_TEXT_SUB, opt->name);
		ui_draw_text_clip(bot, 20, ry + 22, 282, L3DS_FONT_SM,
				  COL_TEXT_SUB,
				  opt->needs_network ? "Shell + apk + OpenRC (optional GUI via l3ds-desktop)"
						     : "Built-in offline initramfs + squashfs desktop");
		char meta[64];
		snprintf(meta, sizeof(meta), "%s  |  %s", opt->hw_support, opt->sd_req_label);
		ui_draw_text_clip(bot, 20, ry + 35, 282, L3DS_FONT_SM,
				  COL_TEXT_MUTED, meta);

		const char *rb = active ? "ACTIVE" : opt->dl_req_label;
		L3dsColor rfg = active ? COL_EMERALD_LT
				       : (opt->needs_network ? COL_SKY : COL_EMERALD_LT);
		int rw = ui_text_width(L3DS_FONT_SM, rb);
		if (rw > 94) rw = 94;
		ui_draw_text_clip(bot, 302 - rw, ry + 8, 94, L3DS_FONT_SM, rfg, rb);
	}
	ui_draw_text_clip(bot, 14, 155, 294, L3DS_FONT_SM, COL_TEXT_MUTED,
			  "Tip: install IceWM or XFCE inside Alpine via WiFi.");

	/* Action buttons along bottom */
	L3dsRect btn_ok = { 10, 178, 152, 34 };
	L3dsRect btn_aux = { 168, 178, 74, 34 };
	L3dsRect btn_back = { 248, 178, 62, 34 };

	const char *ok_lbl = "Use Minimal (A)";
	if (alpine_sel) {
		if (app->alpine.stage_partial)
			ok_lbl = "Resume DL (A)";
		else if (app->alpine.img_installed)
			ok_lbl = "Use/Re-DL (A)";
		else
			ok_lbl = "Download (A)";
	}
	ui_fill_round_rect(bot, btn_ok.x, btn_ok.y, btn_ok.w, btn_ok.h, 6,
			   alpine_sel ? COL_SKY_BG : COL_EMERALD_BG,
			   alpine_sel ? COL_SKY : COL_EMERALD_LT);
	int ow = ui_text_width(L3DS_FONT_MD, ok_lbl);
	ui_draw_text(bot, btn_ok.x + (btn_ok.w - ow) / 2, btn_ok.y + 10,
		     L3DS_FONT_MD, COL_TEXT, ok_lbl);

	bool show_aux = alpine_sel &&
			(app->alpine.stage_partial || app->alpine.stage_ready || app->alpine.img_installed);
	if (show_aux) {
		const char *aux_lbl = app->alpine.img_installed ? "Remove X" : "Retry X";
		ui_fill_round_rect(bot, btn_aux.x, btn_aux.y, btn_aux.w, btn_aux.h, 6,
				   app->alpine.img_installed ? COL_RED_BG : COL_AMBER_BG,
				   app->alpine.img_installed ? COL_RED : COL_AMBER);
		int aw = ui_text_width(L3DS_FONT_SM, aux_lbl);
		ui_draw_text(bot, btn_aux.x + (btn_aux.w - aw) / 2, btn_aux.y + 11,
			     L3DS_FONT_SM, COL_TEXT, aux_lbl);
	}

	const char *blbl = first_run ? "Skip B" : "Back B";
	ui_fill_round_rect(bot, btn_back.x, btn_back.y, btn_back.w, btn_back.h, 6,
			   COL_CARD, COL_BORDER);
	int bkw = ui_text_width(L3DS_FONT_SM, blbl);
	ui_draw_text(bot, btn_back.x + (btn_back.w - bkw) / 2, btn_back.y + 11,
		     L3DS_FONT_SM, COL_TEXT_SUB, blbl);

	ui_fill_rect(bot, 0, 219, bot->w, 21, COL_HEADER);
	ui_draw_hline(bot, 0, 218, bot->w, COL_BORDER);
	ui_draw_text(bot, 10, 224, L3DS_FONT_SM, COL_TEXT_MUTED,
		     "Up/Down or tap distro  |  A: choose  |  B: offline minimal");
}

#ifdef __3DS__
static volatile bool g_redraw_needed = false;

static void apt_hook_cb(APT_HookType hook, void *param)
{
	(void)param;
	if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP)
		g_redraw_needed = true;
}

static void get_surfaces(L3dsSurface *top, L3dsSurface *bot)
{
	top->fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
	top->w = L3DS_TOP_W;
	top->h = L3DS_SCR_H;
	bot->fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
	bot->w = L3DS_BOT_W;
	bot->h = L3DS_SCR_H;
}

static void present(void)
{
	gfxFlushBuffers();
	gfxSwapBuffers();
	gspWaitForVBlank();
}

static bool prompt_swkbd(const char *hint, const char *initial,
			 bool is_password, char *out, size_t out_cap)
{
	SwkbdState sw;
	swkbdInit(&sw, SWKBD_TYPE_NORMAL, 2, (int)(out_cap - 1));
	swkbdSetHintText(&sw, hint);
	if (initial && *initial && !is_password)
		swkbdSetInitialText(&sw, initial);
	if (is_password)
		swkbdSetPasswordMode(&sw, SWKBD_PASSWORD_HIDE_DELAY);
	swkbdSetButton(&sw, SWKBD_BUTTON_LEFT, "Cancel", false);
	swkbdSetButton(&sw, SWKBD_BUTTON_RIGHT, "OK", true);
	swkbdSetValidation(&sw, SWKBD_ANYTHING, 0, 0);

	char tmp[256];
	memset(tmp, 0, sizeof(tmp));
	SwkbdButton btn = swkbdInputText(&sw, tmp, out_cap < sizeof(tmp) ? out_cap : sizeof(tmp));
	if (btn == SWKBD_BUTTON_RIGHT) {
		snprintf(out, out_cap, "%s", tmp);
		l3ds_memzero(tmp, sizeof(tmp));
		return true;
	}
	l3ds_memzero(tmp, sizeof(tmp));
	return false;
}

static void show_message_modal(const L3dsAppState *app, const char *title,
			       const char *body, L3dsColor accent)
{
	L3dsRect ok_btn = { 80, 100, 160, 42 };
	bool dirty = true;
	while (aptMainLoop()) {
		if (dirty || g_redraw_needed) {
			g_redraw_needed = false;
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);
			ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
			draw_top_header(app, &top);
			ui_fill_round_rect(&top, 20, 48, 360, 168, 8, COL_CARD, accent);
			ui_draw_text_clip(&top, 34, 60, 332, L3DS_FONT_LG, accent, title);
			ui_draw_hline(&top, 32, 84, 336, COL_BORDER);
			ui_draw_text_wrapped(&top, 34, 94, 332, 9, 13,
					     L3DS_FONT_SM, COL_TEXT_SUB, body);

			ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
			ui_fill_round_rect(&bot, ok_btn.x, ok_btn.y, ok_btn.w, ok_btn.h,
					   7, COL_SKY_BG, COL_SKY);
			int w = ui_text_width(L3DS_FONT_LG, "OK  (A)");
			ui_draw_text(&bot, ok_btn.x + (ok_btn.w - w) / 2,
				     ok_btn.y + 12, L3DS_FONT_LG, COL_TEXT, "OK  (A)");
			present();
			dirty = false;
		}
		hidScanInput();
		u32 down = hidKeysDown();
		if (down & (KEY_A | KEY_B))
			return;
		if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			if (l3ds_rect_hit(ok_btn, tp.px, tp.py))
				return;
		}
		gspWaitForVBlank();
	}
}

/* Returns 0=cancel, 1=btn1, 2=btn2 (btn2 may be NULL for 2-button confirm). */
static int show_choice_modal(const L3dsAppState *app, const char *title,
			     const char *body, L3dsColor accent,
			     const char *btn1_lbl, L3dsColor btn1_col,
			     const char *btn2_lbl, L3dsColor btn2_col)
{
	L3dsRect r1 = btn2_lbl ? (L3dsRect){ 30, 56, 260, 38 } : (L3dsRect){ 40, 74, 240, 40 };
	L3dsRect r2 = { 30, 104, 260, 38 };
	L3dsRect rc = btn2_lbl ? (L3dsRect){ 30, 156, 260, 36 } : (L3dsRect){ 40, 130, 240, 38 };
	bool dirty = true;
	while (aptMainLoop()) {
		if (dirty || g_redraw_needed) {
			g_redraw_needed = false;
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);
			ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
			draw_top_header(app, &top);
			ui_fill_round_rect(&top, 20, 48, 360, 168, 8, COL_CARD, accent);
			ui_draw_text_clip(&top, 34, 60, 332, L3DS_FONT_LG, accent, title);
			ui_draw_hline(&top, 32, 84, 336, COL_BORDER);
			ui_draw_text_wrapped(&top, 34, 94, 332, 9, 13,
					     L3DS_FONT_SM, COL_TEXT_SUB, body);

			ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
			ui_fill_round_rect(&bot, r1.x, r1.y, r1.w, r1.h, 7, btn1_col, COL_TEXT_SUB);
			int w1 = ui_text_width(L3DS_FONT_MD, btn1_lbl);
			ui_draw_text(&bot, r1.x + (r1.w - w1) / 2, r1.y + 12,
				     L3DS_FONT_MD, COL_TEXT, btn1_lbl);

			if (btn2_lbl) {
				ui_fill_round_rect(&bot, r2.x, r2.y, r2.w, r2.h, 7, btn2_col, COL_RED);
				int w2 = ui_text_width(L3DS_FONT_MD, btn2_lbl);
				ui_draw_text(&bot, r2.x + (r2.w - w2) / 2, r2.y + 12,
					     L3DS_FONT_MD, COL_TEXT, btn2_lbl);
			}

			ui_fill_round_rect(&bot, rc.x, rc.y, rc.w, rc.h, 7, COL_CARD, COL_BORDER);
			int wc = ui_text_width(L3DS_FONT_MD, "Cancel  (B)");
			ui_draw_text(&bot, rc.x + (rc.w - wc) / 2, rc.y + 11,
				     L3DS_FONT_MD, COL_TEXT_SUB, "Cancel  (B)");
			present();
			dirty = false;
		}
		hidScanInput();
		u32 down = hidKeysDown();
		if (down & KEY_B) return 0;
		if (down & KEY_A) return 1;
		if (btn2_lbl && (down & KEY_X)) return 2;
		if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			if (l3ds_rect_hit(r1, tp.px, tp.py)) return 1;
			if (btn2_lbl && l3ds_rect_hit(r2, tp.px, tp.py)) return 2;
			if (l3ds_rect_hit(rc, tp.px, tp.py)) return 0;
		}
		gspWaitForVBlank();
	}
	return 0;
}

static void draw_progress_frame(const L3dsAppState *app, const char *step_title,
				const char *detail, int done, int total,
				const char *log_lines[], int nlines)
{
	L3dsSurface top, bot;
	get_surfaces(&top, &bot);
	ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
	draw_top_header(app, &top);
	ui_fill_round_rect(&top, 18, 46, 364, 174, 8, COL_CARD, COL_EMERALD);
	ui_draw_text(&top, 32, 58, L3DS_FONT_LG, COL_EMERALD_LT, "Automatic Setup");
	ui_draw_text_clip(&top, 32, 82, 336, L3DS_FONT_MD, COL_TEXT, step_title);
	ui_draw_progress_bar(&top, 32, 102, 336, 16, done, total, COL_EMERALD);
	ui_draw_text_clip(&top, 32, 124, 336, L3DS_FONT_SM, COL_SKY, detail);

	for (int i = 0; i < nlines && i < 5; i++) {
		ui_draw_text_clip(&top, 32, 144 + i * 13, 336,
				  L3DS_FONT_SM, COL_TEXT_SUB, log_lines[i]);
	}

	ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
	ui_draw_text(&bot, 48, 104, L3DS_FONT_MD, COL_TEXT_SUB,
		     "Setting up SD files...");
	ui_draw_text(&bot, 42, 124, L3DS_FONT_SM, COL_EMERALD_LT,
		     "NAND is strictly read-only.");
	present();
}

typedef struct {
	const L3dsAppState *app;
	const char **lines;
	int nlines;
} SetupProgCtx;

static void sd_prog_cb(const char *label, int done, int total, void *ud)
{
	SetupProgCtx *c = (SetupProgCtx *)ud;
	char det[96];
	snprintf(det, sizeof(det), "Copying %s (%d/%d)", label, done, total);
	draw_progress_frame(c->app, "1/4  Installing Linux payload & kernel...",
			    det, done, total > 0 ? total : 1, c->lines, c->nlines);
}

void l3ds_ui_run_auto_setup(L3dsAppState *app, bool force_files, bool force_nwm)
{
	char lbuf[5][192];
	const char *lptrs[5] = { lbuf[0], lbuf[1], lbuf[2], lbuf[3], lbuf[4] };
	int nl = 0;

	/* Step 1: Install/update SD bundle from romfs manifest */
	SetupProgCtx pctx = { app, lptrs, nl };
	L3dsInstallResult ir;
	if (l3ds_sd_install_from_manifest(app->romfs_root, app->sd_root,
					  force_files, sd_prog_cb, &pctx, &ir) == 0) {
		snprintf(lbuf[nl++], 192, "[OK] SD files: %d updated, %d up-to-date",
			 ir.files_updated, ir.files_skipped);
		l3ds_launcher_log(app->linux_dir, "setup: SD files updated=%d skipped=%d ver=%s",
				  ir.files_updated, ir.files_skipped, ir.bundle_version);
	} else {
		snprintf(lbuf[nl++], 192, "[!] SD bundle: %s", ir.error);
		l3ds_launcher_log(app->linux_dir, "setup: SD bundle error: %s", ir.error);
	}

	/* Step 2: Check / read-only dump NWM WiFi firmware */
	draw_progress_frame(app, "2/4  Checking NWM WiFi firmware...",
			    "Reading console NWM module (read-only)", 2, 4, lptrs, nl);
	l3ds_nwm_set_log_dir(app->linux_dir);
	l3ds_launcher_log(app->linux_dir, "setup: step 2 NWM check/dump start");
	bool nwm_ok = (!force_nwm && l3ds_nwm_validate_file(app->nwm_path, &app->nwm) == 0);
	if (nwm_ok) {
		snprintf(lbuf[nl++], 192, "[OK] NWM firmware already valid (%s pool)",
			 app->nwm.layout_name);
	} else if (l3ds_nwm_dump_from_horizon(app->is_new3ds, app->nwm_path, &app->nwm) == 0) {
		snprintf(lbuf[nl++], 192, "[OK] NWM dumped read-only (%08lX, %s)",
			 (unsigned long)(app->nwm.title_id & 0xFFFFFFFFu),
			 app->nwm.layout_name);
		l3ds_launcher_log(app->linux_dir, "setup: dumped NWM %016llX via %s (%s pool, %zu B)",
				  (unsigned long long)app->nwm.title_id,
				  app->nwm.source[0] ? app->nwm.source : "horizon",
				  app->nwm.layout_name, app->nwm.container_size);
	} else {
		snprintf(lbuf[nl++], 192, "[!] NWM dump failed (GM9 script installed)");
		l3ds_launcher_log(app->linux_dir, "setup: NWM dump failed: %s", app->nwm.error);
	}

	/* Step 3: Read-only WiFi slot auto-import */
	draw_progress_frame(app, "3/4  Importing saved 3DS WiFi slots...",
			    "Reading CFG savegame slots (read-only)", 3, 4, lptrs, nl);
	(void)l3ds_wifi_read_console(&app->wifi, app->linux_dir);
	if (app->settings.country[0] == '\0') {
		char cc[4];
		if (l3ds_wifi_read_country(cc))
			snprintf(app->settings.country, sizeof(app->settings.country), "%s", cc);
	}
	snprintf(lbuf[nl++], 192, "[%s] %s",
		 app->wifi.valid_count > 0 ? "OK" : "!",
		 app->wifi.status_msg);
	l3ds_launcher_log(app->linux_dir, "setup: wifi %s (country=%s)",
			  app->wifi.status_msg,
			  app->settings.country[0] ? app->settings.country : "world");

	/* Step 4: Save launcher.ini, config.txt, wpa_supplicant.conf, net_profiles, DTBs */
	draw_progress_frame(app, "4/4  Writing settings & updating DTBs...",
			    "Passwords are never written to logs", 4, 4, lptrs, nl);
	bool was_first_run = !app->settings.setup_completed;
	app->settings.setup_completed = true;
	char err[160] = {0};
	bool write_wpa = (app->wifi.valid_count > 0 &&
			  app->wifi.source != L3DS_WIFI_SRC_ACI_SSID_ONLY);
	if (l3ds_app_apply_all(app, write_wpa, err, sizeof(err)) == 0) {
		snprintf(lbuf[nl++], 192, "[OK] Config & bootargs ready!");
	} else {
		snprintf(lbuf[nl++], 192, "[!] Apply warning: %s", err);
	}
	l3ds_app_refresh_status(app);
	draw_progress_frame(app, "Setup finished!",
			    was_first_run ? "Opening Distro Picker..." : "Opening launcher menu...",
			    4, 4, lptrs, nl);
	for (int f = 0; f < 30 && aptMainLoop(); f++)
		gspWaitForVBlank();
	if (was_first_run)
		l3ds_ui_pick_distro(app, true);
	set_toast(app, COL_EMERALD_LT, "Auto setup complete.");
}

typedef struct {
	const L3dsAppState *app;
	L3dsDistroId id;
	bool cancelled;
} DlUiCtx;

static bool dl_progress_cb(const L3dsDlProgress *p, void *ud)
{
	DlUiCtx *ctx = (DlUiCtx *)ud;
	const L3dsDistroInfo *di = l3ds_distro_info(ctx->id);

	if (!aptMainLoop()) {
		ctx->cancelled = true;
		return false;
	}
	hidScanInput();
	u32 down = hidKeysDown();
	if (down & KEY_B) {
		ctx->cancelled = true;
		return false;
	}
	L3dsRect cancel_btn = { 60, 150, 200, 42 };
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		if (l3ds_rect_hit(cancel_btn, tp.px, tp.py)) {
			ctx->cancelled = true;
			return false;
		}
	}

	L3dsSurface top, bot;
	get_surfaces(&top, &bot);

	ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
	draw_top_header(ctx->app, &top);
	ui_fill_round_rect(&top, 14, 42, 372, 174, 8, COL_CARD, COL_SKY);
	ui_draw_text_clip(&top, 26, 52, 348, L3DS_FONT_LG, COL_SKY, di->name);
	ui_draw_text_clip(&top, 26, 74, 348, L3DS_FONT_MD, COL_TEXT,
			  p->phase ? p->phase : "Downloading...");

	int ov_pct = 0;
	if (p->overall_total > 0) {
		uint64_t pct = (p->overall_done * 1000ULL) / p->overall_total;
		if (pct > 1000ULL) pct = 1000ULL;
		ov_pct = (int)pct;
	}
	ui_draw_progress_bar(&top, 26, 96, 348, 16, ov_pct, 1000, COL_EMERALD);

	char line[128], dstr[24], tstr[24];
	fmt_bytes_mb(p->overall_done, dstr, sizeof(dstr));
	fmt_bytes_mb(p->overall_total, tstr, sizeof(tstr));
	snprintf(line, sizeof(line), "Overall: %s / %s  (%u.%u%%)   Speed: %u KB/s",
		 dstr, tstr, (unsigned)(ov_pct / 10), (unsigned)(ov_pct % 10),
		 (unsigned)(p->speed_bps / 1024u));
	ui_draw_text_clip(&top, 26, 118, 348, L3DS_FONT_SM, COL_EMERALD_LT, line);

	snprintf(line, sizeof(line), "File %d/%d: %s",
		 p->file_index, p->file_total > 0 ? p->file_total : 1,
		 p->item ? p->item : "");
	ui_draw_text_clip(&top, 26, 136, 348, L3DS_FONT_SM, COL_TEXT_SUB, line);

	int f_pct = 0;
	if (p->file_total_b > 0) {
		uint64_t fp = (p->file_done * 1000ULL) / p->file_total_b;
		if (fp > 1000ULL) fp = 1000ULL;
		f_pct = (int)fp;
	}
	ui_draw_progress_bar(&top, 26, 152, 348, 10, f_pct, 1000, COL_SKY);

	ui_draw_text_clip(&top, 26, 170, 348, L3DS_FONT_SM, COL_TEXT_MUTED,
			  "TLS verified (bundled CA) | SHA-256 + Alpine RSA checked");
	ui_draw_text_clip(&top, 26, 186, 348, L3DS_FONT_SM, COL_TEXT_MUTED,
			  "Writing only to sdmc:/linux/alpine/stage (NAND untouched)");

	ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
	ui_draw_text(&bot, 48, 60, L3DS_FONT_LG, COL_TEXT, "Downloading over HTTPS...");
	ui_draw_text(&bot, 26, 88, L3DS_FONT_SM, COL_TEXT_SUB,
		     "Partial downloads are kept so you can resume later.");
	ui_draw_text(&bot, 56, 106, L3DS_FONT_SM, COL_EMERALD_LT,
		     "Keep the 3DS open and near WiFi.");

	ui_fill_round_rect(&bot, cancel_btn.x, cancel_btn.y, cancel_btn.w, cancel_btn.h,
			   7, COL_AMBER_BG, COL_AMBER);
	int cw = ui_text_width(L3DS_FONT_MD, "Cancel & Pause  (B)");
	ui_draw_text(&bot, cancel_btn.x + (cancel_btn.w - cw) / 2, cancel_btn.y + 13,
		     L3DS_FONT_MD, COL_TEXT, "Cancel & Pause  (B)");
	present();
	return true;
}

static bool run_alpine_download_ui(L3dsAppState *app, L3dsDistroId id, bool clean_retry)
{
	char ca_path[256] = {0};
	if (l3ds_net_find_ca_bundle(app->romfs_root, app->linux_dir,
				    ca_path, sizeof(ca_path)) != 0) {
		show_message_modal(app, "Missing CA Certificates",
				   "Bundled TLS root CA list (cacert.pem) not found.\n\n"
				   "Refusing to download without TLS certificate verification.\n"
				   "Re-run Auto Setup or pick Minimal (offline).",
				   COL_RED);
		return false;
	}

	char keys_dir[160];
	snprintf(keys_dir, sizeof(keys_dir), "%s/keys", app->romfs_root);

	char err[220] = {0};
	if (l3ds_net_init(err, sizeof(err)) != 0) {
		l3ds_launcher_log(app->linux_dir, "distro: net init failed: %s", err);
		show_message_modal(app, "Network Unavailable", err, COL_AMBER);
		return false;
	}

	l3ds_launcher_log(app->linux_dir, "distro: starting Alpine download id=%s clean=%d ca=%s",
			  l3ds_distro_info(id)->ini_key, clean_retry ? 1 : 0, ca_path);

	L3dsNetTransport tr = l3ds_net_default_transport();
	DlUiCtx uictx = { app, id, false };
	L3dsDlStatus st = l3ds_alpine_download(&tr, app->sd_root, app->linux_dir,
					       ca_path, keys_dir, id,
					       L3DS_ALPINE_DEFAULT_MIRROR,
					       L3DS_ALPINE_DEFAULT_BRANCH,
					       clean_retry,
					       dl_progress_cb, &uictx,
					       err, sizeof(err));
	l3ds_net_exit();
	l3ds_app_refresh_status(app);

	if (st == L3DS_DL_OK) {
		app->settings.distro = L3DS_DISTRO_ALPINE;
		app->settings.ui_mode = L3DS_UI_CONSOLE;

		char serr[160] = {0};
		(void)l3ds_app_apply_all(app, false, serr, sizeof(serr));
		l3ds_launcher_log(app->linux_dir, "distro: Alpine staged & verified (%s)",
				  l3ds_distro_info(id)->ini_key);
		show_message_modal(app, "Alpine Ready for First Boot!",
				   "All Alpine armhf files were downloaded over HTTPS and\n"
				   "passed TLS, SHA-256, and Alpine RSA signature checks.\n\n"
				   "Next step: power off, hold START + POWER, and choose\n"
				   "'linux3ds_enhanced'. Linux will build the ext4 image\n"
				   "(/linux/alpine/rootfs.img) and boot to a shell login.\n"
				   "Want a desktop later? Run: l3ds-desktop xfce (or icewm)",
				   COL_EMERALD_LT);
		return true;
	}

	if (st == L3DS_DL_CANCELLED) {
		l3ds_launcher_log(app->linux_dir, "distro: download cancelled by user (partials kept)");
		show_message_modal(app, "Download Paused",
				   "Download was cancelled. Completed packages and partial\n"
				   "files were kept in /linux/alpine/stage.\n\n"
				   "Open Distro Picker again to Resume, Clean Retry (X),\n"
				   "or keep using Minimal (offline).",
				   COL_AMBER);
		return false;
	}

	l3ds_launcher_log(app->linux_dir, "distro: download failed: %s", err);
	show_message_modal(app, "Download Failed", err, COL_RED);
	return false;
}

void l3ds_ui_pick_distro(L3dsAppState *app, bool first_run)
{
	int selected = (int)app->settings.distro;
	if (selected < 0 || selected >= L3DS_DISTRO_COUNT)
		selected = L3DS_DISTRO_MINIMAL;
	bool dirty = true;

	while (aptMainLoop()) {
		if (dirty || g_redraw_needed) {
			g_redraw_needed = false;
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);
			l3ds_ui_render_distro_picker(app, selected, first_run, &top, &bot);
			present();
			dirty = false;
		}

		hidScanInput();
		u32 down = hidKeysDown();
		u32 rep = hidKeysDownRepeat();

		bool trigger_ok = false;
		bool trigger_aux = false;

		if (down & KEY_B)
			return;
		if (rep & (KEY_DUP | KEY_CPAD_UP)) {
			selected = (selected + L3DS_DISTRO_COUNT - 1) % L3DS_DISTRO_COUNT;
			dirty = true;
		} else if (rep & (KEY_DDOWN | KEY_CPAD_DOWN)) {
			selected = (selected + 1) % L3DS_DISTRO_COUNT;
			dirty = true;
		} else if (down & KEY_A) {
			trigger_ok = true;
		} else if (down & KEY_X) {
			trigger_aux = true;
		} else if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			for (int i = 0; i < L3DS_DISTRO_COUNT; i++) {
				L3dsRect rr = { 10, 34 + i * 58, 300, 50 };
				if (l3ds_rect_hit(rr, tp.px, tp.py)) {
					selected = i;
					dirty = true;
					break;
				}
			}
			if (l3ds_rect_hit((L3dsRect){ 10, 178, 152, 34 }, tp.px, tp.py))
				trigger_ok = true;
			else if (l3ds_rect_hit((L3dsRect){ 168, 178, 74, 34 }, tp.px, tp.py))
				trigger_aux = true;
			else if (l3ds_rect_hit((L3dsRect){ 248, 178, 62, 34 }, tp.px, tp.py))
				return;
		}

		L3dsDistroId chosen = (L3dsDistroId)selected;

		if (trigger_aux && l3ds_distro_is_alpine(chosen)) {
			if (app->alpine.img_installed) {
				int ch = show_choice_modal(
					app, "Remove Alpine ext4 Image?",
					"Deletes /linux/alpine/rootfs.img and any staged files\n"
					"to free SD space, and switches back to Minimal (offline).\n\n"
					"Your logs, WiFi config, and SSH keys are kept.",
					COL_RED,
					"Remove Alpine  (A)", COL_RED_BTN,
					NULL, 0);
				if (ch == 1) {
					(void)l3ds_alpine_remove_install(app->linux_dir);
					app->settings.distro = L3DS_DISTRO_MINIMAL;
					char serr[160] = {0};
					(void)l3ds_app_apply_all(app, false, serr, sizeof(serr));
					l3ds_app_refresh_status(app);
					set_toast(app, COL_EMERALD_LT, "Alpine removed; using Minimal.");
				}
			} else if (app->alpine.stage_partial || app->alpine.stage_ready) {
				if (run_alpine_download_ui(app, chosen, true))
					return;
			}
			dirty = true;
		} else if (trigger_ok) {
			if (!l3ds_distro_is_alpine(chosen)) {
				app->settings.distro = L3DS_DISTRO_MINIMAL;
				char serr[160] = {0};
				(void)l3ds_app_apply_all(app, false, serr, sizeof(serr));
				set_toast(app, COL_EMERALD_LT, "Using Minimal (Buildroot, offline).");
				return;
			}
			if (app->alpine.img_installed) {
				int ch = show_choice_modal(
					app, "Alpine Already Installed",
					"/linux/alpine/rootfs.img already exists on your SD card.\n\n"
					"You can switch to booting your existing Alpine image,\n"
					"or re-download a fresh image (overwrites rootfs.img on\n"
					"next Linux boot).",
					COL_SKY,
					"Boot Existing Image  (A)", COL_EMERALD_BG,
					"Re-download Fresh  (X)", COL_AMBER_BG);
				if (ch == 1) {
					app->settings.distro = chosen;
					char serr[160] = {0};
					(void)l3ds_app_apply_all(app, false, serr, sizeof(serr));
					set_toast(app, COL_EMERALD_LT, "Switched boot distro to Alpine.");
					return;
				} else if (ch == 2) {
					if (run_alpine_download_ui(app, chosen, true))
						return;
				}
				dirty = true;
			} else {
				if (run_alpine_download_ui(app, chosen, false))
					return;
				dirty = true;
			}
		}

		gspWaitForVBlank();
	}
}

static void show_log_viewer(const L3dsAppState *app)
{
	static const char *const fnames[6] = {
		"summary.txt", "wifi.log", "kmsg.log", "wpa_supplicant.log", "launcher.log",
		"boot_trace_last.txt"
	};
	static const char *const flabels[6] = {
		"summary", "wifi.log", "kmsg.log", "wpa.log", "launcher", "boot trace"
	};
	int cur_file = 0;
	char *text = NULL;
	const char *line_ptrs[1024];
	int line_lens[1024];
	int line_count = 0;
	int top_line = 0;
	const int vis_lines = 15;
	bool reload = true;
	bool dirty = true;

	while (aptMainLoop()) {
		if (reload) {
			free(text);
			text = NULL;
			line_count = 0;
			top_line = 0;
			char path[320];
			if (cur_file >= 4)
				snprintf(path, sizeof(path), "%s/logs/%s", app->linux_dir,
					 fnames[cur_file]);
			else if (app->last_boot.found)
				snprintf(path, sizeof(path), "%s/%s",
					 app->last_boot.dir_path, fnames[cur_file]);
			else
				path[0] = '\0';

			if (path[0] && l3ds_read_log_redacted(path, 32768u, &text, NULL) == 0 && text) {
				const char *p = text;
				while (*p && line_count < 1024) {
					const char *nl = strchr(p, '\n');
					int len = nl ? (int)(nl - p) : (int)strlen(p);
					while (len > 0 && p[len - 1] == '\r')
						len--;
					/* Wrap lines wider than 62 chars on top screen */
					int off = 0;
					do {
						int take = len - off;
						if (take > 62) take = 62;
						line_ptrs[line_count] = p + off;
						line_lens[line_count] = take;
						line_count++;
						off += take;
					} while (off < len && line_count < 1024);
					if (!nl) break;
					p = nl + 1;
				}
			}
			reload = false;
			dirty = true;
		}

		if (dirty || g_redraw_needed) {
			g_redraw_needed = false;
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);

			/* Top screen: full-width log view */
			ui_fill_rect(&top, 0, 0, top.w, top.h, COL_BG_TOP);
			ui_fill_rect(&top, 0, 0, top.w, 24, COL_HEADER);
			ui_draw_hline(&top, 0, 24, top.w, COL_SKY);
			char hdr[96];
			snprintf(hdr, sizeof(hdr), "LOG: %s%s%s  [redacted]",
				 (cur_file < 4 && app->last_boot.found) ? app->last_boot.dir_name : "",
				 (cur_file < 4 && app->last_boot.found) ? "/" : "",
				 fnames[cur_file]);
			ui_draw_text_clip(&top, 8, 6, 310, L3DS_FONT_MD, COL_TEXT, hdr);
			char pos[32];
			snprintf(pos, sizeof(pos), "%d/%d",
				 line_count ? (top_line + 1) : 0, line_count);
			ui_draw_text(&top, 392 - ui_text_width(L3DS_FONT_SM, pos), 7,
				     L3DS_FONT_SM, COL_SKY, pos);

			if (line_count == 0) {
				ui_draw_text(&top, 24, 108, L3DS_FONT_MD, COL_TEXT_MUTED,
					     "(log file not found or empty)");
			} else {
				for (int i = 0; i < vis_lines && top_line + i < line_count; i++) {
					char seg[68];
					int l = line_lens[top_line + i];
					if (l > 62) l = 62;
					memcpy(seg, line_ptrs[top_line + i], (size_t)l);
					seg[l] = '\0';
					L3dsColor c = COL_TEXT_SUB;
					if (strstr(seg, "FAIL") || strstr(seg, "error"))
						c = COL_RED;
					else if (strstr(seg, "=ok") || strstr(seg, "OK") || strstr(seg, "COMPLETED"))
						c = COL_EMERALD_LT;
					else if (strstr(seg, "====="))
						c = COL_SKY;
					ui_draw_text(&top, 8, 30 + i * 13, L3DS_FONT_SM, c, seg);
				}
			}

			ui_fill_rect(&top, 0, 224, top.w, 16, COL_HEADER);
			ui_draw_text(&top, 8, 227, L3DS_FONT_SM, COL_TEXT_MUTED,
				     "[Up/Dn] Scroll   [L/R] Switch File   [X] End   [B] Back");

			/* Bottom screen: file tabs + touch scroll pad */
			ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
			ui_draw_text(&bot, 12, 10, L3DS_FONT_MD, COL_TEXT, "Select Log File:");
			for (int i = 0; i < 6; i++) {
				int col = i % 2, row = i / 2;
				L3dsRect r = { 12 + col * 150, 30 + row * 34, 144, 28 };
				bool act = (i == cur_file);
				ui_fill_round_rect(&bot, r.x, r.y, r.w, r.h, 5,
						   act ? COL_SKY_BG : COL_CARD,
						   act ? COL_SKY : COL_BORDER);
				int w = ui_text_width(L3DS_FONT_MD, flabels[i]);
				ui_draw_text(&bot, r.x + (r.w - w) / 2, r.y + 8,
					     L3DS_FONT_MD, act ? COL_TEXT : COL_TEXT_SUB,
					     flabels[i]);
			}
			static const char *const nav_lbl[4] = { "Top", "PgUp", "PgDn", "End" };
			for (int i = 0; i < 4; i++) {
				L3dsRect r = { 12 + i * 75, 144, 69, 32 };
				ui_fill_round_rect(&bot, r.x, r.y, r.w, r.h, 5,
						   COL_CARD, COL_BORDER);
				int w = ui_text_width(L3DS_FONT_MD, nav_lbl[i]);
				ui_draw_text(&bot, r.x + (r.w - w) / 2, r.y + 10,
					     L3DS_FONT_MD, COL_SKY, nav_lbl[i]);
			}
			L3dsRect back = { 60, 190, 200, 36 };
			ui_fill_round_rect(&bot, back.x, back.y, back.w, back.h, 7,
					   COL_SLATE_BTN, COL_TEXT_SUB);
			int bw = ui_text_width(L3DS_FONT_MD, "Back to Menu  (B)");
			ui_draw_text(&bot, back.x + (back.w - bw) / 2, back.y + 11,
				     L3DS_FONT_MD, COL_TEXT, "Back to Menu  (B)");
			present();
			dirty = false;
		}

		hidScanInput();
		u32 down = hidKeysDown();
		u32 rep = hidKeysDownRepeat();
		int max_top = line_count > vis_lines ? (line_count - vis_lines) : 0;

		if (down & KEY_B) break;
		if (down & KEY_L) { cur_file = (cur_file + 5) % 6; reload = true; }
		if (down & KEY_R) { cur_file = (cur_file + 1) % 6; reload = true; }
		if (down & KEY_X) { top_line = max_top; dirty = true; }
		if (down & KEY_Y) { top_line = 0; dirty = true; }
		if (rep & (KEY_DUP | KEY_CPAD_UP)) {
			if (top_line > 0) { top_line--; dirty = true; }
		}
		if (rep & (KEY_DDOWN | KEY_CPAD_DOWN)) {
			if (top_line < max_top) { top_line++; dirty = true; }
		}
		if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			for (int i = 0; i < 6; i++) {
				L3dsRect r = { 12 + (i % 2) * 150, 30 + (i / 2) * 34, 144, 28 };
				if (l3ds_rect_hit(r, tp.px, tp.py)) {
					cur_file = i; reload = true;
				}
			}
			for (int i = 0; i < 4; i++) {
				L3dsRect r = { 12 + i * 75, 144, 69, 32 };
				if (l3ds_rect_hit(r, tp.px, tp.py)) {
					if (i == 0) top_line = 0;
					else if (i == 1) top_line = top_line > vis_lines ? top_line - vis_lines : 0;
					else if (i == 2) top_line = top_line + vis_lines < max_top ? top_line + vis_lines : max_top;
					else top_line = max_top;
					dirty = true;
				}
			}
			if (l3ds_rect_hit((L3dsRect){ 60, 190, 200, 36 }, tp.px, tp.py))
				break;
		}
		gspWaitForVBlank();
	}
	free(text);
}

static void apply_brightness_if_set(int level)
{
	if (level < 1 || level > 5)
		return;
	static const u32 raw_tbl[5] = { 16, 40, 72, 112, 160 };
	if (R_SUCCEEDED(gspLcdInit())) {
		(void)GSPLCD_SetBrightnessRaw(GSPLCD_SCREEN_BOTH, raw_tbl[level - 1]);
		gspLcdExit();
	}
}

static void activate_item(L3dsAppState *app, L3dsMenuTab tab, int idx, int dir)
{
	L3dsSettings *s = &app->settings;
	bool settings_dirty = false;
	bool wpa_dirty = false;

	if (tab == L3DS_TAB_WIFI) {
		switch (idx) {
		case 0:
			s->wifi_slot = (L3dsWifiSlotSelection)(((int)s->wifi_slot + 5 + dir) % 5);
			settings_dirty = true;
			wpa_dirty = (s->wifi_slot != L3DS_SLOT_SEL_MANUAL || s->manual.ssid[0] != '\0');
			break;
		case 1:
			(void)l3ds_wifi_read_console(&app->wifi, app->linux_dir);
			if (app->wifi.valid_count > 0 &&
			    app->wifi.source != L3DS_WIFI_SRC_ACI_SSID_ONLY) {
				wpa_dirty = true;
				set_toast(app, COL_EMERALD_LT, app->wifi.status_msg);
			} else {
				set_toast(app, COL_AMBER, app->wifi.status_msg);
			}
			l3ds_launcher_log(app->linux_dir, "wifi re-import: %s", app->wifi.status_msg);
			break;
		case 2:
			if (prompt_swkbd("Enter WiFi SSID (2.4 GHz)", s->manual.ssid,
					 false, s->manual.ssid, sizeof(s->manual.ssid))) {
				s->wifi_slot = L3DS_SLOT_SEL_MANUAL;
				settings_dirty = true;
				wpa_dirty = true;
				set_toast(app, COL_EMERALD_LT, "Manual SSID updated.");
			}
			break;
		case 3:
			if (prompt_swkbd("Enter WiFi password / WEP key", "",
					 true, s->manual.passphrase, sizeof(s->manual.passphrase))) {
				s->wifi_slot = L3DS_SLOT_SEL_MANUAL;
				settings_dirty = true;
				wpa_dirty = true;
				set_toast(app, COL_EMERALD_LT, "Manual password updated (masked).");
			}
			break;
		case 4: {
			int cur = 0, cnt = (int)(sizeof(k_manual_secs) / sizeof(k_manual_secs[0]));
			for (int i = 0; i < cnt; i++)
				if (k_manual_secs[i] == s->manual.security) cur = i;
			s->manual.security = k_manual_secs[(cur + cnt + dir) % cnt];
			settings_dirty = true;
			wpa_dirty = (s->wifi_slot == L3DS_SLOT_SEL_MANUAL);
			break;
		}
		case 5: {
			int cur = 0, cnt = (int)(sizeof(k_countries) / sizeof(k_countries[0]));
			for (int i = 0; i < cnt; i++)
				if (strcmp(k_countries[i], s->country) == 0) cur = i;
			snprintf(s->country, sizeof(s->country), "%s",
				 k_countries[(cur + cnt + dir) % cnt]);
			settings_dirty = true;
			break;
		}
		case 6:
			s->scan_only = !s->scan_only;
			settings_dirty = true;
			break;
		}
	} else if (tab == L3DS_TAB_BOOT && idx == 0) {
		l3ds_ui_pick_distro(app, false);
	} else if (tab == L3DS_TAB_BOOT && idx == 1) {
		s->ui_mode = (L3dsUiMode)(((int)s->ui_mode + L3DS_UI_COUNT + dir) % L3DS_UI_COUNT);
		settings_dirty = true;
		if (l3ds_ui_is_desktop(s->ui_mode) && !app->is_new3ds)
			set_toast(app, COL_AMBER, "Desktop needs a New 3DS (256 MB). This console will open the browser.");
		else if (s->ui_mode == L3DS_UI_XFCE)
			set_toast(app, COL_SKY, "Linux will open the Xfce desktop (SELECT+START quits).");
		else if (s->ui_mode == L3DS_UI_ICEWM)
			set_toast(app, COL_SKY, "Linux will open the IceWM desktop (SELECT+START quits).");
		else
			set_toast(app, COL_SKY, s->ui_mode == L3DS_UI_BROWSER
				  ? "Linux will open the web browser (SELECT+START quits)."
				  : "Linux will start at the text console.");
	} else if (tab == L3DS_TAB_BOOT) {
		switch (idx - 2) {
		case 0:
			s->boot_mode = (s->boot_mode == L3DS_BOOT_AUTO_WIFI)
					       ? L3DS_BOOT_SHELL_ONLY
					       : L3DS_BOOT_AUTO_WIFI;
			settings_dirty = true;
			break;
		case 1:
			s->shell_wifi = !s->shell_wifi;
			settings_dirty = true;
			break;
		case 2:
			s->log_level = (s->log_level + 8 + dir) % 8;
			settings_dirty = true;
			break;
		case 3:
			s->wifi_debug = (s->wifi_debug + 4 + dir) % 4;
			settings_dirty = true;
			break;
		case 4:
			s->redact_scan = !s->redact_scan;
			settings_dirty = true;
			break;
		case 5:
			if (prompt_swkbd("Extra Linux kernel cmdline", s->cmdline_extra,
					 false, s->cmdline_extra, sizeof(s->cmdline_extra))) {
				settings_dirty = true;
				set_toast(app, COL_EMERALD_LT, "Extra cmdline saved.");
			}
			break;
		case 6:
			s->console_font = (L3dsConsoleFont)(((int)s->console_font + L3DS_FONT_COUNT + dir) % L3DS_FONT_COUNT);
			settings_dirty = true;
			break;
		case 7:
			s->bottom_mode = (L3dsBottomMode)(((int)s->bottom_mode + L3DS_BOTTOM_COUNT + dir) % L3DS_BOTTOM_COUNT);
			settings_dirty = true;
			break;
		case 8:
			s->brightness = (s->brightness + 6 + dir) % 6;
			settings_dirty = true;
			break;
		case 9: {
			int cur = -1, cnt = (int)(sizeof(k_timezones) / sizeof(k_timezones[0]));
			for (int i = 0; i < cnt; i++) {
				if (strcmp(k_timezones[i], s->timezone) == 0) {
					cur = i;
					break;
				}
			}
			int next = (cur < 0) ? 0 : ((cur + cnt + dir) % cnt);
			snprintf(s->timezone, sizeof(s->timezone), "%s", k_timezones[next]);
			settings_dirty = true;
			break;
		}
		case 10:
			s->ntp_enable = !s->ntp_enable;
			settings_dirty = true;
			break;
		}
	} else if (tab == L3DS_TAB_SSH) {
		switch (idx) {
		case 0:
			s->ssh_enable = !s->ssh_enable;
			settings_dirty = true;
			break;
		case 1:
			if (prompt_swkbd("Root SSH password (no '#')", "",
					 true, s->root_password, sizeof(s->root_password))) {
				settings_dirty = true;
				set_toast(app, COL_EMERALD_LT, "Root password updated (masked).");
			}
			break;
		case 2:
			l3ds_memzero(s->root_password, sizeof(s->root_password));
			settings_dirty = true;
			set_toast(app, COL_AMBER, "Root password cleared.");
			break;
		case 3:
			s->apply_static_ip = !s->apply_static_ip;
			settings_dirty = true;
			break;
		case 4:
			s->apply_proxy = !s->apply_proxy;
			settings_dirty = true;
			break;
		case 5: {
			char info[420];
			snprintf(info, sizeof(info),
				 "SSH server: %s (Dropbear, port 22)\n"
				 "Last IP: %s\n"
				 "Host key: %s%s\n"
				 "Authorized keys: %d (/linux/authorized_keys)\n"
				 "Root password: %s\n\n"
				 "Tip: drop your ~/.ssh/id_ed25519.pub into\n"
				 "sdmc:/linux/authorized_keys for passwordless SSH.\n"
				 "On Linux, type 'home' to reboot to HOME Menu.",
				 s->ssh_enable ? "ON" : "OFF",
				 app->last_boot.last_ip[0] ? app->last_boot.last_ip : "(none yet)",
				 app->ssh.has_host_key ? "ed25519 sha256:" : "generated on first boot",
				 app->ssh.has_host_key ? app->ssh.host_key_fp : "",
				 app->ssh.authorized_key_count,
				 s->root_password[0] ? "set (masked)" : "not set");
			show_message_modal(app, "SSH & Key Info", info, COL_SKY);
			break;
		}
		}
	} else if (tab == L3DS_TAB_TOOLS) {
		switch (idx) {
		case 0:
			l3ds_ui_pick_distro(app, false);
			break;
		case 1:
			l3ds_read_last_boot(app->linux_dir, &app->last_boot);
			show_log_viewer(app);
			break;
		case 2:
			l3ds_ui_run_auto_setup(app, true, false);
			break;
		case 3: {
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);
			ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
			draw_top_header(app, &top);
			ui_fill_round_rect(&top, 30, 80, 340, 80, 8, COL_CARD, COL_SKY);
			ui_draw_text(&top, 54, 108, L3DS_FONT_MD, COL_TEXT,
				     "Reading NWM module (read-only)...");
			ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
			present();
			l3ds_nwm_set_log_dir(app->linux_dir);
			/* If a valid nwm.app is already there (e.g. from GodMode9),
			 * re-dump into a separate file and compare the firmware hash,
			 * so the existing working file is never replaced. */
			L3dsNwmInfo prev;
			bool have_prev = l3ds_nwm_validate_file(app->nwm_path, &prev) == 0;
			char out_path[128];
			if (have_prev)
				snprintf(out_path, sizeof(out_path), "%s/nwm-launcher.app", app->linux_dir);
			else
				snprintf(out_path, sizeof(out_path), "%s", app->nwm_path);
			l3ds_launcher_log(app->linux_dir, "tools: manual NWM dump start -> %s%s",
					  out_path, have_prev ? " (existing nwm.app kept)" : "");
			if (have_prev)
				l3ds_launcher_log(app->linux_dir, "tools: existing nwm.app %016llX sha256 code=%s fw=%s",
						  (unsigned long long)prev.title_id,
						  prev.code_sha256, prev.fw_sha256);
			L3dsNwmInfo got;
			memset(&got, 0, sizeof(got));
			if (l3ds_nwm_dump_from_horizon(app->is_new3ds, out_path, &got) == 0) {
				const char *cmp = "";
				if (have_prev)
					cmp = strcmp(prev.fw_sha256, got.fw_sha256) == 0 ?
					      (strcmp(prev.code_sha256, got.code_sha256) == 0 ?
					       "MATCH (firmware + .code)" : "MATCH (firmware; .code differs)") :
					      "MISMATCH (firmware differs!)";
				l3ds_launcher_log(app->linux_dir, "tools: dumped NWM %016llX via %s (%s pool, %zu B) sha256 code=%s fw=%s%s%s",
						  (unsigned long long)got.title_id,
						  got.source[0] ? got.source : "horizon",
						  got.layout_name, got.container_size,
						  got.code_sha256, got.fw_sha256,
						  have_prev ? " compare-with-nwm.app=" : "", cmp);
				char msg[400];
				snprintf(msg, sizeof(msg),
					 "Dumped & verified %s\n\n"
					 "Title ID: %016llX  Source: %s\n"
					 "Literal pool: %s, AR6014FW %zu bytes\n"
					 "fw sha256: %.16s...\n"
					 "%s%s%s"
					 "NAND was only read; never written.",
					 have_prev ? "/linux/nwm-launcher.app" : "/linux/nwm.app",
					 (unsigned long long)got.title_id,
					 got.source[0] ? got.source : "horizon",
					 got.layout_name, got.container_size,
					 got.fw_sha256,
					 have_prev ? "vs existing nwm.app: " : "",
					 cmp, have_prev ? "\n(full hashes in launcher.log)\n" : "");
				if (!have_prev)
					app->nwm = got;
				show_message_modal(app, "NWM Firmware Ready", msg,
						   (have_prev && strncmp(cmp, "MATCH", 5) != 0) ? COL_AMBER : COL_EMERALD_LT);
				set_toast(app, COL_EMERALD_LT, have_prev ? "NWM re-dumped, compared with nwm.app."
									 : "NWM firmware dumped & verified.");
			} else {
				l3ds_launcher_log(app->linux_dir, "tools: NWM dump failed: %s",
						  got.error);
				char msg[360];
				snprintf(msg, sizeof(msg),
					 "Automatic read-only NWM dump failed:\n%s\n\n"
					 "%s"
					 "Fallback: hold START+POWER -> GodMode9 ->\n"
					 "HOME -> Scripts -> linux3ds_dump_nwm.\n"
					 "(That script was already copied to SD.)",
					 got.error,
					 have_prev ? "Your existing /linux/nwm.app is fine and kept.\n\n" : "");
				show_message_modal(app, "NWM Dump Unavailable", msg, COL_AMBER);
			}
			l3ds_app_refresh_status(app);
			break;
		}
		case 4: {
			bool rec = false;
			char err[160] = {0};
			if (l3ds_wrapper_recover(app->luma_dir, app->linux_dir,
						 &rec, err, sizeof(err)) == 0) {
				l3ds_app_refresh_status(app);
				set_toast(app, COL_EMERALD_LT,
					  rec ? "/luma/agb.firm restored cleanly."
					      : "/luma/agb.firm is already clean.");
			} else {
				show_message_modal(app, "Restore Error", err, COL_RED);
			}
			break;
		}
		case 5: {
			char err[160] = {0};
			if (l3ds_app_apply_all(app, false, err, sizeof(err)) == 0)
				set_toast(app, COL_EMERALD_LT, "Saved launcher.ini, config.txt & DTBs.");
			else
				show_message_modal(app, "Save Error", err, COL_RED);
			break;
		}
		case 6: {
			int ch = show_choice_modal(
				app, "Reset Settings?",
				"Reset all launcher options in launcher.ini and config.txt\n"
				"to defaults and restore pristine kernel DTBs?\n\n"
				"Your /linux/nwm.app, SSH host key, and logs are kept.",
				COL_AMBER, "Reset to Defaults  (A)", COL_AMBER_BG,
				NULL, 0);
			if (ch == 1) {
				l3ds_settings_defaults(&app->settings);
				app->settings.setup_completed = true;
				char cc[4];
				if (l3ds_wifi_read_country(cc))
					snprintf(app->settings.country, sizeof(app->settings.country), "%s", cc);
				char err[160] = {0};
				(void)l3ds_app_apply_all(app, false, err, sizeof(err));
				set_toast(app, COL_EMERALD_LT, "Settings reset to defaults.");
			}
			break;
		}
		case 7: {
			int ch = show_choice_modal(
				app, "Uninstall Linux 3DS from SD?",
				"Removes /linux/*, /luma/payloads/linux3ds_enhanced.firm,\n"
				"/gm9/scripts/linux3ds_dump_nwm.gm9, and restores any\n"
				"temporary /luma/agb.firm.\n\n"
				"Never touches /boot.firm, boot9strap, Luma config, or NAND.\n"
				"Remove this HOME icon via System Settings -> Data Mgmt.",
				COL_RED,
				"Remove, Keep Logs  (A)", COL_AMBER_BG,
				"Delete Everything  (X)", COL_RED_BTN);
			if (ch == 1 || ch == 2) {
				int rem = 0;
				char err[160] = {0};
				if (l3ds_sd_uninstall(app->sd_root, ch == 1, &rem,
						      err, sizeof(err)) == 0) {
					l3ds_app_refresh_status(app);
					char msg[220];
					snprintf(msg, sizeof(msg),
						 "Removed %d item(s) from SD.%s\n\n"
						 "To uninstall the launcher icon itself, delete\n"
						 "'Linux' in System Settings or FBI.",
						 rem, ch == 1 ? "\n/linux/logs was preserved." : "");
					show_message_modal(app, "Uninstall Complete",
							   msg, COL_EMERALD_LT);
				} else {
					show_message_modal(app, "Uninstall Error", err, COL_RED);
				}
			}
			break;
		}
		}
	}

	if (settings_dirty || wpa_dirty) {
		char err[160] = {0};
		if (l3ds_app_apply_all(app, wpa_dirty, err, sizeof(err)) == 0) {
			app->has_wpa_conf = file_exists(app->wpa_conf_path);
		} else {
			set_toast(app, COL_RED, err);
		}
	}
}

static bool try_boot_linux(L3dsAppState *app)
{
	/* Ensure SD files are installed first */
	if (!app->sd_files_ok)
		l3ds_ui_run_auto_setup(app, false, false);

	char err[220] = {0};
	bool write_wpa = (app->settings.wifi_slot == L3DS_SLOT_SEL_MANUAL &&
			  app->settings.manual.ssid[0] != '\0') ||
			 (!app->has_wpa_conf && app->wifi.valid_count > 0 &&
			  app->wifi.source != L3DS_WIFI_SRC_ACI_SSID_ONLY);
	if (l3ds_app_apply_all(app, write_wpa, err, sizeof(err)) != 0) {
		show_message_modal(app, "Cannot Save Boot Config", err, COL_RED);
		return false;
	}

	/* Refresh Luma status right before launching */
	char luma_cfg[128];
	snprintf(luma_cfg, sizeof(luma_cfg), "%s/config.ini", app->luma_dir);
	if (!l3ds_luma_probe(luma_cfg, &app->luma)) {
		char msg[448];
		snprintf(msg, sizeof(msg),
			 "%s\n\n"
			 "Manual fallback is already ready:\n"
			 "  1. Power off your 3DS.\n"
			 "  2. Hold START and press POWER.\n"
			 "  3. Choose 'linux3ds_enhanced' in Luma chainloader.\n"
			 "All your WiFi & kernel settings above are saved!",
			 app->luma.reason);
		show_message_modal(app, "Seamless Boot Check", msg, COL_AMBER);
		return false;
	}

#if !L3DS_SEAMLESS_WORKING
	/* Seamless boot is not confirmed on hardware: make the user opt in to
	 * a test run, and point them at the working chainloader route. */
	if (show_choice_modal(app, "Seamless boot: NOT working yet",
			      "Known result: black top screen, noisy bottom screen.\n"
			      "Use the chainloader instead: power off, hold START,\n"
			      "press POWER, pick 'linux3ds_enhanced'.\n\n"
			      "Continue only to record a test log for the developers\n"
			      "(sd:/linux/boot_trace.txt). Hold POWER to turn off\n"
			      "if the screens stay dark. Nothing is written to NAND.",
			      COL_AMBER,
			      "Test boot anyway  (A)", COL_AMBER_BG,
			      NULL, 0) != 1)
		return false;
	l3ds_launcher_log(app->linux_dir, "launch: user confirmed seamless test boot (not working yet)");
#endif

	L3dsSurface top, bot;
	get_surfaces(&top, &bot);
	ui_fill_gradient_v(&top, COL_BG_TOP, COL_BG_BOT);
	draw_top_header(app, &top);
	ui_fill_round_rect(&top, 34, 70, 332, 120, 8, COL_CARD, COL_EMERALD);
	ui_draw_text(&top, 118, 88, L3DS_FONT_LG, COL_EMERALD_LT, "Booting Linux...");
	ui_draw_text(&top, 64, 116, L3DS_FONT_SM, COL_TEXT_SUB,
		     "Installing temporary /luma/agb.firm & firmlaunching.");
	ui_draw_text(&top, 64, 132, L3DS_FONT_SM, COL_TEXT_MUTED,
		     "agb.firm auto-restores as soon as Linux mounts SD.");
#if !L3DS_SEAMLESS_WORKING
	ui_draw_text(&top, 44, 150, L3DS_FONT_SM, COL_AMBER,
		     "Seamless boot does NOT work yet (dark screens).");
	ui_draw_text(&top, 44, 163, L3DS_FONT_SM, COL_AMBER,
		     "This test run records a log. To use Linux:");
	ui_draw_text(&top, 44, 176, L3DS_FONT_SM, COL_AMBER,
		     "hold START at power-on -> linux3ds_enhanced.");
#endif
	ui_fill_gradient_v(&bot, COL_BG_TOP, COL_BG_BOT);
	present();

	l3ds_launcher_log(app->linux_dir,
			  "launch: model=%s luma=%s boot_mode=%s shell_wifi=%d loglevel=%d ssh=%d",
			  app->model_name,
			  app->luma.matched_tag ? app->luma.matched_tag : "?",
			  app->settings.boot_mode == L3DS_BOOT_AUTO_WIFI ? "wifi-test" : "shell",
			  app->settings.shell_wifi ? 1 : 0,
			  app->settings.log_level,
			  app->settings.ssh_enable ? 1 : 0);

	apply_brightness_if_set(app->settings.brightness);

	char wrapper_path[128];
	snprintf(wrapper_path, sizeof(wrapper_path), "%s/payload/%s",
		 app->romfs_root,
		 app->is_new3ds ? "agb_n3ds.firm" : "agb_o3ds.firm");

	if (!l3ds_launch_linux_seamless(app->is_new3ds, app->luma_dir,
					app->linux_dir, wrapper_path,
					err, sizeof(err))) {
		l3ds_launcher_log(app->linux_dir, "launch failed: %s", err);
		l3ds_app_refresh_status(app);
		show_message_modal(app, "Firmlaunch Failed", err, COL_RED);
		return false;
	}
	return true;
}

void l3ds_ui_run(L3dsAppState *app)
{
	aptHookCookie hook;
	aptHook(&hook, apt_hook_cb, NULL);
	hidSetRepeatParameters(20, 6);

	L3dsMenuTab tab = L3DS_TAB_WIFI;
	int selected = 0;
	int scroll = 0;
	bool dirty = true;
	bool running = true;

	while (running && aptMainLoop()) {
		if (g_redraw_needed) {
			g_redraw_needed = false;
			dirty = true;
		}
		if (app->toast[0] && app->toast_until_ms > 0 && now_ms() >= app->toast_until_ms) {
			app->toast[0] = '\0';
			dirty = true;
		}

		hidScanInput();
		u32 down = hidKeysDown();
		u32 rep = hidKeysDownRepeat();
		int total = tab_item_count(tab);

		if (down & KEY_START) {
			if (try_boot_linux(app)) {
				running = false;
				break;
			}
			dirty = true;
		} else if (down & KEY_B) {
			running = false;
			break;
		} else if (down & KEY_L) {
			tab = (L3dsMenuTab)(((int)tab + L3DS_TAB_COUNT - 1) % L3DS_TAB_COUNT);
			selected = 0; scroll = 0; dirty = true;
		} else if (down & KEY_R) {
			tab = (L3dsMenuTab)(((int)tab + 1) % L3DS_TAB_COUNT);
			selected = 0; scroll = 0; dirty = true;
		} else if (rep & (KEY_DUP | KEY_CPAD_UP)) {
			if (selected > 0) selected--;
			else selected = total - 1;
			if (selected < scroll) scroll = selected;
			if (selected >= scroll + VISIBLE_ROWS) scroll = selected - VISIBLE_ROWS + 1;
			dirty = true;
		} else if (rep & (KEY_DDOWN | KEY_CPAD_DOWN)) {
			selected = (selected + 1) % total;
			if (selected < scroll) scroll = selected;
			if (selected >= scroll + VISIBLE_ROWS) scroll = selected - VISIBLE_ROWS + 1;
			dirty = true;
		} else if (down & (KEY_DLEFT | KEY_CPAD_LEFT)) {
			activate_item(app, tab, selected, -1);
			dirty = true;
		} else if (down & (KEY_DRIGHT | KEY_CPAD_RIGHT | KEY_A)) {
			activate_item(app, tab, selected, +1);
			dirty = true;
		} else if (down & KEY_X) {
			/* Quick shortcut on Country Code / Timezone rows: manual entry via swkbd */
			if (tab == L3DS_TAB_WIFI && selected == 5) {
				char cc[8] = {0};
				if (prompt_swkbd("2-letter country code (e.g. GB)",
						 app->settings.country, false, cc, sizeof(cc))) {
					if (cc[0] == '\0') {
						app->settings.country[0] = '\0';
					} else if (isalpha((unsigned char)cc[0]) &&
						   isalpha((unsigned char)cc[1])) {
						app->settings.country[0] = (char)toupper((unsigned char)cc[0]);
						app->settings.country[1] = (char)toupper((unsigned char)cc[1]);
						app->settings.country[2] = '\0';
					}
					char err[128];
					(void)l3ds_app_apply_all(app, false, err, sizeof(err));
					dirty = true;
				}
			} else if (tab == L3DS_TAB_BOOT && selected == 11) {
				char tz_in[64] = {0};
				if (prompt_swkbd("Timezone (UTC, UK, POSIX TZ, or IANA)",
						 app->settings.timezone, false, tz_in, sizeof(tz_in))) {
					l3ds_sanitize_timezone(tz_in, app->settings.timezone,
							       sizeof(app->settings.timezone));
					char err[128];
					(void)l3ds_app_apply_all(app, false, err, sizeof(err));
					set_toast(app, COL_EMERALD_LT, "Timezone saved.");
					dirty = true;
				}
			}
		} else if (down & KEY_TOUCH) {
			touchPosition tp;
			hidTouchRead(&tp);
			if (l3ds_rect_hit(k_btn_boot, tp.px, tp.py)) {
				if (try_boot_linux(app)) {
					running = false;
					break;
				}
				dirty = true;
			} else if (l3ds_rect_hit(k_btn_exit, tp.px, tp.py)) {
				running = false;
				break;
			} else {
				bool hit = false;
				for (int t = 0; t < L3DS_TAB_COUNT; t++) {
					if (l3ds_rect_hit(k_tab_rects[t], tp.px, tp.py)) {
						tab = (L3dsMenuTab)t;
						selected = 0; scroll = 0;
						dirty = true; hit = true;
						break;
					}
				}
				if (!hit && total > VISIBLE_ROWS && tp.px >= 304 &&
				    tp.py >= ROW_Y0 && tp.py < ROW_Y0 + VISIBLE_ROWS * ROW_STEP) {
					int half = ROW_Y0 + (VISIBLE_ROWS * ROW_STEP) / 2;
					if (tp.py < half && scroll > 0) scroll--;
					else if (tp.py >= half && scroll + VISIBLE_ROWS < total) scroll++;
					if (selected < scroll) selected = scroll;
					if (selected >= scroll + VISIBLE_ROWS) selected = scroll + VISIBLE_ROWS - 1;
					dirty = true; hit = true;
				}
				if (!hit) {
					for (int v = 0; v < VISIBLE_ROWS; v++) {
						int idx = scroll + v;
						if (idx >= total) break;
						L3dsRect rr = { ROW_X, ROW_Y0 + v * ROW_STEP, ROW_W, ROW_H };
						if (l3ds_rect_hit(rr, tp.px, tp.py)) {
							selected = idx;
							activate_item(app, tab, idx, +1);
							dirty = true;
							break;
						}
					}
				}
			}
		}

		if (running && dirty) {
			L3dsSurface top, bot;
			get_surfaces(&top, &bot);
			l3ds_ui_render_main(app, tab, selected, scroll, &top, &bot);
			present();
			dirty = false;
		} else if (running) {
			gspWaitForVBlank();
		}
	}

	aptUnhook(&hook);
}
#endif
