// SPDX-License-Identifier: GPL-2.0-or-later
/* Host unit tests for the ctr-xbridge core. */
#include "xb_core.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input-event-codes.h>

static void put32(uint8_t *p, uint32_t v, int be)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(be ? v >> (24 - 8 * i) : v >> (8 * i));
}

/* Build an XWD screen like Xvfb -fbdir does (big-endian header). */
static uint8_t *make_xwd(int w, int h, int bpp, int ncolors, int be, size_t *len,
			 struct xb_src *want)
{
	int hdr = 100 + 8;	/* 25 fields + window name */
	int stride = w * bpp / 8;
	size_t off = (size_t)hdr + (size_t)ncolors * 12;
	*len = off + (size_t)stride * h;
	uint8_t *b = calloc(1, *len);
	uint32_t f[25] = {0};
	f[0] = (uint32_t)hdr; f[1] = 7; f[2] = 2; f[3] = bpp == 32 ? 24 : 16;
	f[4] = (uint32_t)w; f[5] = (uint32_t)h; f[11] = (uint32_t)bpp;
	f[12] = (uint32_t)stride; f[19] = (uint32_t)ncolors;
	for (int i = 0; i < 25; i++)
		put32(b + 4 * i, f[i], be);
	want->width = w; want->height = h; want->bpp = bpp;
	want->stride = stride; want->data_off = off;
	return b;
}

static void test_xwd_parse(void)
{
	struct xb_src want, got;
	size_t len;
	for (int be = 0; be < 2; be++) {
		uint8_t *b = make_xwd(400, 240, 32, 256, be, &len, &want);
		assert(xb_xwd_parse(b, len, &got) == 0);
		assert(got.width == 400 && got.height == 240 && got.bpp == 32);
		assert(got.stride == 1600 && got.data_off == want.data_off);
		/* truncated file is rejected */
		assert(xb_xwd_parse(b, len - 1, &got) != 0);
		free(b);
	}
	uint8_t junk[200] = {0};
	assert(xb_xwd_parse(junk, sizeof(junk), &got) != 0);
	puts("  [PASS] xwd_parse");
}

/* 3DS top screen: 240x800 portrait RGB565, rotate CW, x2 -> 400x240 */
static void test_blit_3ds(void)
{
	struct xb_src s;
	size_t len;
	uint8_t *x = make_xwd(400, 240, 32, 0, 1, &len, &s);
	uint32_t *pix = (uint32_t *)(x + s.data_off);
	pix[0] = 0xff0000;			/* (0,0) red */
	pix[399] = 0x00ff00;			/* (399,0) green */
	pix[239 * 400 + 0] = 0x0000ff;		/* (0,239) blue */
	pix[10 * 400 + 20] = 0xffffff;		/* (20,10) white */

	struct xb_fb fb = { .pw = 240, .ph = 800, .bpp = 16, .stride = 480 };
	fb.mem = calloc(1, (size_t)fb.stride * fb.ph);
	fb.rot = xb_parse_rot(NULL, fb.pw, fb.ph);
	fb.xscale = 2;
	assert(fb.rot == XB_ROT_CW);
	int lw, lh;
	xb_logical_size(&fb, &lw, &lh);
	assert(lw == 400 && lh == 240);

	struct xb_box all = { 0, 0, 400, 240 };
	xb_blit(&s, x, &fb, &all);
	uint16_t *p = (uint16_t *)fb.mem;
	/* CW: rotated (X,Y) -> phys (px = pw-1-Y, py = X); X doubled */
#define AT(X, Y) p[(X) * 240 + (239 - (Y))]
	assert(AT(0, 0) == 0xf800 && AT(1, 0) == 0xf800);
	assert(AT(798, 0) == 0x07e0 && AT(799, 0) == 0x07e0);
	assert(AT(0, 239) == 0x001f && AT(1, 239) == 0x001f);
	assert(AT(40, 10) == 0xffff && AT(41, 10) == 0xffff);
	assert(AT(42, 10) == 0 && AT(39, 10) == 0);

	/* partial blit only touches its box */
	memset(fb.mem, 0, (size_t)fb.stride * fb.ph);
	struct xb_box b = { 20, 10, 21, 11 };
	xb_blit(&s, x, &fb, &b);
	assert(AT(40, 10) == 0xffff && AT(0, 0) == 0);
#undef AT
	free(fb.mem);
	free(x);
	puts("  [PASS] blit_3ds_cw_x2_rgb565");
}

