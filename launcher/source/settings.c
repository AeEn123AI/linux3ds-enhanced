/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "settings.h"
#include "crypto_util.h"
#include "sd_install.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

void l3ds_settings_defaults(L3dsSettings *s)
{
	if (!s)
		return;
	l3ds_memzero(s, sizeof(*s));
	s->wifi_slot = L3DS_SLOT_SEL_ALL;
	s->manual.security = L3DS_SEC_WPA2_AES;
	s->country[0] = '\0';
	s->scan_only = false;
	s->apply_static_ip = true;
	s->apply_proxy = true;
	s->distro = L3DS_DISTRO_MINIMAL;
	s->boot_mode = L3DS_BOOT_AUTO_WIFI;
	s->shell_wifi = true;
	s->log_level = 6;
	s->wifi_debug = 1;
	s->redact_scan = true;
	s->cmdline_extra[0] = '\0';
	s->console_font = L3DS_FONT_DEFAULT;
	s->bottom_mode = L3DS_BOTTOM_OSK;
	s->ui_mode = L3DS_UI_CONSOLE;
	s->brightness = 0; /* keep Horizon brightness */
	snprintf(s->timezone, sizeof(s->timezone), "UTC");
	s->ntp_enable = true;
	s->ssh_enable = true;
	s->root_password[0] = '\0';
	s->setup_completed = false;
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

static void parse_kv_file(const char *path, bool is_config_txt, L3dsSettings *s)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return;
	char line[384];
	while (fgets(line, sizeof(line), f)) {
		char *p = trim_ws(line);
		if (*p == '\0' || *p == '#' || *p == ';' || *p == '[')
			continue;
		char *eq = strchr(p, '=');
		if (!eq)
			continue;
		*eq = '\0';
		char *k = trim_ws(p);
		char *v = trim_ws(eq + 1);
		if (is_config_txt) {
			/* Match common.sh inline comment stripping */
			char *hash = strchr(v, '#');
			if (hash) {
				*hash = '\0';
				v = trim_ws(v);
			}
			size_t vl = strlen(v);
			if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') {
				v[vl - 1] = '\0';
				v++;
			}
		}

		if (strcasecmp(k, "wifi_slot") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv <= L3DS_SLOT_SEL_MANUAL)
				s->wifi_slot = (L3dsWifiSlotSelection)iv;
		} else if (strcasecmp(k, "manual_ssid") == 0) {
			snprintf(s->manual.ssid, sizeof(s->manual.ssid), "%s", v);
		} else if (strcasecmp(k, "manual_security") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv <= 7)
				s->manual.security = (uint8_t)iv;
		} else if (strcasecmp(k, "country") == 0) {
			if (isalpha((unsigned char)v[0]) && isalpha((unsigned char)v[1]) &&
			    v[2] == '\0') {
				s->country[0] = (char)toupper((unsigned char)v[0]);
				s->country[1] = (char)toupper((unsigned char)v[1]);
				s->country[2] = '\0';
			} else if (v[0] == '\0') {
				s->country[0] = '\0';
			}
		} else if (strcasecmp(k, "scan_only") == 0) {
			s->scan_only = (atoi(v) != 0);
		} else if (strcasecmp(k, "apply_static_ip") == 0) {
			s->apply_static_ip = (atoi(v) != 0);
		} else if (strcasecmp(k, "apply_proxy") == 0) {
			s->apply_proxy = (atoi(v) != 0);
		} else if (strcasecmp(k, "distro") == 0) {
			s->distro = l3ds_distro_parse(v);
		} else if (is_config_txt && strcasecmp(k, "ALPINE_PROFILE") == 0) {
			/* Legacy key from older builds: safely ignored; Alpine always
			 * boots to shell and installs desktops via l3ds-desktop. */
		} else if (strcasecmp(k, "boot_mode") == 0) {
			s->boot_mode = (strcasecmp(v, "shell") == 0 || atoi(v) == 1)
					       ? L3DS_BOOT_SHELL_ONLY
					       : L3DS_BOOT_AUTO_WIFI;
		} else if (strcasecmp(k, "AUTO_TEST") == 0) {
			s->boot_mode = (atoi(v) == 0) ? L3DS_BOOT_SHELL_ONLY
						      : L3DS_BOOT_AUTO_WIFI;
		} else if (strcasecmp(k, "shell_wifi") == 0) {
			s->shell_wifi = (atoi(v) != 0);
		} else if (strcasecmp(k, "log_level") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv <= 7)
				s->log_level = iv;
		} else if (strcasecmp(k, "wifi_debug") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv <= 3)
				s->wifi_debug = iv;
		} else if (strcasecmp(k, "redact_scan") == 0) {
			s->redact_scan = (atoi(v) != 0);
		} else if (strcasecmp(k, "cmdline_extra") == 0) {
			snprintf(s->cmdline_extra, sizeof(s->cmdline_extra), "%s", v);
		} else if (strcasecmp(k, "console_font") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv < L3DS_FONT_COUNT)
				s->console_font = (L3dsConsoleFont)iv;
		} else if (strcasecmp(k, "ui_mode") == 0) {
			s->ui_mode = l3ds_ui_parse(v);
		} else if (strcasecmp(k, "bottom_mode") == 0) {
			if (strcasecmp(v, "status") == 0 || atoi(v) == 1)
				s->bottom_mode = L3DS_BOTTOM_STATUS;
			else if (strcasecmp(v, "dim") == 0 || atoi(v) == 2)
				s->bottom_mode = L3DS_BOTTOM_DIM;
			else
				s->bottom_mode = L3DS_BOTTOM_OSK;
		} else if (strcasecmp(k, "brightness") == 0) {
			int iv = atoi(v);
			if (iv >= 0 && iv <= 5)
				s->brightness = iv;
		} else if (strcasecmp(k, "timezone") == 0) {
			l3ds_sanitize_timezone(v, s->timezone, sizeof(s->timezone));
		} else if (strcasecmp(k, "ntp_enable") == 0) {
			s->ntp_enable = (atoi(v) != 0);
		} else if (strcasecmp(k, "ssh_enable") == 0) {
			s->ssh_enable = (atoi(v) != 0);
		} else if (is_config_txt && strcasecmp(k, "ROOT_PASSWORD") == 0) {
			snprintf(s->root_password, sizeof(s->root_password), "%s", v);
		} else if (strcasecmp(k, "setup_completed") == 0) {
			s->setup_completed = (atoi(v) != 0);
		}
	}
	l3ds_memzero(line, sizeof(line));
	fclose(f);
}

