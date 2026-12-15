/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_UI_H
#define L3DS_UI_H

#include "distro.h"
#include "luma_launch.h"
#include "nwm_fw.h"
#include "settings.h"
#include "wifi_cfg.h"

#include <stdbool.h>
#include <stdint.h>

#define L3DS_TOP_W 400
#define L3DS_BOT_W 320
#define L3DS_SCR_H 240

/* RGB888 packed as 0xRRGGBB */
typedef uint32_t L3dsColor;

/* Seamless (HOME Menu) boot is not confirmed working on hardware yet.
 * While 0, the BOOT LINUX button and the boot screen say so and point to
 * the Luma chainloader (hold START at power-on). Set to 1 once Alfie has
 * confirmed it on his console. */
#ifndef L3DS_SEAMLESS_WORKING
#define L3DS_SEAMLESS_WORKING 0
#endif

#define COL_BG_TOP      0x0B1120u
#define COL_BG_BOT      0x111A2Eu
#define COL_HEADER      0x0F172Au
#define COL_CARD        0x1E293Bu
#define COL_CARD_ALT    0x172033u
#define COL_BORDER      0x334155u
#define COL_ROW_SEL     0x1E3A5Fu
#define COL_ROW_SEL_BDR 0x38BDF8u
#define COL_TEXT        0xF8FAFCu
#define COL_TEXT_SUB    0xCBD5E1u
#define COL_TEXT_MUTED  0x94A3B8u
#define COL_EMERALD     0x10B981u
#define COL_EMERALD_DK  0x065F46u
#define COL_EMERALD_BG  0x064E3Bu
#define COL_EMERALD_LT  0x34D399u
#define COL_SKY         0x38BDF8u
#define COL_SKY_BG      0x0C4A6Eu
#define COL_AMBER       0xFBBF24u
#define COL_AMBER_BG    0x451A03u
#define COL_RED         0xF87171u
#define COL_RED_BG      0x450A0Au
#define COL_RED_BTN     0x991B1Bu
#define COL_SLATE_BTN   0x334155u

typedef struct {
	uint8_t *fb;
	int w;
	int h;
} L3dsSurface;

typedef struct {
	int x, y, w, h;
} L3dsRect;

static inline bool l3ds_rect_hit(L3dsRect r, int px, int py)
{
	return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h;
}

typedef enum {
	L3DS_FONT_SM = 0,
	L3DS_FONT_MD = 1,
	L3DS_FONT_LG = 2,
} L3dsFontSize;

/* Low-level framebuffer drawing primitives (3DS BGR8 column-major format). */
void ui_fill_gradient_v(L3dsSurface *s, L3dsColor top, L3dsColor bot);
void ui_fill_rect(L3dsSurface *s, int x, int y, int w, int h, L3dsColor col);
void ui_draw_image4(L3dsSurface *s, int x, int y, int w, int h, const uint32_t *px);
void ui_fill_round_rect(L3dsSurface *s, int x, int y, int w, int h, int rad,
			L3dsColor fill, L3dsColor border);
void ui_draw_hline(L3dsSurface *s, int x, int y, int w, L3dsColor col);
void ui_draw_badge(L3dsSurface *s, int x, int y, const char *text,
		   L3dsColor bg, L3dsColor fg, L3dsColor border);
int  ui_text_width(L3dsFontSize sz, const char *text);
void ui_draw_text(L3dsSurface *s, int x, int y, L3dsFontSize sz,
		  L3dsColor col, const char *text);
void ui_draw_text_clip(L3dsSurface *s, int x, int y, int max_w,
		       L3dsFontSize sz, L3dsColor col, const char *text);
int  ui_draw_text_wrapped(L3dsSurface *s, int x, int y, int max_w, int max_lines,
			  int line_h, L3dsFontSize sz, L3dsColor col,
			  const char *text);
void ui_draw_wifi_icon(L3dsSurface *s, int cx, int cy, L3dsColor col);
void ui_draw_progress_bar(L3dsSurface *s, int x, int y, int w, int h,
			  int done, int total, L3dsColor fill);

/* Shared application state passed into UI loop. */
typedef struct {
	bool is_new3ds;
	char model_name[24];
	char romfs_root[64];
	char sd_root[64];
	char linux_dir[96];
	char luma_dir[96];
	char ini_path[128];
	char config_txt_path[128];
	char wpa_conf_path[128];
	char net_profiles_path[128];
	char nwm_path[128];

	bool sd_files_ok;
	char bundle_version[64];
	bool agb_recovered_on_start;
	bool agb_has_backup;
	bool agb_is_ours;
	bool has_wpa_conf;

	L3dsSettings settings;
	L3dsWifiImport wifi;
	L3dsNwmInfo nwm;
	L3dsLumaStatus luma;
	L3dsLastBootInfo last_boot;
	L3dsSshInfo ssh;
	L3dsAlpineStatus alpine;
	uint64_t sd_free_bytes;
	uint64_t sd_total_bytes;

	char base_bootargs[384];
	char toast[128];
	L3dsColor toast_color;
	uint64_t toast_until_ms;
} L3dsAppState;

typedef enum {
	L3DS_TAB_WIFI = 0,
	L3DS_TAB_BOOT = 1,
	L3DS_TAB_SSH  = 2,
	L3DS_TAB_TOOLS = 3,
	L3DS_TAB_COUNT = 4,
} L3dsMenuTab;

/* Refresh cached status fields (SD bundle, NWM, Luma, last boot, SSH, agb.firm). */
void l3ds_app_refresh_status(L3dsAppState *app);

/* Sync settings -> launcher.ini, config.txt, wpa_supplicant.conf, net_profiles.conf,
 * and patched DTB /chosen/bootargs on SD. */
int l3ds_app_apply_all(L3dsAppState *app, bool write_wpa, char *err, size_t err_cap);

/* Run interactive UI main loop (returns when user exits or firmlaunches). */
void l3ds_ui_run(L3dsAppState *app);

/* Run first-run or manual full auto-setup with live progress rendering. */
void l3ds_ui_run_auto_setup(L3dsAppState *app, bool force_files, bool force_nwm);

/* Open the interactive Distro Picker (Minimal offline vs Alpine armhf HTTPS). */
void l3ds_ui_pick_distro(L3dsAppState *app, bool first_run);

/* Expose pure rendering entrypoints (also useful for diagnostics). */
void l3ds_ui_render_main(const L3dsAppState *app, L3dsMenuTab tab,
			 int selected, int scroll,
			 L3dsSurface *top, L3dsSurface *bot);
void l3ds_ui_render_distro_picker(const L3dsAppState *app, int selected,
				  bool first_run,
				  L3dsSurface *top, L3dsSurface *bot);

#endif