static void test_blit_qemu(void)
{
	/* QEMU PL111: 640x480 XRGB8888, no rotation, x2 */
	struct xb_src s;
	size_t len;
	uint8_t *x = make_xwd(400, 240, 32, 0, 0, &len, &s);
	((uint32_t *)(x + s.data_off))[5 * 400 + 7] = 0x123456;
	struct xb_fb fb = { .pw = 1024, .ph = 768, .bpp = 32, .stride = 4096,
			    .rot = XB_ROT_0, .xscale = 2 };
	fb.mem = calloc(1, (size_t)fb.stride * fb.ph);
	struct xb_box all = { 0, 0, 400, 240 };
	xb_blit(&s, x, &fb, &all);
	uint32_t *p = (uint32_t *)fb.mem;
	assert(p[5 * 1024 + 14] == 0x123456 && p[5 * 1024 + 15] == 0x123456);
	free(fb.mem);
	free(x);
	puts("  [PASS] blit_rot0_xrgb8888");
}

static void test_dirty(void)
{
	struct xb_dirty d = {0};
	xb_dirty_add(&d, 0, 0, 10, 10, 400, 240);
	xb_dirty_add(&d, 5, 5, 20, 20, 400, 240);	/* overlaps -> merged */
	assert(d.n == 1 && d.r[0].x1 == 20 && d.r[0].y1 == 20);
	xb_dirty_add(&d, 300, 200, 500, 300, 400, 240);	/* clipped */
	assert(d.n == 2 && d.r[1].x1 == 400 && d.r[1].y1 == 240);
	xb_dirty_add(&d, -5, -5, 0, 0, 400, 240);	/* empty after clip */
	assert(d.n == 2);
	for (int i = 0; i < 40; i++)
		xb_dirty_add(&d, i * 9, 100, i * 9 + 2, 102, 400, 240);
	assert(d.n >= 1 && d.n <= XB_MAX_DIRTY);
	xb_dirty_clear(&d);
	assert(d.n == 0);
	puts("  [PASS] dirty_rects");
}

static void test_bindings(void)
{
	/* 3DS face/shoulder buttons are ctr-mouse's, mouse buttons are generic */
	assert(xb_button_binding(BTN_A).act == XB_ACT_NONE);
	assert(xb_button_binding(BTN_B).act == XB_ACT_NONE);
	assert(xb_button_binding(BTN_X).act == XB_ACT_NONE);
	assert(xb_button_binding(BTN_TL).act == XB_ACT_NONE);
	assert(xb_button_binding(BTN_TR).act == XB_ACT_NONE);
	assert(xb_button_binding(BTN_LEFT).act == XB_ACT_BUTTON && xb_button_binding(BTN_LEFT).arg == 1);
	assert(xb_button_binding(BTN_RIGHT).arg == 3);
	assert(xb_button_binding(BTN_MIDDLE).arg == 2);
	assert(xb_button_binding(BTN_SELECT).act == XB_ACT_SELECT);
	assert(xb_button_binding(BTN_START).act == XB_ACT_START);
	assert(xb_button_binding(KEY_UP).act == XB_ACT_KEY);
	assert(xb_button_binding(KEY_A).act == XB_ACT_KEY && xb_button_binding(KEY_A).arg == KEY_A);
	assert(xb_button_binding(BTN_TOUCH).act == XB_ACT_NONE);
	assert(xb_abs_map(0, 0, 4095, 400) == 0);
	assert(xb_abs_map(4095, 0, 4095, 400) == 399);
	assert(xb_abs_map(2048, 0, 4095, 240) == 120);
	assert(xb_abs_map(9999, 0, 4095, 240) == 239);
	puts("  [PASS] bindings_and_touch_map");
}

int main(void)
{
	test_xwd_parse();
	test_blit_3ds();
	test_blit_qemu();
	test_dirty();
	test_bindings();
	puts("All 5 ctr-xbridge core tests PASSED.");
	return 0;
}