int l3ds_settings_load(L3dsSettings *s, const char *ini_path,
		       const char *config_txt_path)
{
	if (!s)
		return -1;
	l3ds_settings_defaults(s);
	/* Load config.txt first (captures manual PC edits + ROOT_PASSWORD), then
	 * overlay launcher.ini (authoritative for launcher-specific options). */
	if (config_txt_path && *config_txt_path)
		parse_kv_file(config_txt_path, true, s);
	if (ini_path && *ini_path)
		parse_kv_file(ini_path, false, s);
	return 0;
}

int l3ds_settings_save_ini(const L3dsSettings *s, const char *ini_path)
{
	if (!s || !ini_path)
		return -1;
	/* Note: WiFi passwords and ROOT_PASSWORD are NOT stored in launcher.ini
	 * (they stay strictly in wpa_supplicant.conf and config.txt). */
	char buf[2048];
	int n = snprintf(
		buf, sizeof(buf),
		"# Linux 3DS launcher settings (safe to share; contains no passwords)\n"
		"[wifi]\n"
		"wifi_slot=%d\n"
		"manual_ssid=%s\n"
		"manual_security=%u\n"
		"country=%s\n"
		"scan_only=%d\n"
		"apply_static_ip=%d\n"
		"apply_proxy=%d\n"
		"\n"
		"[boot]\n"
		"distro=%s\n"
		"boot_mode=%s\n"
		"shell_wifi=%d\n"
		"log_level=%d\n"
		"wifi_debug=%d\n"
		"redact_scan=%d\n"
		"cmdline_extra=%s\n"
		"\n"
		"[screen]\n"
		"ui_mode=%s\n"
		"console_font=%d\n"
		"bottom_mode=%s\n"
		"brightness=%d\n"
		"\n"
		"[clock]\n"
		"timezone=%s\n"
		"ntp_enable=%d\n"
		"\n"
		"[ssh]\n"
		"ssh_enable=%d\n"
		"\n"
		"[meta]\n"
		"setup_completed=%d\n",
		(int)s->wifi_slot,
		s->manual.ssid,
		(unsigned)s->manual.security,
		s->country,
		s->scan_only ? 1 : 0,
		s->apply_static_ip ? 1 : 0,
		s->apply_proxy ? 1 : 0,
		l3ds_distro_info(s->distro)->ini_key,
		s->boot_mode == L3DS_BOOT_SHELL_ONLY ? "shell" : "wifi-test",
		s->shell_wifi ? 1 : 0,
		s->log_level,
		s->wifi_debug,
		s->redact_scan ? 1 : 0,
		s->cmdline_extra,
		l3ds_ui_cfgval(s->ui_mode),
		(int)s->console_font,
		l3ds_bottom_cfgval(s->bottom_mode),
		s->brightness,
		s->timezone[0] ? s->timezone : "UTC",
		s->ntp_enable ? 1 : 0,
		s->ssh_enable ? 1 : 0,
		s->setup_completed ? 1 : 0);
	if (n < 0 || (size_t)n >= sizeof(buf))
		return -1;
	return l3ds_write_file_atomic(ini_path, buf, (size_t)n, NULL, 0);
}

