/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "osk_core.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	uint16_t type;
	uint16_t code;
	int32_t value;
} RecEv;

typedef struct {
	RecEv ev[256];
	size_t n;
} RecBuf;

static void rec_emit(void *ctx, uint16_t type, uint16_t code, int32_t value)
{
	RecBuf *b = (RecBuf *)ctx;
	assert(b->n < 256);
	b->ev[b->n++] = (RecEv){ type, code, value };
}

static void tap_key_center(OskState *st, const OskKey *k, uint64_t t_ms)
{
	int cx = k->x + k->w / 2;
	int cy = k->y + k->h / 2;
	int32_t rx = (int32_t)((int64_t)cx * 4096 / OSK_W + 4);
	int32_t ry = (int32_t)((int64_t)cy * 4096 / OSK_H + 4);
	osk_touch_sync(st, true, rx, ry, t_ms);
	osk_touch_sync(st, false, rx, ry, t_ms + 30);
}

static const OskKey *find_label(OskPage page, const char *lbl)
{
	size_t n = 0;
	const OskKey *keys = osk_page_keys(page, &n);
	for (size_t i = 0; i < n; i++) {
		if (keys[i].label && strcmp(keys[i].label, lbl) == 0)
			return &keys[i];
	}
	return NULL;
}

static void expect_ev(const RecBuf *b, size_t idx, uint16_t type, uint16_t code, int32_t val)
{
	assert(idx < b->n);
	assert(b->ev[idx].type == type);
	assert(b->ev[idx].code == code);
	assert(b->ev[idx].value == val);
}

static void check_layouts(void)
{
	for (int p = 0; p < OSK_PAGE_COUNT; p++) {
		size_t n = 0;
		const OskKey *keys = osk_page_keys((OskPage)p, &n);
		assert(n > 40);
		for (size_t i = 0; i < n; i++) {
			const OskKey *a = &keys[i];
			assert(a->x >= 0 && a->y >= 19);
			assert(a->w >= 20 && a->h >= 36);
			assert(a->x + a->w <= OSK_W);
			assert(a->y + a->h <= OSK_H);
			assert(osk_hit_test((OskPage)p, a->x + a->w / 2, a->y + a->h / 2) == (int)i);
			for (size_t j = i + 1; j < n; j++) {
				const OskKey *b = &keys[j];
				bool sep = (a->x + a->w <= b->x) || (b->x + b->w <= a->x) ||
					   (a->y + a->h <= b->y) || (b->y + b->h <= a->y);
				assert(sep);
			}
		}
		/* Header strip never hits a key */
		assert(osk_hit_test((OskPage)p, 160, 8) == -1);
	}
}

static void test_layouts_bounds_and_no_overlap(void)
{
	OskState st;
	osk_init(&st, OSK_MODE_OSK, NULL, NULL);
	check_layouts();
	assert(find_label(OSK_PAGE_ABC, "Pad") == NULL);
	osk_enable_pad(&st, NULL, NULL);	/* layout with the Pad key */
	check_layouts();
	assert(find_label(OSK_PAGE_ABC, "Pad") != NULL);
	assert(find_label(OSK_PAGE_ABC, "Space")->w == 66);
	osk_init(&st, OSK_MODE_OSK, NULL, NULL);
	assert(find_label(OSK_PAGE_ABC, "Pad") == NULL);
}

static int32_t raw_x(int x) { return (int32_t)((int64_t)x * 4096 / OSK_W + 4); }
static int32_t raw_y(int y) { return (int32_t)((int64_t)y * 4096 / OSK_H + 4); }

static int count_ev(const RecBuf *b, uint16_t type, uint16_t code, int32_t *sum)
{
	int n = 0;
	*sum = 0;
	for (size_t i = 0; i < b->n; i++)
		if (b->ev[i].type == type && b->ev[i].code == code) {
			n++;
			*sum += b->ev[i].value;
		}
	return n;
}

