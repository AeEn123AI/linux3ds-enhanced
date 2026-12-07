/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "osk_core.h"
#include "osk_font.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

/* --------------------------------------------------------------------------
 * Layout tables (logical 320x240 landscape, x = 2..318, 2 px gaps).
 * Every letter on ABC is a uniform 26x41 px target.
 * Modifier & navigation anchors (Esc, Bksp, Ent, Ctrl, Alt, SYM/ABC, arrows)
 * share identical coordinates across both pages.
 * -------------------------------------------------------------------------- */
#define R0_Y  21
#define R0_H  39
#define R1_Y  63
#define R1_H  41
#define R2_Y 107
#define R2_H  41
#define R3_Y 151
#define R3_H  41
#define R4_Y 195
#define R4_H  42

#define K_CHAR(x, y, w, h, code, lbl, slbl, sub) \
	{ (x), (y), (w), (h), (code), (lbl), (slbl), (sub), \
	  OSK_ACT_KEY, OSK_STYLE_KEY, OSK_ICON_NONE, false, false }

#define K_SYM(x, y, w, h, code, lbl, fshf) \
	{ (x), (y), (w), (h), (code), (lbl), NULL, NULL, \
	  OSK_ACT_KEY, OSK_STYLE_KEY, OSK_ICON_NONE, (fshf), false }

#define K_SPEC(x, y, w, h, code, lbl, act, sty, ico, rep) \
	{ (x), (y), (w), (h), (code), (lbl), NULL, NULL, \
	  (act), (sty), (ico), false, (rep) }