int l3ds_settings_export_config_txt(const L3dsSettings *s,
				    const L3dsWifiImport *imp,
				    const char *config_txt_path)
{
	if (!s || !config_txt_path)
		return -1;
	(void)imp;
	/* Sanitize ROOT_PASSWORD against '#' or newlines (per config.txt rule) */
	char safe_pw[65];
	size_t pi = 0;
	for (size_t i = 0; s->root_password[i] && pi < 64; i++) {
		char c = s->root_password[i];
		if (c == '#' || c == '\r' || c == '\n')
			continue;
		safe_pw[pi++] = c;
	}
	safe_pw[pi] = '\0';

	char safe_tz[64];
	l3ds_sanitize_timezone(s->timezone, safe_tz, sizeof(safe_tz));

	char buf[3072];
	const L3dsDistroInfo *di = l3ds_distro_info(s->distro);
	int n = snprintf(
		buf, sizeof(buf),
		"# linux3ds-enhanced settings (managed by the linux3ds-enhanced launcher, editable on PC).\n"
		"# One KEY=VALUE per line. Do not share if ROOT_PASSWORD is set.\n"
		"\n"
		"# Root filesystem distro: minimal (built-in initramfs, offline) or alpine (ext4 image)\n"
		"DISTRO=%s\n"
		"ALPINE_IMG=%s\n"
		"\n"
		"# Run the WiFi test automatically at boot (1) or boot straight to shell (0)\n"
		"AUTO_TEST=%d\n"
		"\n"
		"# When AUTO_TEST=0 (shell mode), connect WiFi quietly in the background (1/0)\n"
		"SHELL_WIFI=%d\n"
		"\n"
		"# Driver debug output in the logs: 0 off, 1 normal, 2 more, 3 everything\n"
		"WIFI_DEBUG=%d\n"
		"\n"
		"# Kernel console log level (0..7)\n"
		"LOG_LEVEL=%d\n"
		"\n"
		"# 1 = only scan for networks, do not try to connect\n"
		"SCAN_ONLY=%d\n"
		"\n"
		"# 1 = hide other networks' SSIDs and full MACs in logs\n"
		"REDACT_SCAN=%d\n"
		"\n"
		"# Two-letter country code for regulatory domain (e.g. GB). Empty = world.\n"
		"COUNTRY=%s\n"
		"\n"
		"# Apply per-SSID static IP/DNS/MTU and proxy from /linux/net_profiles.conf\n"
		"APPLY_STATIC_IP=%d\n"
		"APPLY_PROXY=%d\n"
		"\n"
		"# Start screen: console (text + keyboard) or browser (NetSurf)\n"
		"UI_MODE=%s\n"
		"\n"
		"# Bottom screen mode: osk, status, dim\n"
		"BOTTOM_MODE=%s\n"
		"\n"
		"# Timezone (Linux keeps UTC internally; default UTC).\n"
		"# Accepts aliases (UTC, UK, CET, US/Eastern, US/Pacific, Japan), POSIX TZ\n"
		"# strings (e.g. GMT0BST,M3.5.0/1,M10.5.0), or IANA names with tzdata.\n"
		"TIMEZONE=%s\n"
		"\n"
		"# Sync clock over NTP automatically once WiFi is up (1 = on, 0 = off)\n"
		"NTP_ENABLE=%d\n"
		"\n"
		"# Start Dropbear SSH server on port 22 (1 = on, 0 = off)\n"
		"SSH_ENABLE=%d\n"
		"\n"
		"# Optional password for ssh root@<ip> (do not use '#')\n"
		"ROOT_PASSWORD=%s\n",
		di->config_distro,
		L3DS_ALPINE_IMG_REL,
		s->boot_mode == L3DS_BOOT_AUTO_WIFI ? 1 : 0,
		s->shell_wifi ? 1 : 0,
		s->wifi_debug,
		s->log_level,
		s->scan_only ? 1 : 0,
		s->redact_scan ? 1 : 0,
		s->country,
		s->apply_static_ip ? 1 : 0,
		s->apply_proxy ? 1 : 0,
		l3ds_ui_cfgval(s->ui_mode),
		l3ds_bottom_cfgval(s->bottom_mode),
		safe_tz,
		s->ntp_enable ? 1 : 0,
		s->ssh_enable ? 1 : 0,
		safe_pw);
	l3ds_memzero(safe_pw, sizeof(safe_pw));
	if (n < 0 || (size_t)n >= sizeof(buf)) {
		l3ds_memzero(buf, sizeof(buf));
		return -1;
	}
	int rc = l3ds_write_file_atomic(config_txt_path, buf, (size_t)n, NULL, 0);
	l3ds_memzero(buf, sizeof(buf));
	return rc;
}

