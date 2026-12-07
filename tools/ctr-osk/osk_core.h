/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-osk: lightweight userspace on-screen keyboard for Nintendo 3DS Linux.
 *
 * Logical surface is 320x240 landscape RGB888; ctr_osk.c blits it rotated 90 deg
 * clockwise into the 3DS bottom simple-framebuffer (240x320 physical portrait).
 */
#ifndef CTR_OSK_CORE_H
#define CTR_OSK_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define OSK_W 320
#define OSK_H 240

#define OSK_REPEAT_DELAY_MS    450u
#define OSK_REPEAT_INTERVAL_MS  90u
#define OSK_FLASH_MS           900u

typedef enum {
	OSK_PAGE_ABC = 0,
	OSK_PAGE_SYM = 1,
	OSK_PAGE_COUNT
} OskPage;

typedef enum {
	OSK_MODE_OSK = 0,    /* Full touch keyboard */
	OSK_MODE_STATUS = 1, /* Compact info card; tap screen to open keyboard */
	OSK_MODE_DIM = 2,    /* Blank black screen; hardware shortcuts still work */
	OSK_MODE_PAD = 3,    /* Trackpad: touches move the pointer (uinput mouse) */
} OskDisplayMode;

typedef enum {
	OSK_MOD_OFF = 0,
	OSK_MOD_ONESHOT = 1, /* Sticky for next key, then auto-release */
	OSK_MOD_LOCKED = 2,  /* Double-tapped: stays active until tapped again */
} OskModState;

typedef enum {
	OSK_ACT_KEY = 0,     /* Normal Linux KEY_* code (optional forced shift) */
	OSK_ACT_MOD_SHIFT,
	OSK_ACT_MOD_CTRL,
	OSK_ACT_MOD_ALT,
	OSK_ACT_PAGE_TOGGLE,
	OSK_ACT_CTRL_C,      /* One-tap Ctrl+C quick interrupt */
	OSK_ACT_PAD_TOGGLE,  /* Switch to the trackpad (only with osk_enable_pad) */
} OskAction;

typedef enum {
	OSK_STYLE_KEY = 0,   /* Regular alpha/digit key */
	OSK_STYLE_SPEC,      /* Special/modifier key */
	OSK_STYLE_ENTER,     /* Emerald-tinted Enter */
	OSK_STYLE_DANGER,    /* Subtle red-tinted ^C */
	OSK_STYLE_SPACE,     /* Spacebar */
} OskStyle;

typedef enum {
	OSK_ICON_NONE = 0,
	OSK_ICON_UP,
	OSK_ICON_DOWN,
	OSK_ICON_LEFT,
	OSK_ICON_RIGHT,
	OSK_ICON_BKSP,
} OskIcon;

typedef struct {
	int16_t x, y, w, h;
	uint16_t keycode;       /* Linux KEY_* */
	const char *label;      /* Normal label */
	const char *shift_lbl;  /* Shifted label on ABC page (NULL = same as label) */
	const char *sub_lbl;    /* Tiny top-right hint (optional) */
	uint8_t action;         /* OskAction */
	uint8_t style;          /* OskStyle */
	uint8_t icon;           /* OskIcon */
	bool force_shift;       /* Hold KEY_LEFTSHIFT around keycode (SYM page) */
	bool repeatable;        /* Auto-repeat when held (Bksp, Space, arrows, Del) */
} OskKey;

/* Callback invoked to emit Linux input events (type = EV_KEY / EV_SYN). */
typedef void (*OskEmitFn)(void *ctx, uint16_t type, uint16_t code, int32_t value);

