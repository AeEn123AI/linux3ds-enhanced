/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_SETTINGS_H
#define L3DS_SETTINGS_H

#include "distro.h"
#include "wifi_cfg.h"

#include <stdbool.h>
#include <stddef.h>

#define L3DS_LAUNCHER_VERSION "0.4.2"

typedef enum {
	L3DS_BOOT_AUTO_WIFI = 0,   /* AUTO_TEST=1: run wifi-test automatically */
	L3DS_BOOT_SHELL_ONLY = 1,  /* AUTO_TEST=0: straight to TTY shell */
} L3dsBootMode;

typedef enum {
	L3DS_FONT_DEFAULT = 0,
	L3DS_FONT_MINI4X6,
	L3DS_FONT_VGA8X8,
	L3DS_FONT_TER16X32,
	L3DS_FONT_COUNT
} L3dsConsoleFont;

typedef enum {
	L3DS_BOTTOM_OSK = 0,       /* Userspace touch keyboard (ctr-osk) */
	L3DS_BOTTOM_STATUS,        /* Show status info hint on bottom screen */
	L3DS_BOTTOM_DIM,           /* Dim/blank bottom screen during boot */
	L3DS_BOTTOM_COUNT
} L3dsBottomMode;

typedef enum {
	L3DS_UI_CONSOLE = 0,       /* text console + touch keyboard */
	L3DS_UI_BROWSER,           /* NetSurf web browser on the top screen */
	L3DS_UI_XFCE,              /* Xfce desktop (New 3DS only) */
	L3DS_UI_ICEWM,             /* IceWM desktop (New 3DS only) */
	L3DS_UI_COUNT
} L3dsUiMode;

typedef struct {
	/* WiFi */
	L3dsWifiSlotSelection wifi_slot;
	L3dsWifiManual manual;
	char country[4];           /* "" = world / auto, else 2-letter e.g. "GB" */
	bool scan_only;
	bool apply_static_ip;
	bool apply_proxy;

	/* Boot & Kernel */
	L3dsDistroId distro;       /* Minimal (offline) or Alpine Linux (ext4) */
	L3dsBootMode boot_mode;
	bool shell_wifi;           /* SHELL_WIFI=1: quiet bg WiFi in shell mode */
	int log_level;             /* 0..7, default 6 */
	int wifi_debug;            /* 0..3, default 1 */
	bool redact_scan;          /* default true */
	char cmdline_extra[192];

	/* Screen */
	L3dsUiMode ui_mode;        /* UI_MODE=console|browser|xfce|icewm */
	L3dsConsoleFont console_font;
	L3dsBottomMode bottom_mode;
	int brightness;            /* 0 = keep Horizon level, 1..5 */

	/* Clock & Timezone */
	char timezone[64];         /* default "UTC"; POSIX TZ string, alias, or IANA */
	bool ntp_enable;           /* default true: sync NTP once WiFi is up */

	/* SSH */
	bool ssh_enable;           /* default true */
	char root_password[65];    /* stored in config.txt only, NEVER in launcher.log */

	/* Meta */
	bool setup_completed;
} L3dsSettings;

typedef struct {
	bool found;
	char dir_name[32];         /* e.g. "003" */
	char dir_path[256];        /* e.g. "sdmc:/linux/logs/003" */
	char summary[512];
	char last_ip[32];
	char sdio[32];
	char firmware[32];
	char wlan0[32];
	char scan[32];
	char assoc[32];
	char ping_gw[32];
	char http[32];
} L3dsLastBootInfo;

typedef struct {
	bool has_host_key;
	char host_key_fp[24];      /* first 16 hex chars of SHA-256 */
	bool has_authorized_keys;
	int authorized_key_count;
} L3dsSshInfo;

void l3ds_settings_defaults(L3dsSettings *s);
int l3ds_settings_load(L3dsSettings *s, const char *ini_path, const char *config_txt_path);
int l3ds_settings_save_ini(const L3dsSettings *s, const char *ini_path);
int l3ds_settings_export_config_txt(const L3dsSettings *s,
				    const L3dsWifiImport *imp,
				    const char *config_txt_path);

const char *l3ds_font_label(L3dsConsoleFont f);
const char *l3ds_font_bootarg(L3dsConsoleFont f);
const char *l3ds_bottom_label(L3dsBottomMode m);
const char *l3ds_ui_label(L3dsUiMode m);
const char *l3ds_ui_cfgval(L3dsUiMode m);
L3dsUiMode l3ds_ui_parse(const char *v);
bool l3ds_ui_is_desktop(L3dsUiMode m);
const char *l3ds_bottom_cfgval(L3dsBottomMode m);
const char *l3ds_slot_sel_label(L3dsWifiSlotSelection sel);
void l3ds_sanitize_timezone(const char *in, char *out, size_t cap);
const char *l3ds_tz_display_label(const char *tz);

void l3ds_read_last_boot(const char *sd_linux_dir, L3dsLastBootInfo *out);
void l3ds_read_ssh_info(const char *sd_linux_dir, L3dsSshInfo *out);

/* Append a sanitized, secret-redacted line to /linux/logs/launcher.log. */
void l3ds_launcher_log(const char *sd_linux_dir, const char *fmt, ...);

/* Read a log file (up to max_bytes, keeping the tail if larger) and apply
 * secret redaction line-by-line. Caller frees *out_text. */
int l3ds_read_log_redacted(const char *path, size_t max_bytes,
			   char **out_text, size_t *out_len);

#endif