const char *l3ds_font_label(L3dsConsoleFont f)
{
	switch (f) {
	case L3DS_FONT_MINI4X6:  return "Mini 4x6 (dense)";
	case L3DS_FONT_VGA8X8:   return "VGA 8x8 (compact)";
	case L3DS_FONT_TER16X32: return "Large 16x32";
	default:                 return "Kernel default";
	}
}

const char *l3ds_font_bootarg(L3dsConsoleFont f)
{
	switch (f) {
	case L3DS_FONT_MINI4X6:  return "MINI4x6";
	case L3DS_FONT_VGA8X8:   return "VGA8x8";
	case L3DS_FONT_TER16X32: return "TER16x32";
	default:                 return "";
	}
}

const char *l3ds_bottom_label(L3dsBottomMode m)
{
	switch (m) {
	case L3DS_BOTTOM_STATUS: return "Status banner";
	case L3DS_BOTTOM_DIM:    return "Dim / quiet";
	default:                 return "Touch keyboard";
	}
}

const char *l3ds_ui_label(L3dsUiMode m)
{
	switch (m) {
	case L3DS_UI_BROWSER: return "Web browser";
	case L3DS_UI_XFCE:    return "Desktop (XFCE)";
	case L3DS_UI_ICEWM:   return "Desktop (IceWM)";
	default:              return "Console";
	}
}