static void test_trackpad(void)
{
	RecBuf kb = {0}, pb = {0};
	OskState st;
	int32_t sum;

	osk_init(&st, OSK_MODE_OSK, rec_emit, &kb);
	osk_enable_pad(&st, rec_emit, &pb);

	/* the Pad key switches to the trackpad, no key events */
	tap_key_center(&st, find_label(OSK_PAGE_ABC, "Pad"), 100);
	assert(st.mode == OSK_MODE_PAD && kb.n == 0 && pb.n == 0);

	/* drag right/down 40 px -> about 60 px of relative motion, no click */
	osk_touch_sync(&st, true, raw_x(100), raw_y(100), 200);
	for (int i = 1; i <= 4; i++)
		osk_touch_sync(&st, true, raw_x(100 + 10 * i), raw_y(100 + 5 * i), 200 + 33u * i);
	osk_touch_sync(&st, false, raw_x(140), raw_y(120), 400);
	assert(count_ev(&pb, EV_REL, REL_X, &sum) > 0 && sum >= 58 && sum <= 62);
	assert(count_ev(&pb, EV_REL, REL_Y, &sum) > 0 && sum >= 28 && sum <= 32);
	assert(count_ev(&pb, EV_KEY, BTN_LEFT, &sum) == 0);
	assert(kb.n == 0);

	/* tap = left click */
	pb.n = 0;
	osk_touch_sync(&st, true, raw_x(60), raw_y(60), 1000);
	osk_touch_sync(&st, false, raw_x(61), raw_y(60), 1080);
	assert(count_ev(&pb, EV_KEY, BTN_LEFT, &sum) == 2 && sum == 1);

	/* a long press without movement is not a click */
	pb.n = 0;
	osk_touch_sync(&st, true, raw_x(60), raw_y(60), 2000);
	osk_touch_sync(&st, false, raw_x(60), raw_y(60), 2600);
	assert(pb.n == 0);

	/* scroll strip: drag down 30 px = 2 wheel-down clicks */
	osk_touch_sync(&st, true, raw_x(300), raw_y(60), 3000);
	osk_touch_sync(&st, true, raw_x(300), raw_y(75), 3033);
	osk_touch_sync(&st, true, raw_x(300), raw_y(90), 3066);
	osk_touch_sync(&st, false, raw_x(300), raw_y(90), 3100);
	assert(count_ev(&pb, EV_REL, REL_WHEEL, &sum) == 2 && sum == -2);
	assert(count_ev(&pb, EV_KEY, BTN_LEFT, &sum) == 0);

	/* bottom Right button = right click; Keyboard returns to the OSK */
	pb.n = 0;
	osk_touch_sync(&st, true, raw_x(150), raw_y(220), 4000);
	osk_touch_sync(&st, false, raw_x(150), raw_y(220), 4050);
	assert(count_ev(&pb, EV_KEY, BTN_RIGHT, &sum) == 2 && sum == 1);
	osk_touch_sync(&st, true, raw_x(280), raw_y(220), 5000);
	osk_touch_sync(&st, false, raw_x(280), raw_y(220), 5050);
	assert(st.mode == OSK_MODE_OSK && kb.n == 0);

	/* SELECT tap toggles; SELECT+B (^C chord) and SELECT+START do not */
	osk_hw_button(&st, BTN_SELECT, 1, 6000);
	osk_hw_button(&st, BTN_SELECT, 0, 6100);
	assert(st.mode == OSK_MODE_PAD);
	osk_hw_button(&st, BTN_SELECT, 1, 6200);
	osk_hw_button(&st, BTN_B, 1, 6250);
	osk_hw_button(&st, BTN_B, 0, 6300);
	osk_hw_button(&st, BTN_SELECT, 0, 6350);
	assert(st.mode == OSK_MODE_PAD && kb.n > 0);	/* ^C sent, no toggle */
	osk_hw_button(&st, BTN_START, 1, 6400);
	osk_hw_button(&st, BTN_SELECT, 1, 6450);
	osk_hw_button(&st, BTN_SELECT, 0, 6500);
	osk_hw_button(&st, BTN_START, 0, 6550);
	assert(st.mode == OSK_MODE_PAD);
	osk_hw_button(&st, BTN_SELECT, 1, 6600);
	osk_hw_button(&st, BTN_SELECT, 0, 6650);
	assert(st.mode == OSK_MODE_OSK);

	/* without --pad, SELECT does nothing to the mode */
	osk_init(&st, OSK_MODE_OSK, rec_emit, &kb);
	osk_hw_button(&st, BTN_SELECT, 1, 7000);
	osk_hw_button(&st, BTN_SELECT, 0, 7050);
	assert(st.mode == OSK_MODE_OSK);
}

