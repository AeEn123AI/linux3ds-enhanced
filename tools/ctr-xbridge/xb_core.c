// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ctr-xbridge core helpers. See xb_core.h.
 */
#include "xb_core.h"

#include <string.h>
#include <linux/input-event-codes.h>

static uint32_t rd32(const uint8_t *p, bool be)
{
	if (be)
		return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
		       (uint32_t)p[2] << 8 | p[3];
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[1] << 8 | p[0];
}

/* XWDFileHeader field indices (CARD32 each) */
enum {
	XWD_HEADER_SIZE, XWD_FILE_VERSION, XWD_PIXMAP_FORMAT, XWD_PIXMAP_DEPTH,
	XWD_PIXMAP_WIDTH, XWD_PIXMAP_HEIGHT, XWD_XOFFSET, XWD_BYTE_ORDER,
	XWD_BITMAP_UNIT, XWD_BITMAP_BIT_ORDER, XWD_BITMAP_PAD,
	XWD_BITS_PER_PIXEL, XWD_BYTES_PER_LINE, XWD_VISUAL_CLASS,
	XWD_RED_MASK, XWD_GREEN_MASK, XWD_BLUE_MASK, XWD_BITS_PER_RGB,
	XWD_COLORMAP_ENTRIES, XWD_NCOLORS, XWD_NFIELDS = 25
};
#define XWD_VERSION 7
#define XWD_COLOR_SIZE 12	/* sizeof(XWDColor) on the wire */

int xb_xwd_parse(const uint8_t *buf, size_t len, struct xb_src *out)
{
	bool be;
	uint32_t f[XWD_NFIELDS];

	if (!buf || len < XWD_NFIELDS * 4)
		return -1;
	if (rd32(buf + 4, true) == XWD_VERSION)
		be = true;
	else if (rd32(buf + 4, false) == XWD_VERSION)
		be = false;
	else
		return -1;
	for (int i = 0; i < XWD_NFIELDS; i++)
		f[i] = rd32(buf + 4 * i, be);
	if (f[XWD_PIXMAP_FORMAT] != 2 /* ZPixmap */)
		return -1;
	if (f[XWD_BITS_PER_PIXEL] != 16 && f[XWD_BITS_PER_PIXEL] != 32)
		return -1;
	if (f[XWD_PIXMAP_WIDTH] == 0 || f[XWD_PIXMAP_HEIGHT] == 0 ||
	    f[XWD_PIXMAP_WIDTH] > 4096 || f[XWD_PIXMAP_HEIGHT] > 4096)
		return -1;
	if (f[XWD_BYTES_PER_LINE] < f[XWD_PIXMAP_WIDTH] * f[XWD_BITS_PER_PIXEL] / 8)
		return -1;
	out->width = (int)f[XWD_PIXMAP_WIDTH];
	out->height = (int)f[XWD_PIXMAP_HEIGHT];
	out->bpp = (int)f[XWD_BITS_PER_PIXEL];
	out->stride = (int)f[XWD_BYTES_PER_LINE];
	out->data_off = (size_t)f[XWD_HEADER_SIZE] +
			(size_t)f[XWD_NCOLORS] * XWD_COLOR_SIZE;
	if (out->data_off + (size_t)out->stride * out->height > len)
		return -1;
	return 0;
}

enum xb_rot xb_parse_rot(const char *s, int pw, int ph)
{
	if (!s || !*s)
		return ph > pw ? XB_ROT_CW : XB_ROT_0;
	if (!strcmp(s, "cw") || !strcmp(s, "1") || !strcmp(s, "90"))
		return XB_ROT_CW;
	if (!strcmp(s, "ccw") || !strcmp(s, "3") || !strcmp(s, "270"))
		return XB_ROT_CCW;
	if (!strcmp(s, "ud") || !strcmp(s, "2") || !strcmp(s, "180"))
		return XB_ROT_UD;
	return XB_ROT_0;
}

void xb_logical_size(const struct xb_fb *fb, int *w, int *h)
{
	bool swap = fb->rot == XB_ROT_CW || fb->rot == XB_ROT_CCW;
	int rw = swap ? fb->ph : fb->pw;
	int rh = swap ? fb->pw : fb->ph;
	*w = rw / (fb->xscale > 0 ? fb->xscale : 1);
	*h = rh;
}

static inline uint32_t to_xrgb(uint32_t px, int srcbpp)
{
	if (srcbpp == 16) {
		uint32_t r = (px >> 11) & 0x1f, g = (px >> 5) & 0x3f, b = px & 0x1f;
		return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
	}
	return px & 0xffffff;
}