const char *l3ds_ui_cfgval(L3dsUiMode m)
{
	switch (m) {
	case L3DS_UI_BROWSER: return "browser";
	case L3DS_UI_XFCE:    return "xfce";
	case L3DS_UI_ICEWM:   return "icewm";
	default:              return "console";
	}
}

/* ini value -> mode ("desktop" = Xfce, numbers from older launchers) */
L3dsUiMode l3ds_ui_parse(const char *v)
{
	if (!v)
		return L3DS_UI_CONSOLE;
	if (strcasecmp(v, "browser") == 0 || strcmp(v, "1") == 0)
		return L3DS_UI_BROWSER;
	if (strcasecmp(v, "xfce") == 0 || strcasecmp(v, "desktop") == 0 || strcmp(v, "2") == 0)
		return L3DS_UI_XFCE;
	if (strcasecmp(v, "icewm") == 0 || strcmp(v, "3") == 0)
		return L3DS_UI_ICEWM;
	return L3DS_UI_CONSOLE;
}

bool l3ds_ui_is_desktop(L3dsUiMode m)
{
	return m == L3DS_UI_XFCE || m == L3DS_UI_ICEWM;
}

const char *l3ds_bottom_cfgval(L3dsBottomMode m)
{
	switch (m) {
	case L3DS_BOTTOM_STATUS: return "status";
	case L3DS_BOTTOM_DIM:    return "dim";
	default:                 return "osk";
	}
}

const char *l3ds_slot_sel_label(L3dsWifiSlotSelection sel)
{
	switch (sel) {
	case L3DS_SLOT_SEL_ALL:    return "Auto (all slots)";
	case L3DS_SLOT_SEL_SLOT1:  return "3DS Slot 1 only";
	case L3DS_SLOT_SEL_SLOT2:  return "3DS Slot 2 only";
	case L3DS_SLOT_SEL_SLOT3:  return "3DS Slot 3 only";
	case L3DS_SLOT_SEL_MANUAL: return "Manual SSID/key";
	default:                   return "Auto (all slots)";
	}
}

void l3ds_sanitize_timezone(const char *in, char *out, size_t cap)
{
	if (!out || cap == 0)
		return;
	if (!in) {
		snprintf(out, cap, "UTC");
		return;
	}
	while (*in && isspace((unsigned char)*in))
		in++;
	size_t o = 0;
	for (const char *p = in; *p && o + 1 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '_' || c == '+' || c == '-' ||
		    c == ':' || c == '/' || c == '.' || c == ',')
			out[o++] = (char)c;
	}
	out[o] = '\0';
	if (o == 0 || out[0] == '/' || strstr(out, "..") != NULL)
		snprintf(out, cap, "UTC");
}

const char *l3ds_tz_display_label(const char *tz)
{
	if (!tz || !*tz || strcasecmp(tz, "UTC") == 0)
		return "UTC";
	if (strcmp(tz, "GMT0BST,M3.5.0/1,M10.5.0") == 0 ||
	    strcasecmp(tz, "UK") == 0 || strcasecmp(tz, "Europe/London") == 0)
		return "UK (GMT/BST)";
	if (strcmp(tz, "CET-1CEST,M3.5.0,M10.5.0/3") == 0 ||
	    strcasecmp(tz, "CET") == 0)
		return "Europe (CET)";
	if (strcmp(tz, "EST5EDT,M3.2.0,M11.1.0") == 0 ||
	    strcasecmp(tz, "US/Eastern") == 0)
		return "US Eastern";
	if (strcmp(tz, "CST6CDT,M3.2.0,M11.1.0") == 0 ||
	    strcasecmp(tz, "US/Central") == 0)
		return "US Central";
	if (strcmp(tz, "MST7MDT,M3.2.0,M11.1.0") == 0 ||
	    strcasecmp(tz, "US/Mountain") == 0)
		return "US Mountain";
	if (strcmp(tz, "PST8PDT,M3.2.0,M11.1.0") == 0 ||
	    strcasecmp(tz, "US/Pacific") == 0)
		return "US Pacific";
	if (strcmp(tz, "JST-9") == 0 || strcasecmp(tz, "Japan") == 0 ||
	    strcasecmp(tz, "Asia/Tokyo") == 0)
		return "Japan (JST)";
	if (strcmp(tz, "AEST-10AEDT,M10.1.0,M4.1.0/3") == 0 ||
	    strcasecmp(tz, "Australia/Sydney") == 0)
		return "Sydney (AEST)";
	return tz;
}