static void test_sticky_and_locked_modifiers(void)
{
	RecBuf b = {0};
	OskState st;
	osk_init(&st, OSK_MODE_OSK, rec_emit, &b);

	const OskKey *k_ctrl = find_label(OSK_PAGE_ABC, "Ctrl");
	const OskKey *k_alt  = find_label(OSK_PAGE_ABC, "Alt");
	const OskKey *k_shf  = find_label(OSK_PAGE_ABC, "Shf");
	const OskKey *k_c    = find_label(OSK_PAGE_ABC, "c");
	const OskKey *k_d    = find_label(OSK_PAGE_ABC, "d");
	const OskKey *k_z    = find_label(OSK_PAGE_ABC, "z");
	const OskKey *k_l    = find_label(OSK_PAGE_ABC, "l");
	assert(k_ctrl && k_alt && k_shf && k_c && k_d && k_z && k_l);
	/* The dedicated ^C key is gone; its space went to the home row. */
	assert(find_label(OSK_PAGE_ABC, "^C") == NULL);
	assert(find_label(OSK_PAGE_ABC, "a")->x == 2 && find_label(OSK_PAGE_ABC, "a")->w == 28);
	assert(find_label(OSK_PAGE_ABC, "Ent")->x + find_label(OSK_PAGE_ABC, "Ent")->w == 318);

	/* 1. Single-tap sticky Ctrl + c -> Ctrl down, SYN, C down, SYN, C up, SYN, Ctrl up, SYN */
	tap_key_center(&st, k_ctrl, 100);
	assert(st.ctrl == OSK_MOD_ONESHOT && b.n == 0);
	tap_key_center(&st, k_c, 200);
	assert(st.ctrl == OSK_MOD_OFF);
	assert(b.n == 8);
	expect_ev(&b, 0, EV_KEY, KEY_LEFTCTRL, 1);
	expect_ev(&b, 1, EV_SYN, SYN_REPORT, 0);
	expect_ev(&b, 2, EV_KEY, KEY_C, 1);
	expect_ev(&b, 3, EV_SYN, SYN_REPORT, 0);
	expect_ev(&b, 4, EV_KEY, KEY_C, 0);
	expect_ev(&b, 5, EV_SYN, SYN_REPORT, 0);
	expect_ev(&b, 6, EV_KEY, KEY_LEFTCTRL, 0);
	expect_ev(&b, 7, EV_SYN, SYN_REPORT, 0);

	/* 2. Sticky Ctrl + d, z, l all work and auto-clear */
	const OskKey *seq[3] = { k_d, k_z, k_l };
	const uint16_t exp[3] = { KEY_D, KEY_Z, KEY_L };
	for (int i = 0; i < 3; i++) {
		b.n = 0;
		tap_key_center(&st, k_ctrl, (uint64_t)(300 + i * 200));
		tap_key_center(&st, seq[i], (uint64_t)(400 + i * 200));
		assert(st.ctrl == OSK_MOD_OFF && b.n == 8);
		expect_ev(&b, 0, EV_KEY, KEY_LEFTCTRL, 1);
		expect_ev(&b, 2, EV_KEY, exp[i], 1);
		expect_ev(&b, 6, EV_KEY, KEY_LEFTCTRL, 0);
	}

	/* 3. Double-tap Ctrl locks across two keys, third tap unlocks */
	b.n = 0;
	tap_key_center(&st, k_ctrl, 1000);
	assert(st.ctrl == OSK_MOD_ONESHOT);
	tap_key_center(&st, k_ctrl, 1100);
	assert(st.ctrl == OSK_MOD_LOCKED);
	tap_key_center(&st, k_c, 1200);
	assert(st.ctrl == OSK_MOD_LOCKED && b.n == 8);
	tap_key_center(&st, k_d, 1300);
	assert(st.ctrl == OSK_MOD_LOCKED && b.n == 16);
	tap_key_center(&st, k_ctrl, 1400);
	assert(st.ctrl == OSK_MOD_OFF);

	/* 4. Combined sticky Ctrl + Alt + Shift + c */
	b.n = 0;
	tap_key_center(&st, k_ctrl, 2000);
	tap_key_center(&st, k_alt,  2100);
	tap_key_center(&st, k_shf,  2200);
	tap_key_center(&st, k_c,    2300);
	assert(st.ctrl == OSK_MOD_OFF && st.alt == OSK_MOD_OFF && st.shift == OSK_MOD_OFF);
	assert(b.n == 16);
	expect_ev(&b,  0, EV_KEY, KEY_LEFTCTRL, 1);
	expect_ev(&b,  2, EV_KEY, KEY_LEFTALT, 1);
	expect_ev(&b,  4, EV_KEY, KEY_LEFTSHIFT, 1);
	expect_ev(&b,  6, EV_KEY, KEY_C, 1);
	expect_ev(&b,  8, EV_KEY, KEY_C, 0);
	expect_ev(&b, 10, EV_KEY, KEY_LEFTSHIFT, 0);
	expect_ev(&b, 12, EV_KEY, KEY_LEFTALT, 0);
	expect_ev(&b, 14, EV_KEY, KEY_LEFTCTRL, 0);

}