static const OskKey k_page_abc[] = {
	/* Row 0: Esc(28) + 1..0(10x23) + Bksp(36) => 294 + 22 = 316 */
	K_SPEC(  2, R0_Y, 28, R0_H, KEY_ESC, "Esc", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_CHAR( 32, R0_Y, 23, R0_H, KEY_1,   "1",   "!", "!"),
	K_CHAR( 57, R0_Y, 23, R0_H, KEY_2,   "2",   "@", "@"),
	K_CHAR( 82, R0_Y, 23, R0_H, KEY_3,   "3",   "#", "#"),
	K_CHAR(107, R0_Y, 23, R0_H, KEY_4,   "4",   "$", "$"),
	K_CHAR(132, R0_Y, 23, R0_H, KEY_5,   "5",   "%", "%"),
	K_CHAR(157, R0_Y, 23, R0_H, KEY_6,   "6",   "^", "^"),
	K_CHAR(182, R0_Y, 23, R0_H, KEY_7,   "7",   "&", "&"),
	K_CHAR(207, R0_Y, 23, R0_H, KEY_8,   "8",   "*", "*"),
	K_CHAR(232, R0_Y, 23, R0_H, KEY_9,   "9",   "(", "("),
	K_CHAR(257, R0_Y, 23, R0_H, KEY_0,   "0",   ")", ")"),
	K_SPEC(282, R0_Y, 36, R0_H, KEY_BACKSPACE, "Bksp", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_BKSP, true),

	/* Row 1: Tab(36) + q..p(10x26) => 296 + 20 = 316 */
	K_SPEC(  2, R1_Y, 36, R1_H, KEY_TAB, "Tab", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_CHAR( 40, R1_Y, 26, R1_H, KEY_Q,   "q", "Q", NULL),
	K_CHAR( 68, R1_Y, 26, R1_H, KEY_W,   "w", "W", NULL),
	K_CHAR( 96, R1_Y, 26, R1_H, KEY_E,   "e", "E", NULL),
	K_CHAR(124, R1_Y, 26, R1_H, KEY_R,   "r", "R", NULL),
	K_CHAR(152, R1_Y, 26, R1_H, KEY_T,   "t", "T", NULL),
	K_CHAR(180, R1_Y, 26, R1_H, KEY_Y,   "y", "Y", NULL),
	K_CHAR(208, R1_Y, 26, R1_H, KEY_U,   "u", "U", NULL),
	K_CHAR(236, R1_Y, 26, R1_H, KEY_I,   "i", "I", NULL),
	K_CHAR(264, R1_Y, 26, R1_H, KEY_O,   "o", "O", NULL),
	K_CHAR(292, R1_Y, 26, R1_H, KEY_P,   "p", "P", NULL),

	/* Row 2: a..l(9x28) + Ent(46) => 298 + 18 = 316 (the dedicated ^C key
	 * was removed on request; Ctrl+C = sticky Ctrl + c, or L+B) */
	K_CHAR(  2, R2_Y, 28, R2_H, KEY_A,     "a", "A", NULL),
	K_CHAR( 32, R2_Y, 28, R2_H, KEY_S,     "s", "S", NULL),
	K_CHAR( 62, R2_Y, 28, R2_H, KEY_D,     "d", "D", NULL),
	K_CHAR( 92, R2_Y, 28, R2_H, KEY_F,     "f", "F", NULL),
	K_CHAR(122, R2_Y, 28, R2_H, KEY_G,     "g", "G", NULL),
	K_CHAR(152, R2_Y, 28, R2_H, KEY_H,     "h", "H", NULL),
	K_CHAR(182, R2_Y, 28, R2_H, KEY_J,     "j", "J", NULL),
	K_CHAR(212, R2_Y, 28, R2_H, KEY_K,     "k", "K", NULL),
	K_CHAR(242, R2_Y, 28, R2_H, KEY_L,     "l", "L", NULL),
	K_SPEC(272, R2_Y, 46, R2_H, KEY_ENTER, "Ent", OSK_ACT_KEY, OSK_STYLE_ENTER, OSK_ICON_NONE, false),

	/* Row 3: Shf(36) + z..m(7x26) + -(22) + Up(28) + /(28) => 296 + 20 = 316 */
	K_SPEC(  2, R3_Y, 36, R3_H, KEY_LEFTSHIFT, "Shf", OSK_ACT_MOD_SHIFT, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_CHAR( 40, R3_Y, 26, R3_H, KEY_Z,         "z", "Z", NULL),
	K_CHAR( 68, R3_Y, 26, R3_H, KEY_X,         "x", "X", NULL),
	K_CHAR( 96, R3_Y, 26, R3_H, KEY_C,         "c", "C", NULL),
	K_CHAR(124, R3_Y, 26, R3_H, KEY_V,         "v", "V", NULL),
	K_CHAR(152, R3_Y, 26, R3_H, KEY_B,         "b", "B", NULL),
	K_CHAR(180, R3_Y, 26, R3_H, KEY_N,         "n", "N", NULL),
	K_CHAR(208, R3_Y, 26, R3_H, KEY_M,         "m", "M", NULL),
	K_CHAR(236, R3_Y, 22, R3_H, KEY_MINUS,     "-", "_", "_"),
	K_SPEC(260, R3_Y, 28, R3_H, KEY_UP,        "Up",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_UP, true),
	K_CHAR(290, R3_Y, 28, R3_H, KEY_SLASH,     "/", "?", "?"),

	/* Row 4: Ctrl(38) + Alt(28) + SYM(34) + .(22) + Space(96) + Lt(28) + Dn(28) + Rt(28) => 302 + 14 = 316 */
	K_SPEC(  2, R4_Y, 38, R4_H, KEY_LEFTCTRL, "Ctrl",  OSK_ACT_MOD_CTRL,    OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_SPEC( 42, R4_Y, 28, R4_H, KEY_LEFTALT,  "Alt",   OSK_ACT_MOD_ALT,     OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_SPEC( 72, R4_Y, 34, R4_H, 0,            "SYM",   OSK_ACT_PAGE_TOGGLE, OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_CHAR(108, R4_Y, 22, R4_H, KEY_DOT,      ".", ">", ">"),
	K_SPEC(132, R4_Y, 96, R4_H, KEY_SPACE,    "Space", OSK_ACT_KEY,         OSK_STYLE_SPACE, OSK_ICON_NONE,  true),
	K_SPEC(230, R4_Y, 28, R4_H, KEY_LEFT,     "Lt",    OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_LEFT,  true),
	K_SPEC(260, R4_Y, 28, R4_H, KEY_DOWN,     "Dn",    OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_DOWN,  true),
	K_SPEC(290, R4_Y, 28, R4_H, KEY_RIGHT,    "Rt",    OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_RIGHT, true),
};

static const OskKey k_page_sym[] = {
	/* Row 0: Esc(28) + F1..F10(10x23) + Bksp(36) => 294 + 22 = 316 */
	K_SPEC(  2, R0_Y, 28, R0_H, KEY_ESC, "Esc", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 32, R0_Y, 23, R0_H, KEY_F1,  "F1",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 57, R0_Y, 23, R0_H, KEY_F2,  "F2",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 82, R0_Y, 23, R0_H, KEY_F3,  "F3",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(107, R0_Y, 23, R0_H, KEY_F4,  "F4",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(132, R0_Y, 23, R0_H, KEY_F5,  "F5",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(157, R0_Y, 23, R0_H, KEY_F6,  "F6",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(182, R0_Y, 23, R0_H, KEY_F7,  "F7",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(207, R0_Y, 23, R0_H, KEY_F8,  "F8",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(232, R0_Y, 23, R0_H, KEY_F9,  "F9",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(257, R0_Y, 23, R0_H, KEY_F10, "F10", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC(282, R0_Y, 36, R0_H, KEY_BACKSPACE, "Bksp", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_BKSP, true),

	/* Row 1: ` ~ ! @ # $ % ^ & * ( ) (6x25 + 6x24 = 294 + 22 = 316) */
	K_SYM(  2, R1_Y, 25, R1_H, KEY_GRAVE, "`", false),
	K_SYM( 29, R1_Y, 25, R1_H, KEY_GRAVE, "~", true),
	K_SYM( 56, R1_Y, 25, R1_H, KEY_1,     "!", true),
	K_SYM( 83, R1_Y, 25, R1_H, KEY_2,     "@", true),
	K_SYM(110, R1_Y, 25, R1_H, KEY_3,     "#", true),
	K_SYM(137, R1_Y, 25, R1_H, KEY_4,     "$", true),
	K_SYM(164, R1_Y, 24, R1_H, KEY_5,     "%", true),
	K_SYM(190, R1_Y, 24, R1_H, KEY_6,     "^", true),
	K_SYM(216, R1_Y, 24, R1_H, KEY_7,     "&", true),
	K_SYM(242, R1_Y, 24, R1_H, KEY_8,     "*", true),
	K_SYM(268, R1_Y, 24, R1_H, KEY_9,     "(", true),
	K_SYM(294, R1_Y, 24, R1_H, KEY_0,     ")", true),

	/* Row 2: Tab(28) + - _ = + [ ] { } \ |(10x23) + Ent(36) => 294 + 22 = 316 */
	K_SPEC(  2, R2_Y, 28, R2_H, KEY_TAB,        "Tab", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SYM(  32, R2_Y, 23, R2_H, KEY_MINUS,      "-",   false),
	K_SYM(  57, R2_Y, 23, R2_H, KEY_MINUS,      "_",   true),
	K_SYM(  82, R2_Y, 23, R2_H, KEY_EQUAL,      "=",   false),
	K_SYM( 107, R2_Y, 23, R2_H, KEY_EQUAL,      "+",   true),
	K_SYM( 132, R2_Y, 23, R2_H, KEY_LEFTBRACE,  "[",   false),
	K_SYM( 157, R2_Y, 23, R2_H, KEY_RIGHTBRACE, "]",   false),
	K_SYM( 182, R2_Y, 23, R2_H, KEY_LEFTBRACE,  "{",   true),
	K_SYM( 207, R2_Y, 23, R2_H, KEY_RIGHTBRACE, "}",   true),
	K_SYM( 232, R2_Y, 23, R2_H, KEY_BACKSLASH,  "\\",  false),
	K_SYM( 257, R2_Y, 23, R2_H, KEY_BACKSLASH,  "|",   true),
	K_SPEC(282, R2_Y, 36, R2_H, KEY_ENTER,      "Ent", OSK_ACT_KEY, OSK_STYLE_ENTER, OSK_ICON_NONE, false),

	/* Row 3: Hom(28) End(28) PgU(28) PgD(28) ;(25) :(25) '(26) "(26) ,(26) Up(28) ?(28) => 296 + 20 = 316 */
	K_SPEC(  2, R3_Y, 28, R3_H, KEY_HOME,       "Hom", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 32, R3_Y, 28, R3_H, KEY_END,        "End", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 62, R3_Y, 28, R3_H, KEY_PAGEUP,     "PgU", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SPEC( 92, R3_Y, 28, R3_H, KEY_PAGEDOWN,   "PgD", OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_NONE, false),
	K_SYM( 122, R3_Y, 25, R3_H, KEY_SEMICOLON,  ";",   false),
	K_SYM( 149, R3_Y, 25, R3_H, KEY_SEMICOLON,  ":",   true),
	K_SYM( 176, R3_Y, 26, R3_H, KEY_APOSTROPHE, "'",   false),
	K_SYM( 204, R3_Y, 26, R3_H, KEY_APOSTROPHE, "\"",  true),
	K_SYM( 232, R3_Y, 26, R3_H, KEY_COMMA,      ",",   false),
	K_SPEC(260, R3_Y, 28, R3_H, KEY_UP,         "Up",  OSK_ACT_KEY, OSK_STYLE_SPEC, OSK_ICON_UP, true),
	K_SYM( 290, R3_Y, 28, R3_H, KEY_SLASH,      "?",   true),

	/* Row 4: Ctrl(38) Alt(28) ABC(34) Del(26) <(22) >(22) Spc(44) Lt(28) Dn(28) Rt(28) => 298 + 18 = 316 */
	K_SPEC(  2, R4_Y, 38, R4_H, KEY_LEFTCTRL, "Ctrl", OSK_ACT_MOD_CTRL,    OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_SPEC( 42, R4_Y, 28, R4_H, KEY_LEFTALT,  "Alt",  OSK_ACT_MOD_ALT,     OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_SPEC( 72, R4_Y, 34, R4_H, 0,            "ABC",  OSK_ACT_PAGE_TOGGLE, OSK_STYLE_SPEC,  OSK_ICON_NONE,  false),
	K_SPEC(108, R4_Y, 26, R4_H, KEY_DELETE,   "Del",  OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_NONE,  true),
	K_SYM( 136, R4_Y, 22, R4_H, KEY_COMMA,    "<",    true),
	K_SYM( 160, R4_Y, 22, R4_H, KEY_DOT,      ">",    true),
	K_SPEC(184, R4_Y, 44, R4_H, KEY_SPACE,    "Spc",  OSK_ACT_KEY,         OSK_STYLE_SPACE, OSK_ICON_NONE,  true),
	K_SPEC(230, R4_Y, 28, R4_H, KEY_LEFT,     "Lt",   OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_LEFT,  true),
	K_SPEC(260, R4_Y, 28, R4_H, KEY_DOWN,     "Dn",   OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_DOWN,  true),
	K_SPEC(290, R4_Y, 28, R4_H, KEY_RIGHT,    "Rt",   OSK_ACT_KEY,         OSK_STYLE_SPEC,  OSK_ICON_RIGHT, true),
};

#define N_ABC (sizeof(k_page_abc) / sizeof(k_page_abc[0]))

/* ABC page with a "Pad" (trackpad) key: Space gives up 30 px of its 96. */
static bool g_pad_layout;
static OskKey g_abc_pad[N_ABC + 1];

static void build_pad_layout(void)
{
	size_t n = 0;
	for (size_t i = 0; i < N_ABC; i++) {
		g_abc_pad[n] = k_page_abc[i];
		if (k_page_abc[i].keycode == KEY_SPACE) {
			g_abc_pad[n].w = 66;
			n++;
			g_abc_pad[n] = (OskKey)K_SPEC(200, R4_Y, 28, R4_H, 0, "Pad",
						      OSK_ACT_PAD_TOGGLE, OSK_STYLE_SPEC,
						      OSK_ICON_NONE, false);
		}
		n++;
	}
}

const OskKey *osk_page_keys(OskPage page, size_t *out_count)
{
	if (page == OSK_PAGE_ABC && g_pad_layout) {
		if (out_count)
			*out_count = N_ABC + 1;
		return g_abc_pad;
	}
	if (page == OSK_PAGE_SYM) {
		if (out_count)
			*out_count = sizeof(k_page_sym) / sizeof(k_page_sym[0]);
		return k_page_sym;
	}
	if (out_count)
		*out_count = sizeof(k_page_abc) / sizeof(k_page_abc[0]);
	return k_page_abc;
}

void osk_init(OskState *st, OskDisplayMode mode, OskEmitFn emit, void *emit_ctx)
{
	memset(st, 0, sizeof(*st));
	st->mode = mode;
	st->page = OSK_PAGE_ABC;
	st->abs_min_x = 0;
	st->abs_max_x = 4095;
	st->abs_min_y = 0;
	st->abs_max_y = 4095;
	st->pressed_idx = -1;
	st->dirty = true;
	st->emit = emit;
	st->emit_ctx = emit_ctx;
	g_pad_layout = false;
}

void osk_enable_pad(OskState *st, OskEmitFn emit, void *emit_ctx)
{
	st->pad_enabled = true;
	st->pemit = emit;
	st->pemit_ctx = emit_ctx;
	build_pad_layout();
	g_pad_layout = true;
	st->dirty = true;
}

OskPadZone osk_pad_zone(int x, int y)
{
	if (y < OSK_PAD_TOP)
		return OSK_PZ_NONE;
	if (y < OSK_PAD_BOTTOM)
		return x >= OSK_PAD_SCROLL_X ? OSK_PZ_SCROLL : OSK_PZ_PAD;
	if (x < 106)
		return OSK_PZ_LEFT;
	if (x < 212)
		return OSK_PZ_RIGHT;
	return OSK_PZ_KBD;
}

void osk_map_touch(const OskState *st, int32_t rx, int32_t ry, int *out_x, int *out_y)
{
	int32_t span_x = st->abs_max_x - st->abs_min_x;
	int32_t span_y = st->abs_max_y - st->abs_min_y;
	if (span_x <= 0) span_x = 4095;
	if (span_y <= 0) span_y = 4095;

	int32_t cx = rx - st->abs_min_x;
	int32_t cy = ry - st->abs_min_y;
	if (cx < 0) cx = 0;
	if (cx > span_x) cx = span_x;
	if (cy < 0) cy = 0;
	if (cy > span_y) cy = span_y;

	int x = (int)((int64_t)cx * OSK_W / (span_x + 1));
	int y = (int)((int64_t)cy * OSK_H / (span_y + 1));
	if (x >= OSK_W) x = OSK_W - 1;
	if (y >= OSK_H) y = OSK_H - 1;
	*out_x = x;
	*out_y = y;
}

int osk_hit_test(OskPage page, int x, int y)
{
	size_t n = 0;
	const OskKey *keys = osk_page_keys(page, &n);
	for (size_t i = 0; i < n; i++) {
		const OskKey *k = &keys[i];
		if (x >= k->x && x < k->x + k->w && y >= k->y && y < k->y + k->h)
			return (int)i;
	}
	/* Also forgive 1 px inside the 2 px inter-key gap if strictly inside the key area. */
	if (y >= R0_Y && y < R4_Y + R4_H) {
		for (size_t i = 0; i < n; i++) {
			const OskKey *k = &keys[i];
			if (x >= k->x - 1 && x <= k->x + k->w &&
			    y >= k->y - 1 && y <= k->y + k->h)
				return (int)i;
		}
	}
	return -1;
}

static void emit_ev(OskState *st, uint16_t type, uint16_t code, int32_t val)
{
	if (st->emit)
		st->emit(st->emit_ctx, type, code, val);
}

static void emit_key_sync(OskState *st, uint16_t code, int32_t val)
{
	emit_ev(st, EV_KEY, code, val);
	emit_ev(st, EV_SYN, SYN_REPORT, 0);
}

/*
 * Emit a keystroke wrapped with separate SYN_REPORT boundaries for modifiers
 * so Linux's VT keyboard driver (drivers/tty/vt/keyboard.c) updates
 * shift_state before translating the main keycode (e.g. Ctrl+C -> 0x03).
 */
static void emit_combo(OskState *st, uint16_t code, bool use_ctrl, bool use_alt, bool use_shift)
{
	if (!code)
		return;
	if (use_ctrl)  emit_key_sync(st, KEY_LEFTCTRL, 1);
	if (use_alt)   emit_key_sync(st, KEY_LEFTALT, 1);
	if (use_shift) emit_key_sync(st, KEY_LEFTSHIFT, 1);

	emit_key_sync(st, code, 1);
	emit_key_sync(st, code, 0);

	if (use_shift) emit_key_sync(st, KEY_LEFTSHIFT, 0);
	if (use_alt)   emit_key_sync(st, KEY_LEFTALT, 0);
	if (use_ctrl)  emit_key_sync(st, KEY_LEFTCTRL, 0);
}

static void set_flash(OskState *st, const char *txt, uint64_t now_ms)
{
	snprintf(st->flash_text, sizeof(st->flash_text), "%s", txt);
	st->flash_until_ms = now_ms + OSK_FLASH_MS;
	st->dirty = true;
}

static OskModState cycle_mod(OskModState cur)
{
	if (cur == OSK_MOD_OFF)     return OSK_MOD_ONESHOT;
	if (cur == OSK_MOD_ONESHOT) return OSK_MOD_LOCKED;
	return OSK_MOD_OFF;
}

static void fire_key(OskState *st, const OskKey *k, uint64_t now_ms, bool is_repeat)
{
	switch ((OskAction)k->action) {
	case OSK_ACT_MOD_SHIFT:
		if (!is_repeat) {
			st->shift = cycle_mod(st->shift);
			st->dirty = true;
		}
		return;
	case OSK_ACT_MOD_CTRL:
		if (!is_repeat) {
			st->ctrl = cycle_mod(st->ctrl);
			st->dirty = true;
		}
		return;
	case OSK_ACT_MOD_ALT:
		if (!is_repeat) {
			st->alt = cycle_mod(st->alt);
			st->dirty = true;
		}
		return;
	case OSK_ACT_PAGE_TOGGLE:
		if (!is_repeat) {
			st->page = (st->page == OSK_PAGE_ABC) ? OSK_PAGE_SYM : OSK_PAGE_ABC;
			st->dirty = true;
		}
		return;
	case OSK_ACT_CTRL_C:
		if (!is_repeat) {
			emit_combo(st, KEY_C, true, false, false);
			set_flash(st, "sent ^C (INT)", now_ms);
		}
		return;
	case OSK_ACT_PAD_TOGGLE:
		if (!is_repeat && st->pad_enabled)
			osk_set_mode(st, OSK_MODE_PAD);
		return;
	case OSK_ACT_KEY:
	default:
		break;
	}

	bool use_ctrl  = (st->ctrl != OSK_MOD_OFF);
	bool use_alt   = (st->alt != OSK_MOD_OFF);
	bool use_shift = k->force_shift || (st->shift != OSK_MOD_OFF);

	emit_combo(st, k->keycode, use_ctrl, use_alt, use_shift);

	if ((use_ctrl || use_alt) && k->label && k->label[0] && !k->label[1]) {
		char fl[24];
		char ch = k->label[0];
		if (ch >= 'a' && ch <= 'z')
			ch = (char)(ch - 'a' + 'A');
		snprintf(fl, sizeof(fl), "sent %s%s%c",
			 use_ctrl ? "C-" : "",
			 use_alt  ? "M-" : "",
			 ch);
		set_flash(st, fl, now_ms);
	}

	/* Auto-release one-shot sticky modifiers after emitting a non-modifier key. */
	if (!is_repeat) {
		if (st->ctrl == OSK_MOD_ONESHOT)  { st->ctrl = OSK_MOD_OFF;  st->dirty = true; }
		if (st->alt == OSK_MOD_ONESHOT)   { st->alt = OSK_MOD_OFF;   st->dirty = true; }
		if (st->shift == OSK_MOD_ONESHOT) { st->shift = OSK_MOD_OFF; st->dirty = true; }
	}
}

static void pemit(OskState *st, uint16_t type, uint16_t code, int32_t v)
{
	if (st->pemit)
		st->pemit(st->pemit_ctx, type, code, v);
}

static void pad_click(OskState *st, uint16_t btn)
{
	pemit(st, EV_KEY, btn, 1);
	pemit(st, EV_SYN, SYN_REPORT, 0);
	pemit(st, EV_KEY, btn, 0);
	pemit(st, EV_SYN, SYN_REPORT, 0);
}

/* Trackpad: relative pointer like a laptop touchpad (gain 3/2), tap =
 * click, right strip = wheel, bottom row = Left / Right / Keyboard. */
static void pad_touch(OskState *st, bool down, int32_t rx, int32_t ry, uint64_t now_ms)
{
	int x, y;

	osk_map_touch(st, rx, ry, &x, &y);
	if (down && !st->touch_down) {
		st->pad_zone = osk_pad_zone(x, y);
		st->pad_last_x = x;
		st->pad_last_y = y;
		st->pad_acc_x = st->pad_acc_y = st->pad_acc_s = 0;
		st->pad_moved = 0;
		st->pad_down_ms = now_ms;
		st->touch_down = true;
		st->dirty = st->pad_zone >= OSK_PZ_LEFT;	/* button highlight */
		return;
	}
	if (down) {
		int dx = x - st->pad_last_x, dy = y - st->pad_last_y;
		st->pad_last_x = x;
		st->pad_last_y = y;
		st->pad_moved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
		if (st->pad_zone == OSK_PZ_PAD && (dx || dy)) {
			st->pad_acc_x += dx * 3;
			st->pad_acc_y += dy * 3;
			int ox = st->pad_acc_x / 2, oy = st->pad_acc_y / 2;
			st->pad_acc_x -= ox * 2;
			st->pad_acc_y -= oy * 2;
			if (ox)
				pemit(st, EV_REL, REL_X, ox);
			if (oy)
				pemit(st, EV_REL, REL_Y, oy);
			if (ox || oy)
				pemit(st, EV_SYN, SYN_REPORT, 0);
		} else if (st->pad_zone == OSK_PZ_SCROLL && dy) {
			/* scroll bar: drag down = scroll down */
			st->pad_acc_s += dy;
			while (st->pad_acc_s >= OSK_PAD_SCROLL_STEP) {
				st->pad_acc_s -= OSK_PAD_SCROLL_STEP;
				pemit(st, EV_REL, REL_WHEEL, -1);
				pemit(st, EV_SYN, SYN_REPORT, 0);
			}
			while (st->pad_acc_s <= -OSK_PAD_SCROLL_STEP) {
				st->pad_acc_s += OSK_PAD_SCROLL_STEP;
				pemit(st, EV_REL, REL_WHEEL, 1);
				pemit(st, EV_SYN, SYN_REPORT, 0);
			}
		}
		return;
	}
	if (!st->touch_down)
		return;
	st->touch_down = false;
	switch (st->pad_zone) {
	case OSK_PZ_PAD:
		if (st->pad_moved <= OSK_PAD_TAP_SLOP &&
		    now_ms - st->pad_down_ms <= OSK_PAD_TAP_MS)
			pad_click(st, BTN_LEFT);
		break;
	case OSK_PZ_LEFT:
		pad_click(st, BTN_LEFT);
		break;
	case OSK_PZ_RIGHT:
		pad_click(st, BTN_RIGHT);
		break;
	case OSK_PZ_KBD:
		osk_set_mode(st, OSK_MODE_OSK);
		break;
	default:
		break;
	}
	st->pad_zone = OSK_PZ_NONE;
	st->dirty = true;
}

void osk_touch_sync(OskState *st, bool down, int32_t rx, int32_t ry, uint64_t now_ms)
{
	if (st->mode == OSK_MODE_PAD && st->pad_enabled) {
		pad_touch(st, down, rx, ry, now_ms);
		return;
	}
	if (st->mode == OSK_MODE_DIM || st->mode == OSK_MODE_PAD) {
		st->touch_down = down;
		return;
	}
	if (st->mode == OSK_MODE_STATUS) {
		/* Tap anywhere on the status card to bring up the touch keyboard. */
		if (st->touch_down && !down) {
			st->mode = OSK_MODE_OSK;
			st->dirty = true;
		}
		st->touch_down = down;
		return;
	}

	size_t n = 0;
	const OskKey *keys = osk_page_keys(st->page, &n);

	if (down) {
		st->raw_x = rx;
		st->raw_y = ry;
		int sx, sy;
		osk_map_touch(st, rx, ry, &sx, &sy);
		int hit = osk_hit_test(st->page, sx, sy);

		if (!st->touch_down || hit != st->pressed_idx) {
			st->pressed_idx = hit;
			st->press_ms = now_ms;
			st->did_repeat = false;
			if (hit >= 0 && (size_t)hit < n && keys[hit].repeatable)
				st->next_repeat_ms = now_ms + OSK_REPEAT_DELAY_MS;
			else
				st->next_repeat_ms = 0;
			st->dirty = true;
		}
		st->touch_down = true;
	} else {
		if (st->touch_down && st->pressed_idx >= 0 && (size_t)st->pressed_idx < n) {
			const OskKey *k = &keys[st->pressed_idx];
			bool repeated = st->did_repeat;
			st->pressed_idx = -1;
			st->next_repeat_ms = 0;
			st->did_repeat = false;
			st->dirty = true;
			if (!repeated)
				fire_key(st, k, now_ms, false);
		} else if (st->pressed_idx != -1) {
			st->pressed_idx = -1;
			st->next_repeat_ms = 0;
			st->did_repeat = false;
			st->dirty = true;
		}
		st->touch_down = false;
	}
}

void osk_hw_button(OskState *st, uint16_t code, int32_t value, uint64_t now_ms)
{
	/* Ignore auto-repeat (value == 2) on hardware chord buttons. */
	if (value == 2)
		return;
	bool pressed = (value != 0);

	if (code == BTN_TL) {
		st->hw_l_held = pressed;
		return;
	}
	if (code == BTN_SELECT) {
		if (pressed) {
			st->hw_select_chord = st->hw_start_held;
		} else if (st->hw_select_held && !st->hw_select_chord &&
			   st->pad_enabled) {
			/* SELECT tap: keyboard <-> trackpad */
			osk_set_mode(st, st->mode == OSK_MODE_PAD ? OSK_MODE_OSK
								  : OSK_MODE_PAD);
		}
		st->hw_select_held = pressed;
		return;
	}
	if (st->hw_select_held && pressed)
		st->hw_select_chord = true;	/* SELECT+X etc.: not a tap */
	if (code == BTN_START) {
		st->hw_start_held = pressed;
		return;
	}
	if (code == BTN_TR) {
		if (pressed && !st->hw_r_held && !st->hw_l_held && !st->hw_select_held &&
		    st->mode == OSK_MODE_OSK) {
			st->page = (st->page == OSK_PAGE_ABC) ? OSK_PAGE_SYM : OSK_PAGE_ABC;
			st->pressed_idx = -1;
			st->next_repeat_ms = 0;
			st->dirty = true;
		}
		st->hw_r_held = pressed;
		return;
	}

	if (!pressed)
		return;

	/* Chord shortcuts with L (BTN_TL) or SELECT (BTN_SELECT) held.
	 * D-pad (KEY_UP/DOWN/LEFT/RIGHT) is already emitted natively by hid_buttons. */
	if (st->hw_l_held || st->hw_select_held) {
		switch (code) {
		case BTN_B:
			emit_combo(st, KEY_C, true, false, false);
			set_flash(st, "sent ^C (INT)", now_ms);
			break;
		case BTN_X:
			emit_combo(st, KEY_D, true, false, false);
			set_flash(st, "sent ^D (EOF)", now_ms);
			break;
		case BTN_Y:
			emit_combo(st, KEY_Z, true, false, false);
			set_flash(st, "sent ^Z (SUSP)", now_ms);
			break;
		case BTN_A:
			emit_combo(st, KEY_L, true, false, false);
			set_flash(st, "sent ^L (CLR)", now_ms);
			break;
		default:
			break;
		}
	}
}

int osk_tick(OskState *st, uint64_t now_ms)
{
	int wait_ms = -1;

	if (st->flash_text[0] && now_ms >= st->flash_until_ms) {
		st->flash_text[0] = '\0';
		st->flash_until_ms = 0;
		st->dirty = true;
	} else if (st->flash_text[0]) {
		uint64_t rem = st->flash_until_ms - now_ms;
		wait_ms = (rem > 60000u) ? 60000 : (int)rem;
	}

	if (st->mode == OSK_MODE_OSK && st->touch_down &&
	    st->pressed_idx >= 0 && st->next_repeat_ms != 0) {
		size_t n = 0;
		const OskKey *keys = osk_page_keys(st->page, &n);
		if ((size_t)st->pressed_idx < n && keys[st->pressed_idx].repeatable) {
			if (now_ms >= st->next_repeat_ms) {
				fire_key(st, &keys[st->pressed_idx], now_ms, true);
				st->did_repeat = true;
				st->next_repeat_ms = now_ms + OSK_REPEAT_INTERVAL_MS;
			}
			uint64_t rem = st->next_repeat_ms - now_ms;
			int r = (rem > 60000u) ? 60000 : (int)rem;
			if (wait_ms < 0 || r < wait_ms)
				wait_ms = r;
		}
	}

	return wait_ms;
}

static void add_unique_code(uint16_t *out, size_t *cnt, size_t cap, uint16_t code)
{
	if (!code)
		return;
	for (size_t i = 0; i < *cnt; i++) {
		if (out[i] == code)
			return;
	}
	if (*cnt < cap)
		out[(*cnt)++] = code;
}

size_t osk_all_keycodes(uint16_t *out, size_t cap)
{
	size_t cnt = 0;
	add_unique_code(out, &cnt, cap, KEY_LEFTSHIFT);
	add_unique_code(out, &cnt, cap, KEY_LEFTCTRL);
	add_unique_code(out, &cnt, cap, KEY_LEFTALT);
	for (int p = 0; p < OSK_PAGE_COUNT; p++) {
		size_t n = 0;
		const OskKey *keys = osk_page_keys((OskPage)p, &n);
		for (size_t i = 0; i < n; i++)
			add_unique_code(out, &cnt, cap, keys[i].keycode);
	}
	return cnt;
}

/* --------------------------------------------------------------------------
 * Software renderer (320x240 RGB888, matching the launcher's dark slate UI)
 * -------------------------------------------------------------------------- */
typedef struct { uint8_t r, g, b; } Rgb;

static const Rgb C_BG          = { 0x0B, 0x11, 0x20 }; /* Deep slate */
static const Rgb C_HDR         = { 0x11, 0x1A, 0x2E };
static const Rgb C_DIV         = { 0x10, 0xB9, 0x81 }; /* Emerald accent */
static const Rgb C_KEY_BG      = { 0x1E, 0x29, 0x3B };
static const Rgb C_KEY_BDR     = { 0x38, 0x48, 0x60 };
static const Rgb C_KEY_SHAD    = { 0x07, 0x0B, 0x14 };
static const Rgb C_SPEC_BG     = { 0x15, 0x20, 0x33 };
static const Rgb C_SPEC_BDR    = { 0x33, 0x41, 0x55 };
static const Rgb C_SPC_BG      = { 0x1B, 0x26, 0x38 };
static const Rgb C_ENT_BG      = { 0x0D, 0x3B, 0x2E };
static const Rgb C_ENT_BDR     = { 0x10, 0xB9, 0x81 };
static const Rgb C_ENT_FG      = { 0xA7, 0xF3, 0xD0 };
static const Rgb C_DNG_BG      = { 0x3B, 0x15, 0x1B };
static const Rgb C_DNG_BDR     = { 0xE1, 0x1D, 0x48 };
static const Rgb C_DNG_FG      = { 0xFD, 0xA4, 0xAF };
static const Rgb C_PRESS_BG    = { 0x02, 0x84, 0xC7 }; /* Sky blue highlight */
static const Rgb C_PRESS_BDR   = { 0x7D, 0xD3, 0xFC };
static const Rgb C_MOD1_BG     = { 0x05, 0x96, 0x69 }; /* Sticky one-shot: emerald */
static const Rgb C_MOD1_BDR    = { 0x6E, 0xE7, 0xB7 };
static const Rgb C_MOD2_BG     = { 0xB4, 0x53, 0x09 }; /* Locked: amber */
static const Rgb C_MOD2_BDR    = { 0xFD, 0xE6, 0x8A };
static const Rgb C_TXT         = { 0xF1, 0xF5, 0xF9 };
static const Rgb C_TXT_SUB     = { 0xCB, 0xD5, 0xE1 };
static const Rgb C_TXT_MUTED   = { 0x74, 0x87, 0xA1 };
static const Rgb C_SKY         = { 0x38, 0xBD, 0xF8 };
static const Rgb C_FLASH_BG    = { 0x7C, 0x2D, 0x12 };
static const Rgb C_FLASH_BDR   = { 0xFB, 0x92, 0x3C };
static const Rgb C_FLASH_FG    = { 0xFF, 0xED, 0xD5 };

static inline void put_px(uint8_t *rgb, int x, int y, Rgb c)
{
	if ((unsigned)x >= OSK_W || (unsigned)y >= OSK_H)
		return;
	uint8_t *p = rgb + ((size_t)y * OSK_W + (size_t)x) * 3u;
	p[0] = c.r;
	p[1] = c.g;
	p[2] = c.b;
}

static inline void blend_px(uint8_t *rgb, int x, int y, Rgb c, uint8_t a4)
{
	if ((unsigned)x >= OSK_W || (unsigned)y >= OSK_H || a4 == 0)
		return;
	uint8_t *p = rgb + ((size_t)y * OSK_W + (size_t)x) * 3u;
	if (a4 >= 15) {
		p[0] = c.r; p[1] = c.g; p[2] = c.b;
		return;
	}
	uint32_t inv = 15u - a4;
	p[0] = (uint8_t)((p[0] * inv + c.r * a4 + 7u) / 15u);
	p[1] = (uint8_t)((p[1] * inv + c.g * a4 + 7u) / 15u);
	p[2] = (uint8_t)((p[2] * inv + c.b * a4 + 7u) / 15u);
}

static void fill_rect(uint8_t *rgb, int x, int y, int w, int h, Rgb c)
{
	for (int dy = 0; dy < h; dy++) {
		int py = y + dy;
		if ((unsigned)py >= OSK_H) continue;
		for (int dx = 0; dx < w; dx++)
			put_px(rgb, x + dx, py, c);
	}
}

static void fill_round_rect(uint8_t *rgb, int x, int y, int w, int h, int rad,
			    Rgb fill, Rgb bdr)
{
	if (w <= 0 || h <= 0) return;
	if (rad > w / 2) rad = w / 2;
	if (rad > h / 2) rad = h / 2;
	int r_out_sq = rad * rad;
	int r_in_sq = (rad > 1) ? (rad - 1) * (rad - 1) : 0;

	for (int dy = 0; dy < h; dy++) {
		int py = y + dy;
		if ((unsigned)py >= OSK_H) continue;
		int cy = -1;
		if (dy < rad) cy = rad - 1 - dy;
		else if (dy >= h - rad) cy = dy - (h - rad);

		for (int dx = 0; dx < w; dx++) {
			int px = x + dx;
			if ((unsigned)px >= OSK_W) continue;
			int cx = -1;
			if (dx < rad) cx = rad - 1 - dx;
			else if (dx >= w - rad) cx = dx - (w - rad);

			if (cx >= 0 && cy >= 0) {
				int d2 = cx * cx + cy * cy;
				if (d2 > r_out_sq) continue;
				put_px(rgb, px, py, (d2 >= r_in_sq) ? bdr : fill);
			} else if (dx == 0 || dx == w - 1 || dy == 0 || dy == h - 1) {
				put_px(rgb, px, py, bdr);
			} else {
				put_px(rgb, px, py, fill);
			}
		}
	}
}

static int text_width(const L3dsFont *f, const char *s)
{
	int w = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned c = *p;
		if (c < f->first || c > f->last) c = '?';
		w += f->adv[c - f->first];
	}
	return w;
}

static void draw_text(uint8_t *rgb, const L3dsFont *f, int x, int y, Rgb col, const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned c = *p;
		if (c < f->first || c > f->last) c = '?';
		size_t idx = (size_t)(c - f->first) * f->cell_h * f->row_bytes;
		const uint8_t *rows = f->bmp + idx;
		for (int ry = 0; ry < f->cell_h; ry++) {
			int py = y + ry;
			if ((unsigned)py >= OSK_H) continue;
			const uint8_t *row = rows + (size_t)ry * f->row_bytes;
			for (int bx = 0; bx < f->row_bytes; bx++) {
				uint8_t packed = row[bx];
				if (!packed) continue;
				int px = x + bx * 2;
				uint8_t hi = packed >> 4;
				uint8_t lo = packed & 0x0Fu;
				if (hi) blend_px(rgb, px, py, col, hi);
				if (lo && bx * 2 + 1 < f->cell_w)
					blend_px(rgb, px + 1, py, col, lo);
			}
		}
		x += f->adv[c - f->first];
	}
}

static void draw_icon(uint8_t *rgb, OskIcon ico, int cx, int cy, Rgb col)
{
	switch (ico) {
	case OSK_ICON_UP:
		for (int r = 0; r < 6; r++)
			fill_rect(rgb, cx - r, cy - 3 + r, 2 * r + 1, 1, col);
		break;
	case OSK_ICON_DOWN:
		for (int r = 0; r < 6; r++)
			fill_rect(rgb, cx - r, cy + 2 - r, 2 * r + 1, 1, col);
		break;
	case OSK_ICON_LEFT:
		for (int r = 0; r < 6; r++)
			fill_rect(rgb, cx - 3 + r, cy - r, 1, 2 * r + 1, col);
		break;
	case OSK_ICON_RIGHT:
		for (int r = 0; r < 6; r++)
			fill_rect(rgb, cx + 2 - r, cy - r, 1, 2 * r + 1, col);
		break;
	case OSK_ICON_BKSP:
		/* Left-pointing key outline + small 'x' inside */
		for (int r = 0; r <= 4; r++) {
			put_px(rgb, cx - 8 + r, cy - r, col);
			put_px(rgb, cx - 8 + r, cy + r, col);
			if (r < 4) {
				put_px(rgb, cx - 7 + r, cy - r, col);
				put_px(rgb, cx - 7 + r, cy + r, col);
			}
		}
		fill_rect(rgb, cx - 3, cy - 4, 12, 1, col);
		fill_rect(rgb, cx - 3, cy + 4, 12, 1, col);
		fill_rect(rgb, cx + 8, cy - 4, 1, 9, col);
		for (int d = -2; d <= 2; d++) {
			put_px(rgb, cx + 2 + d, cy + d, col);
			put_px(rgb, cx + 2 + d, cy - d, col);
		}
		break;
	default:
		break;
	}
}

static int draw_pill(uint8_t *rgb, int x, int y, const char *txt, Rgb bg, Rgb bdr, Rgb fg)
{
	int tw = text_width(&font_sm, txt);
	int pw = tw + 8;
	fill_round_rect(rgb, x, y, pw, 13, 3, bg, bdr);
	draw_text(rgb, &font_sm, x + 4, y + 1, fg, txt);
	return x + pw + 4;
}

static void render_header(const OskState *st, uint8_t *rgb)
{
	fill_rect(rgb, 0, 0, OSK_W, 18, C_HDR);
	fill_rect(rgb, 0, 18, OSK_W, 1, C_DIV);

	int x = 4;
	if (st->flash_text[0]) {
		x = draw_pill(rgb, x, 2, st->flash_text, C_FLASH_BG, C_FLASH_BDR, C_FLASH_FG);
	} else {
		draw_text(rgb, &font_sm, x, 3, C_SKY,
			  st->page == OSK_PAGE_SYM ? "OSK:SYM" : "OSK:ABC");
		x += text_width(&font_sm, "OSK:ABC") + 6;
	}

	if (st->ctrl == OSK_MOD_ONESHOT)
		x = draw_pill(rgb, x, 2, "CTRL", C_MOD1_BG, C_MOD1_BDR, C_TXT);
	else if (st->ctrl == OSK_MOD_LOCKED)
		x = draw_pill(rgb, x, 2, "CTRL*", C_MOD2_BG, C_MOD2_BDR, C_TXT);

	if (st->alt == OSK_MOD_ONESHOT)
		x = draw_pill(rgb, x, 2, "ALT", C_MOD1_BG, C_MOD1_BDR, C_TXT);
	else if (st->alt == OSK_MOD_LOCKED)
		x = draw_pill(rgb, x, 2, "ALT*", C_MOD2_BG, C_MOD2_BDR, C_TXT);

	if (st->shift == OSK_MOD_ONESHOT)
		x = draw_pill(rgb, x, 2, "SHF", C_MOD1_BG, C_MOD1_BDR, C_TXT);
	else if (st->shift == OSK_MOD_LOCKED)
		x = draw_pill(rgb, x, 2, "CAPS", C_MOD2_BG, C_MOD2_BDR, C_TXT);

	const char *hint = (st->page == OSK_PAGE_SYM)
				   ? "L+B:^C L+X:^D R:ABC"
				   : "L+B:^C L+X:^D R:SYM";
	int hw = text_width(&font_sm, hint);
	if (x + hw + 6 <= OSK_W) {
		draw_text(rgb, &font_sm, OSK_W - hw - 4, 3, C_TXT_MUTED, hint);
	} else {
		const char *sh = "L+B:^C";
		int sw = text_width(&font_sm, sh);
		if (x + sw + 4 <= OSK_W)
			draw_text(rgb, &font_sm, OSK_W - sw - 4, 3, C_TXT_MUTED, sh);
	}
}

static void render_status_card(const OskState *st, uint8_t *rgb)
{
	fill_rect(rgb, 0, 0, OSK_W, OSK_H, C_BG);
	fill_rect(rgb, 0, 0, OSK_W, 24, C_HDR);
	fill_rect(rgb, 0, 24, OSK_W, 1, C_DIV);
	draw_text(rgb, &font_md, 10, 6, C_TXT, "linux3ds-enhanced  -  Console Ready");

	fill_round_rect(rgb, 14, 40, OSK_W - 28, 150, 6, C_HDR, C_KEY_BDR);
	draw_text(rgb, &font_md, 26, 54, C_SKY, "Hardware Shortcuts");
	draw_text(rgb, &font_sm, 26, 76,  C_TXT_SUB, "D-Pad              Arrow keys");
	draw_text(rgb, &font_sm, 26, 92,  C_TXT_SUB, "L + B (or SEL+B)   Ctrl+C (interrupt)");
	draw_text(rgb, &font_sm, 26, 108, C_TXT_SUB, "L + X (or SEL+X)   Ctrl+D (EOF)");
	draw_text(rgb, &font_sm, 26, 124, C_TXT_SUB, "L + Y (or SEL+Y)   Ctrl+Z (suspend)");
	draw_text(rgb, &font_sm, 26, 140, C_TXT_SUB, "L + A (or SEL+A)   Ctrl+L (clear)");
	draw_text(rgb, &font_sm, 26, 162, C_TXT_MUTED, "Commands: wifi status | home | bye");

	if (st->flash_text[0])
		draw_pill(rgb, OSK_W - 108, 5, st->flash_text, C_FLASH_BG, C_FLASH_BDR, C_FLASH_FG);

	const char *tap = "Tap anywhere to open touch keyboard";
	int tw = text_width(&font_md, tap);
	draw_text(rgb, &font_md, (OSK_W - tw) / 2, 208, C_DIV, tap);
}

static void render_pad_card(const OskState *st, uint8_t *rgb)
{
	fill_rect(rgb, 0, 0, OSK_W, OSK_H, C_BG);
	fill_rect(rgb, 0, 0, OSK_W, 24, C_HDR);
	fill_rect(rgb, 0, 24, OSK_W, 1, C_DIV);
	draw_text(rgb, &font_md, 10, 6, C_TXT, "Trackpad");
	draw_text(rgb, &font_sm, 92, 8, C_TXT_MUTED, "SELECT or Keyboard = type");

	/* pad area */
	fill_round_rect(rgb, 4, OSK_PAD_TOP + 2, OSK_PAD_SCROLL_X - 8,
			OSK_PAD_BOTTOM - OSK_PAD_TOP - 4, 8, C_HDR, C_KEY_BDR);
	draw_text(rgb, &font_sm, 16, 40,  C_TXT_SUB, "Drag = move pointer   Tap = click");
	draw_text(rgb, &font_sm, 16, 58,  C_TXT_SUB, "Circle pad = pointer   A = click");
	draw_text(rgb, &font_sm, 16, 76,  C_TXT_SUB, "B = right click   X / Y = wheel");
	draw_text(rgb, &font_sm, 16, 94,  C_TXT_SUB, "L + circle pad = scroll");
	draw_text(rgb, &font_sm, 16, 160, C_TXT_MUTED, "SELECT + START = quit");

	/* scroll strip */
	fill_round_rect(rgb, OSK_PAD_SCROLL_X, OSK_PAD_TOP + 2, OSK_W - OSK_PAD_SCROLL_X - 4,
			OSK_PAD_BOTTOM - OSK_PAD_TOP - 4, 6, C_SPEC_BG, C_SPEC_BDR);
	draw_icon(rgb, OSK_ICON_UP, (OSK_PAD_SCROLL_X + OSK_W - 4) / 2, OSK_PAD_TOP + 20, C_TXT_SUB);
	draw_icon(rgb, OSK_ICON_UP, (OSK_PAD_SCROLL_X + OSK_W - 4) / 2, OSK_PAD_TOP + 28, C_TXT_SUB);
	draw_icon(rgb, OSK_ICON_DOWN, (OSK_PAD_SCROLL_X + OSK_W - 4) / 2, OSK_PAD_BOTTOM - 28, C_TXT_SUB);
	draw_icon(rgb, OSK_ICON_DOWN, (OSK_PAD_SCROLL_X + OSK_W - 4) / 2, OSK_PAD_BOTTOM - 20, C_TXT_SUB);

	/* bottom buttons */
	static const struct { int x, w; OskPadZone z; const char *l; } b[] = {
		{   2, 102, OSK_PZ_LEFT,  "Left" },
		{ 108, 102, OSK_PZ_RIGHT, "Right" },
		{ 214, 104, OSK_PZ_KBD,   "Keyboard" },
	};
	for (size_t i = 0; i < sizeof(b) / sizeof(b[0]); i++) {
		bool hot = st->touch_down && st->pad_zone == (int)b[i].z;
		Rgb bg = hot ? C_PRESS_BG : (b[i].z == OSK_PZ_KBD ? C_ENT_BG : C_SPEC_BG);
		Rgb bd = hot ? C_PRESS_BDR : (b[i].z == OSK_PZ_KBD ? C_ENT_BDR : C_SPEC_BDR);
		Rgb fg = b[i].z == OSK_PZ_KBD ? C_ENT_FG : C_TXT;
		fill_round_rect(rgb, b[i].x, OSK_PAD_BOTTOM + 2, b[i].w, OSK_H - OSK_PAD_BOTTOM - 4,
				6, bg, bd);
		int tw = text_width(&font_md, b[i].l);
		draw_text(rgb, &font_md, b[i].x + (b[i].w - tw) / 2, OSK_PAD_BOTTOM + 15, fg, b[i].l);
	}
	if (st->flash_text[0])
		draw_pill(rgb, OSK_W - 108, 5, st->flash_text, C_FLASH_BG, C_FLASH_BDR, C_FLASH_FG);
}

void osk_set_mode(OskState *st, OskDisplayMode mode)
{
	if (st->mode == mode)
		return;
	st->mode = mode;
	st->pressed_idx = -1;
	st->next_repeat_ms = 0;
	st->touch_down = false;
	st->dirty = true;
}

void osk_render_rgb(OskState *st, uint8_t *rgb, uint64_t now_ms)
{
	(void)now_ms;
	st->dirty = false;

	if (st->mode == OSK_MODE_DIM) {
		memset(rgb, 0, (size_t)OSK_W * OSK_H * 3u);
		return;
	}
	if (st->mode == OSK_MODE_STATUS) {
		render_status_card(st, rgb);
		return;
	}
	if (st->mode == OSK_MODE_PAD) {
		render_pad_card(st, rgb);
		return;
	}

	fill_rect(rgb, 0, 0, OSK_W, OSK_H, C_BG);
	render_header(st, rgb);

	size_t n = 0;
	const OskKey *keys = osk_page_keys(st->page, &n);
	bool shifted = (st->shift != OSK_MOD_OFF);

	for (size_t i = 0; i < n; i++) {
		const OskKey *k = &keys[i];
		bool is_pressed = ((int)i == st->pressed_idx);

		OskModState mst = OSK_MOD_OFF;
		if (k->action == OSK_ACT_MOD_SHIFT)     mst = st->shift;
		else if (k->action == OSK_ACT_MOD_CTRL) mst = st->ctrl;
		else if (k->action == OSK_ACT_MOD_ALT)  mst = st->alt;

		Rgb bg = C_KEY_BG, bdr = C_KEY_BDR, fg = C_TXT;
		if (k->style == OSK_STYLE_SPEC) {
			bg = C_SPEC_BG; bdr = C_SPEC_BDR; fg = C_TXT_SUB;
		} else if (k->style == OSK_STYLE_SPACE) {
			bg = C_SPC_BG; bdr = C_KEY_BDR; fg = C_TXT_MUTED;
		} else if (k->style == OSK_STYLE_ENTER) {
			bg = C_ENT_BG; bdr = C_ENT_BDR; fg = C_ENT_FG;
		} else if (k->style == OSK_STYLE_DANGER) {
			bg = C_DNG_BG; bdr = C_DNG_BDR; fg = C_DNG_FG;
		}

		if (k->action == OSK_ACT_PAGE_TOGGLE && st->page == OSK_PAGE_SYM) {
			bg = (Rgb){ 0x0C, 0x3A, 0x56 };
			bdr = C_SKY;
			fg = C_TXT;
		}
		if (mst == OSK_MOD_ONESHOT) {
			bg = C_MOD1_BG; bdr = C_MOD1_BDR; fg = C_TXT;
		} else if (mst == OSK_MOD_LOCKED) {
			bg = C_MOD2_BG; bdr = C_MOD2_BDR; fg = C_TXT;
		}
		if (is_pressed) {
			bg = C_PRESS_BG; bdr = C_PRESS_BDR; fg = C_TXT;
		}

		/* Subtle 1 px drop shadow beneath unpressed keycaps */
		if (!is_pressed)
			fill_rect(rgb, k->x + 2, k->y + k->h, k->w - 4, 1, C_KEY_SHAD);

		fill_round_rect(rgb, k->x, k->y, k->w, k->h, 4, bg, bdr);

		/* Subtle sticky dot / locked bar indicator on modifiers */
		if (mst == OSK_MOD_ONESHOT) {
			fill_rect(rgb, k->x + k->w / 2 - 2, k->y + 4, 4, 2, C_MOD1_BDR);
		} else if (mst == OSK_MOD_LOCKED) {
			fill_rect(rgb, k->x + 6, k->y + k->h - 5, k->w - 12, 2, C_MOD2_BDR);
		}

		if (k->icon != OSK_ICON_NONE) {
			draw_icon(rgb, (OskIcon)k->icon,
				  k->x + k->w / 2, k->y + k->h / 2, fg);
			continue;
		}

		const char *lbl = (shifted && k->shift_lbl) ? k->shift_lbl : k->label;
		if (!lbl) continue;

		/* Tiny secondary shifted hint in top-right corner when unshifted */
		if (!shifted && k->sub_lbl && k->w >= 22) {
			int sw = text_width(&font_sm, k->sub_lbl);
			draw_text(rgb, &font_sm, k->x + k->w - sw - 2, k->y + 1,
				  is_pressed ? C_TXT : C_TXT_MUTED, k->sub_lbl);
		}

		const L3dsFont *f = &font_md;
		if (lbl[1] == '\0' && k->w >= 23)
			f = &font_lg;
		else if (text_width(&font_md, lbl) > k->w - 4)
			f = &font_sm;

		int tw = text_width(f, lbl);
		int tx = k->x + (k->w - tw) / 2;
		int ty = k->y + (k->h - f->cell_h) / 2;
		if (!shifted && k->sub_lbl && f == &font_lg)
			ty += 3;
		draw_text(rgb, f, tx, ty, fg, lbl);
	}
}

/* --------------------------------------------------------------------------
 * Rotated framebuffer blit: logical 320x240 landscape -> 240x320 portrait.
 * Matches arch/arm/mach-ctr/bottom_lcd.c:76:
 *   phys_col (row in simplefb) = x          (0..319)
 *   phys_x   (col in simplefb) = 239 - y    (0..239)
 * -------------------------------------------------------------------------- */
static inline uint32_t pack_channel(uint8_t v, uint32_t off, uint32_t len)
{
	if (len == 0) return 0;
	uint32_t scaled = (len >= 8) ? (uint32_t)v : ((uint32_t)v >> (8u - len));
	return scaled << off;
}

void osk_blit_rotated(const uint8_t *rgb, uint8_t *fb, const OskFbFmt *fmt)
{
	if (!rgb || !fb || !fmt)
		return;
	if (fmt->xres < OSK_H || fmt->yres < OSK_W)
		return;

	/* Fast path for standard 3DS bottom simplefb (24-bit r8g8b8 = BGR in memory). */
	if (fmt->bpp == 24 && fmt->r_off == 16 && fmt->g_off == 8 && fmt->b_off == 0) {
		for (int x = 0; x < OSK_W; x++) {
			uint8_t *dst = fb + (size_t)x * fmt->line_length;
			for (int py = 0; py < OSK_H; py++) {
				int y = (OSK_H - 1) - py;
				const uint8_t *src = rgb + ((size_t)y * OSK_W + (size_t)x) * 3u;
				dst[0] = src[2]; /* B */
				dst[1] = src[1]; /* G */
				dst[2] = src[0]; /* R */
				dst += 3;
			}
		}
		return;
	}

	uint32_t bpp_bytes = fmt->bpp / 8u;
	if (bpp_bytes < 2 || bpp_bytes > 4)
		return;

	for (int x = 0; x < OSK_W; x++) {
		uint8_t *row = fb + (size_t)x * fmt->line_length;
		for (int py = 0; py < OSK_H; py++) {
			int y = (OSK_H - 1) - py;
			const uint8_t *src = rgb + ((size_t)y * OSK_W + (size_t)x) * 3u;
			uint32_t px = pack_channel(src[0], fmt->r_off, fmt->r_len) |
				      pack_channel(src[1], fmt->g_off, fmt->g_len) |
				      pack_channel(src[2], fmt->b_off, fmt->b_len);
			uint8_t *dst = row + (size_t)py * bpp_bytes;
			dst[0] = (uint8_t)(px & 0xFFu);
			dst[1] = (uint8_t)((px >> 8) & 0xFFu);
			if (bpp_bytes >= 3) dst[2] = (uint8_t)((px >> 16) & 0xFFu);
			if (bpp_bytes == 4) dst[3] = (uint8_t)((px >> 24) & 0xFFu);
		}
	}
}

int osk_write_ppm(const char *path, const uint8_t *rgb)
{
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	fprintf(f, "P6\n%d %d\n255\n", OSK_W, OSK_H);
	size_t n = (size_t)OSK_W * OSK_H * 3u;
	size_t w = fwrite(rgb, 1, n, f);
	if (fclose(f) != 0 || w != n)
		return -1;
	return 0;
}