void l3ds_read_last_boot(const char *sd_linux_dir, L3dsLastBootInfo *out)
{
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!sd_linux_dir || !*sd_linux_dir)
		return;

	char latest_path[300];
	snprintf(latest_path, sizeof(latest_path), "%s/logs/latest.txt", sd_linux_dir);
	FILE *f = fopen(latest_path, "rb");
	if (f) {
		char raw[128] = {0};
		if (fgets(raw, sizeof(raw), f)) {
			char *t = trim_ws(raw);
			const char *slash = strrchr(t, '/');
			const char *base = slash ? slash + 1 : t;
			if (*base && strstr(base, "..") == NULL)
				snprintf(out->dir_name, sizeof(out->dir_name), "%s", base);
		}
		fclose(f);
	}

	/* Fallback: scan /linux/logs/ for highest numbered subdirectory */
	if (out->dir_name[0] == '\0') {
		char logs_dir[280];
		snprintf(logs_dir, sizeof(logs_dir), "%s/logs", sd_linux_dir);
		DIR *d = opendir(logs_dir);
		if (d) {
			int best = -1;
			struct dirent *ent;
			while ((ent = readdir(d)) != NULL) {
				if (isdigit((unsigned char)ent->d_name[0])) {
					int num = atoi(ent->d_name);
					if (num > best) {
						best = num;
						snprintf(out->dir_name, sizeof(out->dir_name),
							 "%.31s", ent->d_name);
					}
				}
			}
			closedir(d);
		}
	}

	if (out->dir_name[0] == '\0')
		return;

	snprintf(out->dir_path, sizeof(out->dir_path), "%s/logs/%s",
		 sd_linux_dir, out->dir_name);
	out->found = true;

	char sum_path[320];
	snprintf(sum_path, sizeof(sum_path), "%s/summary.txt", out->dir_path);
	f = fopen(sum_path, "rb");
	if (!f)
		return;

	size_t spos = 0;
	char line[192];
	while (fgets(line, sizeof(line), f)) {
		char red[192];
		l3ds_redact_secrets(line, red, sizeof(red));
		char *t = trim_ws(red);
		if (!*t)
			continue;
		if (spos + strlen(t) + 2 < sizeof(out->summary)) {
			memcpy(out->summary + spos, t, strlen(t));
			spos += strlen(t);
			out->summary[spos++] = '\n';
			out->summary[spos] = '\0';
		}
		if (strncmp(t, "dhcp=", 5) == 0 && strcmp(t + 5, "failed") != 0)
			snprintf(out->last_ip, sizeof(out->last_ip), "%s", t + 5);
		else if (strncmp(t, "static_ip=", 10) == 0)
			snprintf(out->last_ip, sizeof(out->last_ip), "%s", t + 10);
		else if (strncmp(t, "sdio=", 5) == 0)
			snprintf(out->sdio, sizeof(out->sdio), "%s", t + 5);
		else if (strncmp(t, "firmware=", 9) == 0)
			snprintf(out->firmware, sizeof(out->firmware), "%s", t + 9);
		else if (strncmp(t, "wlan0=", 6) == 0)
			snprintf(out->wlan0, sizeof(out->wlan0), "%s", t + 6);
		else if (strncmp(t, "scan=", 5) == 0)
			snprintf(out->scan, sizeof(out->scan), "%s", t + 5);
		else if (strncmp(t, "assoc=", 6) == 0)
			snprintf(out->assoc, sizeof(out->assoc), "%s", t + 6);
		else if (strncmp(t, "ping_gw=", 8) == 0)
			snprintf(out->ping_gw, sizeof(out->ping_gw), "%s", t + 8);
		else if (strncmp(t, "http=", 5) == 0)
			snprintf(out->http, sizeof(out->http), "%s", t + 5);
	}
	fclose(f);
}