static void test_pad_mode_ignores_touch(void)
{
	RecBuf b = {0};
	OskState st;
	osk_init(&st, OSK_MODE_OSK, rec_emit, &b);
	osk_set_mode(&st, OSK_MODE_PAD);
	assert(st.mode == OSK_MODE_PAD && st.dirty);
	const OskKey *k = find_label(OSK_PAGE_ABC, "q");
	tap_key_center(&st, k, 100);
	assert(b.n == 0);		/* no keys; no pointer without --pad */
	osk_set_mode(&st, OSK_MODE_OSK);
	tap_key_center(&st, k, 300);
	assert(b.n > 0);
}

static void test_sym_page_slide_cancel_and_repeat(void)
{
	RecBuf b = {0};
	OskState st;
	osk_init(&st, OSK_MODE_OSK, rec_emit, &b);

	/* Switch to SYM page via key */
	tap_key_center(&st, find_label(OSK_PAGE_ABC, "SYM"), 100);
	assert(st.page == OSK_PAGE_SYM);

	/* Shifted symbol '|' wraps KEY_BACKSLASH with KEY_LEFTSHIFT */
	const OskKey *k_pipe = find_label(OSK_PAGE_SYM, "|");
	assert(k_pipe != NULL);
	tap_key_center(&st, k_pipe, 200);
	assert(b.n == 8);
	expect_ev(&b, 0, EV_KEY, KEY_LEFTSHIFT, 1);
	expect_ev(&b, 2, EV_KEY, KEY_BACKSLASH, 1);
	expect_ev(&b, 6, EV_KEY, KEY_LEFTSHIFT, 0);

	/* Switch back to ABC */
	tap_key_center(&st, find_label(OSK_PAGE_SYM, "ABC"), 300);
	assert(st.page == OSK_PAGE_ABC);

	/* Slide off key into header cancels release */
	b.n = 0;
	const OskKey *k_a = find_label(OSK_PAGE_ABC, "a");
	osk_touch_sync(&st, true, (k_a->x + 10) * 4096 / OSK_W, (k_a->y + 10) * 4096 / OSK_H, 400);
	assert(st.pressed_idx >= 0);
	osk_touch_sync(&st, true, 160 * 4096 / OSK_W, 5 * 4096 / OSK_H, 420);
	assert(st.pressed_idx == -1);
	osk_touch_sync(&st, false, 160 * 4096 / OSK_W, 5 * 4096 / OSK_H, 440);
	assert(b.n == 0);

	/* Hold auto-repeat on Bksp suppresses duplicate on release */
	const OskKey *k_bs = find_label(OSK_PAGE_ABC, "Bksp");
	int32_t bx = (k_bs->x + 15) * 4096 / OSK_W;
	int32_t by = (k_bs->y + 15) * 4096 / OSK_H;
	osk_touch_sync(&st, true, bx, by, 1000);
	assert(osk_tick(&st, 1100) == 350);
	assert(b.n == 0);
	osk_tick(&st, 1450); /* repeat 1 */
	assert(b.n == 4 && b.ev[0].code == KEY_BACKSPACE);
	osk_tick(&st, 1540); /* repeat 2 */
	assert(b.n == 8);
	osk_touch_sync(&st, false, bx, by, 1560);
	assert(b.n == 8); /* no extra 3rd backspace on pen-up */
	assert(osk_tick(&st, 3000) == -1); /* sleeps forever when idle */
}