void xb_blit(const struct xb_src *src, const uint8_t *srcmem,
	     const struct xb_fb *fb, const struct xb_box *b)
{
	int lw, lh;
	int bypp = fb->bpp / 8;
	long base, dX, dY;

	xb_logical_size(fb, &lw, &lh);
	int x0 = b->x0 < 0 ? 0 : b->x0, y0 = b->y0 < 0 ? 0 : b->y0;
	int x1 = b->x1, y1 = b->y1;
	if (x1 > src->width) x1 = src->width;
	if (y1 > src->height) y1 = src->height;
	if (x1 > lw) x1 = lw;
	if (y1 > lh) y1 = lh;
	if (x0 >= x1 || y0 >= y1)
		return;

	/* byte offset of rotated-space pixel (X,Y) = base + X*dX + Y*dY */
	switch (fb->rot) {
	case XB_ROT_CW:
		base = (long)(fb->pw - 1) * bypp; dX = fb->stride; dY = -bypp;
		break;
	case XB_ROT_CCW:
		base = (long)(fb->ph - 1) * fb->stride; dX = -fb->stride; dY = bypp;
		break;
	case XB_ROT_UD:
		base = (long)(fb->ph - 1) * fb->stride + (long)(fb->pw - 1) * bypp;
		dX = -bypp; dY = -fb->stride;
		break;
	default:
		base = 0; dX = bypp; dY = fb->stride;
		break;
	}

	int xs = fb->xscale > 0 ? fb->xscale : 1;
	for (int y = y0; y < y1; y++) {
		const uint8_t *row = srcmem + src->data_off + (size_t)y * src->stride;
		long rowoff = base + (long)y * dY;
		for (int x = x0; x < x1; x++) {
			uint32_t px = src->bpp == 16 ? ((const uint16_t *)row)[x]
						     : ((const uint32_t *)row)[x];
			uint32_t c = to_xrgb(px, src->bpp);
			for (int s = 0; s < xs; s++) {
				uint8_t *d = fb->mem + rowoff + (long)(x * xs + s) * dX;
				if (bypp == 2) {
					*(uint16_t *)d = (uint16_t)(((c >> 8) & 0xf800) |
								    ((c >> 5) & 0x07e0) |
								    ((c >> 3) & 0x001f));
				} else if (bypp == 3) {
					d[0] = (uint8_t)c;
					d[1] = (uint8_t)(c >> 8);
					d[2] = (uint8_t)(c >> 16);
				} else {
					*(uint32_t *)d = c;
				}
			}
		}
	}
}

void xb_dirty_clear(struct xb_dirty *d)
{
	d->n = 0;
}

void xb_dirty_add(struct xb_dirty *d, int x0, int y0, int x1, int y1, int w, int h)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > w) x1 = w;
	if (y1 > h) y1 = h;
	if (x0 >= x1 || y0 >= y1)
		return;
	/* merge with an overlapping/touching box */
	for (int i = 0; i < d->n; i++) {
		struct xb_box *r = &d->r[i];
		if (x0 <= r->x1 && x1 >= r->x0 && y0 <= r->y1 && y1 >= r->y0) {
			if (x0 < r->x0) r->x0 = x0;
			if (y0 < r->y0) r->y0 = y0;
			if (x1 > r->x1) r->x1 = x1;
			if (y1 > r->y1) r->y1 = y1;
			return;
		}
	}
	if (d->n < XB_MAX_DIRTY) {
		d->r[d->n++] = (struct xb_box){ x0, y0, x1, y1 };
		return;
	}
	/* full: collapse everything into one bounding box */
	struct xb_box u = { x0, y0, x1, y1 };
	for (int i = 0; i < d->n; i++) {
		if (d->r[i].x0 < u.x0) u.x0 = d->r[i].x0;
		if (d->r[i].y0 < u.y0) u.y0 = d->r[i].y0;
		if (d->r[i].x1 > u.x1) u.x1 = d->r[i].x1;
		if (d->r[i].y1 > u.y1) u.y1 = d->r[i].y1;
	}
	d->n = 1;
	d->r[0] = u;
}

int xb_abs_map(int raw, int min, int max, int size)
{
	if (max <= min)
		return 0;
	long v = (long)(raw - min) * size / (max - min + 1);
	if (v < 0) v = 0;
	if (v >= size) v = size - 1;
	return (int)v;
}

struct xb_binding xb_button_binding(int code)
{
	switch (code) {
	case BTN_A:      return (struct xb_binding){ XB_ACT_BUTTON, 1 };
	case BTN_TR:     return (struct xb_binding){ XB_ACT_BUTTON, 3 };
	case BTN_B:      return (struct xb_binding){ XB_ACT_ESCAPE, 0 };
	case BTN_X:      return (struct xb_binding){ XB_ACT_WHEEL, 4 };
	case BTN_Y:      return (struct xb_binding){ XB_ACT_WHEEL, 5 };
	case BTN_TL:     return (struct xb_binding){ XB_ACT_MODIFIER, KEY_LEFTALT };
	case BTN_SELECT: return (struct xb_binding){ XB_ACT_SELECT, 0 };
	case BTN_START:  return (struct xb_binding){ XB_ACT_START, 0 };
	case BTN_LEFT:   return (struct xb_binding){ XB_ACT_BUTTON, 1 };
	case BTN_RIGHT:  return (struct xb_binding){ XB_ACT_BUTTON, 3 };
	case BTN_MIDDLE: return (struct xb_binding){ XB_ACT_BUTTON, 2 };
	default:
		break;
	}
	/* ordinary keys (incl. the D-pad arrows and ctr-osk's keyboard) */
	if (code > 0 && code < BTN_MISC)
		return (struct xb_binding){ XB_ACT_KEY, code };
	return (struct xb_binding){ XB_ACT_NONE, 0 };
}