typedef struct {
	OskDisplayMode mode;
	OskPage page;
	OskModState shift;
	OskModState ctrl;
	OskModState alt;

	/* Touch tracking (processed on EV_SYN SYN_REPORT) */
	bool touch_down;
	int32_t raw_x;
	int32_t raw_y;
	int32_t abs_min_x, abs_max_x;
	int32_t abs_min_y, abs_max_y;
	int pressed_idx;        /* -1 if none */
	uint64_t press_ms;
	uint64_t next_repeat_ms;
	bool did_repeat;

	/* Hardware button chord state (from hid_buttons, passive read) */
	bool hw_l_held;
	bool hw_select_held;
	bool hw_r_held;

	/* SELECT tap = keyboard <-> trackpad (only if another button was not
	 * pressed while SELECT was held, i.e. it was not a chord) */
	bool hw_select_chord;
	bool hw_start_held;

	/* Trackpad (OSK_MODE_PAD) */
	bool pad_enabled;
	int pad_zone;           /* OskPadZone of the current touch */
	int pad_last_x, pad_last_y;
	int pad_acc_x, pad_acc_y, pad_acc_s;
	int pad_moved;
	uint64_t pad_down_ms;
	OskEmitFn pemit;        /* pointer events (EV_REL / BTN_LEFT ...) */
	void *pemit_ctx;

	/* Brief status bar flash for chords/combos (e.g. "^C", "^D") */
	char flash_text[24];
	uint64_t flash_until_ms;

	/* Dirty flag: redraw ONLY when true */
	bool dirty;

	OskEmitFn emit;
	void *emit_ctx;
} OskState;

/* Framebuffer format descriptor for rotated blit (320x240 -> 240x320). */
typedef struct {
	uint32_t xres;          /* Physical width (240 on 3DS bottom LCD) */
	uint32_t yres;          /* Physical height (320 on 3DS bottom LCD) */
	uint32_t line_length;   /* Bytes per physical row */
	uint32_t bpp;           /* 16, 24, or 32 */
	uint32_t r_off, r_len;
	uint32_t g_off, g_len;
	uint32_t b_off, b_len;
} OskFbFmt;

void osk_init(OskState *st, OskDisplayMode mode, OskEmitFn emit, void *emit_ctx);
const OskKey *osk_page_keys(OskPage page, size_t *out_count);
int osk_hit_test(OskPage page, int x, int y);
void osk_map_touch(const OskState *st, int32_t rx, int32_t ry, int *out_x, int *out_y);

/* Feed touch frame committed at SYN_REPORT. */
void osk_touch_sync(OskState *st, bool down, int32_t rx, int32_t ry, uint64_t now_ms);

/* Feed passive EV_KEY event from 3DS hid_buttons. */
void osk_hw_button(OskState *st, uint16_t code, int32_t value, uint64_t now_ms);

/* Trackpad mode: pointer events go to emit (a uinput mouse). Adds a "Pad"
 * key to the ABC page and lets a SELECT tap switch keyboard <-> trackpad. */
void osk_enable_pad(OskState *st, OskEmitFn emit, void *emit_ctx);

/* Trackpad zones (logical 320x240 coordinates) */
typedef enum {
	OSK_PZ_NONE = 0,
	OSK_PZ_PAD,             /* drag = move, tap = left click */
	OSK_PZ_SCROLL,          /* right strip: drag = wheel */
	OSK_PZ_LEFT,            /* bottom buttons */
	OSK_PZ_RIGHT,
	OSK_PZ_KBD,
} OskPadZone;
#define OSK_PAD_TOP      26
#define OSK_PAD_BOTTOM  194     /* exclusive */
#define OSK_PAD_SCROLL_X 276    /* scroll strip from here to the right edge */
#define OSK_PAD_TAP_MS   300u
#define OSK_PAD_TAP_SLOP   6
#define OSK_PAD_SCROLL_STEP 14
OskPadZone osk_pad_zone(int x, int y);

/* Switch display mode at runtime (ctr-osk: SIGUSR1 = keyboard, SIGUSR2 = touchpad). */
void osk_set_mode(OskState *st, OskDisplayMode mode);

/* Process auto-repeat / flash expiry timers. Returns next poll timeout in ms (-1 = sleep forever). */
int osk_tick(OskState *st, uint64_t now_ms);

/* Fill list of all unique Linux KEY_* codes ctr-osk can emit (for uinput UI_SET_KEYBIT). */
size_t osk_all_keycodes(uint16_t *out, size_t cap);

/* Render logical 320x240 RGB888 buffer (size OSK_W * OSK_H * 3). Clears st->dirty. */
void osk_render_rgb(OskState *st, uint8_t *rgb, uint64_t now_ms);

/* Blit 320x240 RGB888 buffer rotated 90 deg CW into 3DS 240x320 physical framebuffer. */
void osk_blit_rotated(const uint8_t *rgb, uint8_t *fb, const OskFbFmt *fmt);

/* Write logical 320x240 RGB888 buffer as binary PPM (P6) for host preview/testing. */
int osk_write_ppm(const char *path, const uint8_t *rgb);

#endif /* CTR_OSK_CORE_H */