static void test_hw_buttons_and_rotated_blit(void)
{
	RecBuf b = {0};
	OskState st;
	osk_init(&st, OSK_MODE_OSK, rec_emit, &b);

	/* L + B -> Ctrl+C */
	osk_hw_button(&st, BTN_TL, 1, 100);
	osk_hw_button(&st, BTN_B,  1, 120);
	osk_hw_button(&st, BTN_B,  0, 140);
	osk_hw_button(&st, BTN_TL, 0, 160);
	assert(b.n == 8);
	expect_ev(&b, 0, EV_KEY, KEY_LEFTCTRL, 1);
	expect_ev(&b, 2, EV_KEY, KEY_C, 1);

	/* SELECT + X -> Ctrl+D */
	b.n = 0;
	osk_hw_button(&st, BTN_SELECT, 1, 200);
	osk_hw_button(&st, BTN_X, 1, 210);
	osk_hw_button(&st, BTN_X, 0, 220);
	osk_hw_button(&st, BTN_SELECT, 0, 230);
	assert(b.n == 8);
	expect_ev(&b, 2, EV_KEY, KEY_D, 1);

	/* D-pad events are NOT re-emitted (handled natively by hid_buttons) */
	b.n = 0;
	osk_hw_button(&st, KEY_UP, 1, 300);
	osk_hw_button(&st, KEY_UP, 0, 320);
	assert(b.n == 0);

	/* R toggles ABC <-> SYM */
	assert(st.page == OSK_PAGE_ABC);
	osk_hw_button(&st, BTN_TR, 1, 400);
	osk_hw_button(&st, BTN_TR, 0, 420);
	assert(st.page == OSK_PAGE_SYM);

	/* All emitted keycodes present in uinput keycode set */
	uint16_t codes[160];
	size_t nc = osk_all_keycodes(codes, 160);
	assert(nc > 50 && nc < 160);

	/* Verify 90 deg CW rotated blit matches bottom_lcd.c: ((239 - y) + x * 240) * 3 */
	uint8_t *rgb = calloc(OSK_W * OSK_H * 3u, 1);
	uint8_t *fb24 = calloc(OSK_H * OSK_W * 3u, 1);
	uint8_t *fb16 = calloc(OSK_H * OSK_W * 2u, 1);
	assert(rgb && fb24 && fb16);

	int tx = 17, ty = 5;
	rgb[(ty * OSK_W + tx) * 3 + 0] = 0xAA; /* R */
	rgb[(ty * OSK_W + tx) * 3 + 1] = 0xBB; /* G */
	rgb[(ty * OSK_W + tx) * 3 + 2] = 0xCC; /* B */

	OskFbFmt f24 = { 240, 320, 240 * 3, 24, 16, 8, 8, 8, 0, 8 };
	osk_blit_rotated(rgb, fb24, &f24);
	size_t off24 = (size_t)((239 - ty) + tx * 240) * 3u;
	assert(fb24[off24 + 0] == 0xCC);
	assert(fb24[off24 + 1] == 0xBB);
	assert(fb24[off24 + 2] == 0xAA);

	OskFbFmt f16 = { 240, 320, 240 * 2, 16, 11, 5, 5, 6, 0, 5 };
	osk_blit_rotated(rgb, fb16, &f16);
	size_t off16 = (size_t)((239 - ty) + tx * 240) * 2u;
	uint16_t p16 = (uint16_t)(fb16[off16] | (fb16[off16 + 1] << 8));
	uint16_t want16 = (uint16_t)(((0xAA >> 3) << 11) | ((0xBB >> 2) << 5) | (0xCC >> 3));
	assert(p16 == want16);

	/* Render check clears dirty flag and paints non-zero pixels */
	st.dirty = true;
	osk_render_rgb(&st, rgb, 500);
	assert(!st.dirty);
	size_t nonzero = 0;
	for (size_t i = 0; i < OSK_W * OSK_H * 3u; i++)
		if (rgb[i]) nonzero++;
	assert(nonzero > 100000);

	/* Status mode tap switches into OSK mode */
	osk_init(&st, OSK_MODE_STATUS, rec_emit, &b);
	osk_touch_sync(&st, true, 2000, 2000, 600);
	osk_touch_sync(&st, false, 2000, 2000, 640);
	assert(st.mode == OSK_MODE_OSK && st.dirty);

	free(rgb);
	free(fb24);
	free(fb16);
}

int main(void)
{
	test_layouts_bounds_and_no_overlap();
	printf("  [PASS] test_layouts_bounds_and_no_overlap\n");
	test_sticky_and_locked_modifiers();
	printf("  [PASS] test_sticky_and_locked_modifiers\n");
	test_sym_page_slide_cancel_and_repeat();
	printf("  [PASS] test_sym_page_slide_cancel_and_repeat\n");
	test_hw_buttons_and_rotated_blit();
	printf("  [PASS] test_hw_buttons_and_rotated_blit\n");
	test_pad_mode_ignores_touch();
	printf("  [PASS] test_pad_mode_ignores_touch\n");
	test_trackpad();
	printf("  [PASS] test_trackpad\n");
	printf("All 6 ctr-osk host unit test suites PASSED.\n");
	return 0;
}
