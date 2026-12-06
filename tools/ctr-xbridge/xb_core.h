/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-xbridge core: pure helpers (no X, no devices) so they can be unit
 * tested on the build host.
 */
#ifndef XB_CORE_H
#define XB_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum xb_rot { XB_ROT_0, XB_ROT_CW, XB_ROT_CCW, XB_ROT_UD };

/* An X screen image as Xvfb -fbdir exposes it (XWD file in tmpfs). */
struct xb_src {
	int width, height;
	int bpp;		/* 16 or 32 */
	int stride;		/* bytes per line */
	size_t data_off;	/* offset of the pixels in the file */
};

/* The physical Linux framebuffer. */
struct xb_fb {
	uint8_t *mem;
	int pw, ph;		/* physical (unrotated) size */
	int bpp;		/* 16, 24 or 32 */
	int stride;
	enum xb_rot rot;
	int xscale;		/* 1, or 2 for the 3DS 800x240 wide mode */
};

struct xb_box {
	int x0, y0, x1, y1;	/* x1/y1 exclusive */
};

#define XB_MAX_DIRTY 16
struct xb_dirty {
	int n;
	struct xb_box r[XB_MAX_DIRTY];
};

/* Parse an XWD header (either byte order). Returns 0 on success. */
int xb_xwd_parse(const uint8_t *buf, size_t len, struct xb_src *out);

enum xb_rot xb_parse_rot(const char *s, int pw, int ph);

/* Logical size of the fb after rotation and x scaling. */
void xb_logical_size(const struct xb_fb *fb, int *w, int *h);

/* Copy (and convert/rotate/scale) box b of src into the framebuffer. */
void xb_blit(const struct xb_src *src, const uint8_t *srcmem,
	     const struct xb_fb *fb, const struct xb_box *b);

/* Dirty rectangle accumulator (merges into a bounding box when full). */
void xb_dirty_add(struct xb_dirty *d, int x0, int y0, int x1, int y1,
		  int w, int h);
void xb_dirty_clear(struct xb_dirty *d);

/* Map a raw absolute axis value to 0..size-1. */
int xb_abs_map(int raw, int min, int max, int size);

/* What a 3DS button does on the desktop. */
enum xb_action {
	XB_ACT_NONE,
	XB_ACT_KEY,		/* forward as an X key (evdev code + 8) */
	XB_ACT_BUTTON,		/* X pointer button (arg) */
	XB_ACT_WHEEL,		/* click X button arg (4/5) on press */
	XB_ACT_MODIFIER,	/* hold an X key while pressed (arg = evdev code) */
	XB_ACT_ESCAPE,		/* Escape key */
	XB_ACT_SELECT,		/* keyboard/touchpad toggle, quit combo */
	XB_ACT_START,		/* run the menu command, quit combo */
};

struct xb_binding {
	enum xb_action act;
	int arg;
};

struct xb_binding xb_button_binding(int evcode);

#endif