void l3ds_read_ssh_info(const char *sd_linux_dir, L3dsSshInfo *out)
{
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!sd_linux_dir || !*sd_linux_dir)
		return;

	char key_path[300];
	snprintf(key_path, sizeof(key_path), "%s/ssh/ed25519_host_key", sd_linux_dir);
	char hex[65];
	if (l3ds_sha256_file(key_path, hex, NULL) == 0) {
		out->has_host_key = true;
		snprintf(out->host_key_fp, sizeof(out->host_key_fp), "%.16s", hex);
	}

	char ak_path[300];
	snprintf(ak_path, sizeof(ak_path), "%s/authorized_keys", sd_linux_dir);
	FILE *f = fopen(ak_path, "rb");
	if (f) {
		char line[512];
		int count = 0;
		while (fgets(line, sizeof(line), f)) {
			char *t = trim_ws(line);
			if (*t && *t != '#')
				count++;
		}
		fclose(f);
		out->authorized_key_count = count;
		out->has_authorized_keys = (count > 0);
	}
}

void l3ds_launcher_log(const char *sd_linux_dir, const char *fmt, ...)
{
	if (!sd_linux_dir || !*sd_linux_dir)
		return;
	char dir[280], path[310];
	snprintf(dir, sizeof(dir), "%s/logs", sd_linux_dir);
	(void)l3ds_mkdir_p(dir);
	snprintf(path, sizeof(path), "%s/launcher.log", dir);

	char raw[384], clean[448];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(raw, sizeof(raw), fmt, ap);
	va_end(ap);

	l3ds_redact_secrets(raw, clean, sizeof(clean));
	l3ds_memzero(raw, sizeof(raw));

	FILE *f = fopen(path, "ab");
	if (f) {
		fprintf(f, "%s\n", clean);
		fflush(f);
		int fd = fileno(f);
		if (fd >= 0)
			(void)fsync(fd);
		fclose(f);
	}
}

int l3ds_read_log_redacted(const char *path, size_t max_bytes,
			   char **out_text, size_t *out_len)
{
	if (!path || !out_text || max_bytes < 64)
		return -1;
	*out_text = NULL;
	if (out_len) *out_len = 0;

	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	long fsz = ftell(f);
	if (fsz < 0) {
		fclose(f);
		return -1;
	}
	bool truncated = false;
	if ((size_t)fsz > max_bytes) {
		fseek(f, (long)((size_t)fsz - max_bytes), SEEK_SET);
		/* Skip partial first line */
		int c;
		while ((c = fgetc(f)) != EOF && c != '\n')
			;
		truncated = true;
	} else {
		fseek(f, 0, SEEK_SET);
	}

	size_t cap = max_bytes + 512u;
	char *buf = (char *)malloc(cap);
	if (!buf) {
		fclose(f);
		return -1;
	}
	size_t pos = 0;
	if (truncated) {
		int h = snprintf(buf, cap, "... (showing last %u KB) ...\n",
				 (unsigned)(max_bytes / 1024u));
		if (h > 0) pos = (size_t)h;
	}

	char line[512], clean[560];
	while (fgets(line, sizeof(line), f)) {
		l3ds_redact_secrets(line, clean, sizeof(clean));
		size_t n = strlen(clean);
		if (pos + n + 1 >= cap)
			break;
		memcpy(buf + pos, clean, n);
		pos += n;
	}
	l3ds_memzero(line, sizeof(line));
	fclose(f);

	buf[pos] = '\0';
	*out_text = buf;
	if (out_len) *out_len = pos;
	return 0;
}
