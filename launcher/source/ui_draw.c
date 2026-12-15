/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui.h"
#include "font_ui.h"

#include <string.h>

static inline void put_px(L3dsSurface *s, int x, int y, uint8_t r, uint8_t g, uint8_t b)
{
	if ((unsigned)x >= (unsigned)s->w || (unsigned)y >= (unsigned)s->h)
		return;
	size_t idx = ((size_t)x * (size_t)s->h + (size_t)(s->h - 1 - y)) * 3u;
	s->fb[idx + 0] = b;
	s->fb[idx + 1] = g;
	s->fb[idx + 2] = r;
}

static inline void blend_px(L3dsSurface *s, int x, int y,
			    uint8_t r, uint8_t g, uint8_t b, uint8_t alpha4)
{
	if (alpha4 == 0 || (unsigned)x >= (unsigned)s->w || (unsigned)y >= (unsigned)s->h)
		return;
	size_t idx = ((size_t)x * (size_t)s->h + (size_t)(s->h - 1 - y)) * 3u;
	if (alpha4 >= 15) {
		s->fb[idx + 0] = b;
		s->fb[idx + 1] = g;
		s->fb[idx + 2] = r;
		return;
	}
	unsigned a = alpha4;
	unsigned inv = 15u - a;
	s->fb[idx + 0] = (uint8_t)((b * a + s->fb[idx + 0] * inv + 7u) / 15u);
	s->fb[idx + 1] = (uint8_t)((g * a + s->fb[idx + 1] * inv + 7u) / 15u);
	s->fb[idx + 2] = (uint8_t)((r * a + s->fb[idx + 2] * inv + 7u) / 15u);
}

static inline uint8_t col_r(L3dsColor c) { return (uint8_t)((c >> 16) & 0xFFu); }
static inline uint8_t col_g(L3dsColor c) { return (uint8_t)((c >> 8) & 0xFFu); }
static inline uint8_t col_b(L3dsColor c) { return (uint8_t)(c & 0xFFu); }

void ui_fill_gradient_v(L3dsSurface *s, L3dsColor top, L3dsColor bot)
{
	int r0 = col_r(top), g0 = col_g(top), b0 = col_b(top);
	int dr = (int)col_r(bot) - r0;
	int dg = (int)col_g(bot) - g0;
	int db = (int)col_b(bot) - b0;
	int denom = s->h > 1 ? (s->h - 1) : 1;

	uint8_t col_lut[L3DS_SCR_H][3];
	for (int y = 0; y < s->h && y < L3DS_SCR_H; y++) {
		int ry = s->h - 1 - y;
		col_lut[ry][0] = (uint8_t)(b0 + (db * y) / denom);
		col_lut[ry][1] = (uint8_t)(g0 + (dg * y) / denom);
		col_lut[ry][2] = (uint8_t)(r0 + (dr * y) / denom);
	}
	size_t col_bytes = (size_t)s->h * 3u;
	for (int x = 0; x < s->w; x++)
		memcpy(s->fb + (size_t)x * col_bytes, col_lut, col_bytes);
}

/* Image as 0xRRGGBBA words (24-bit colour, 4-bit alpha), row-major. */
void ui_draw_image4(L3dsSurface *s, int x, int y, int w, int h, const uint32_t *px)
{
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			uint32_t v = px[j * w + i];
			blend_px(s, x + i, y + j, (uint8_t)(v >> 20), (uint8_t)(v >> 12),
				 (uint8_t)(v >> 4), (uint8_t)(v & 0xFu));
		}
}

void ui_fill_rect(L3dsSurface *s, int x, int y, int w, int h, L3dsColor col)
{
	if (w <= 0 || h <= 0)
		return;
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w > s->w ? s->w : x + w;
	int y1 = y + h > s->h ? s->h : y + h;
	uint8_t r = col_r(col), g = col_g(col), b = col_b(col);
	for (int cx = x0; cx < x1; cx++) {
		uint8_t *base = s->fb + ((size_t)cx * (size_t)s->h + (size_t)(s->h - y1)) * 3u;
		for (int i = 0; i < y1 - y0; i++) {
			base[0] = b;
			base[1] = g;
			base[2] = r;
			base += 3;
		}
	}
}

void ui_draw_hline(L3dsSurface *s, int x, int y, int w, L3dsColor col)
{
	ui_fill_rect(s, x, y, w, 1, col);
}

void ui_fill_round_rect(L3dsSurface *s, int x, int y, int w, int h, int rad,
			L3dsColor fill, L3dsColor border)
{
	if (w <= 0 || h <= 0)
		return;
	if (rad < 0) rad = 0;
	if (rad * 2 > w) rad = w / 2;
	if (rad * 2 > h) rad = h / 2;

	uint8_t fr = col_r(fill), fg = col_g(fill), fb = col_b(fill);
	uint8_t br = col_r(border), bg = col_g(border), bb = col_b(border);
	bool has_bdr = (border != 0xFF000000u && border != fill);
	int r_out_sq = rad * rad;
	int r_in_sq = (rad > 1) ? (rad - 1) * (rad - 1) : 0;

	for (int dy = 0; dy < h; dy++) {
		int py = y + dy;
		if ((unsigned)py >= (unsigned)s->h)
			continue;
		int cy = -1;
		if (dy < rad)
			cy = rad - 1 - dy;
		else if (dy >= h - rad)
			cy = dy - (h - rad);

		for (int dx = 0; dx < w; dx++) {
			int px = x + dx;
			if ((unsigned)px >= (unsigned)s->w)
				continue;
			int cx = -1;
			if (dx < rad)
				cx = rad - 1 - dx;
			else if (dx >= w - rad)
				cx = dx - (w - rad);

			if (cx >= 0 && cy >= 0) {
				int d2 = cx * cx + cy * cy;
				if (d2 > r_out_sq)
					continue;
				if (has_bdr && d2 >= r_in_sq)
					put_px(s, px, py, br, bg, bb);
				else
					put_px(s, px, py, fr, fg, fb);
			} else if (has_bdr && (dx == 0 || dx == w - 1 || dy == 0 || dy == h - 1)) {
				put_px(s, px, py, br, bg, bb);
			} else {
				put_px(s, px, py, fr, fg, fb);
			}
		}
	}
}

static const L3dsFont *pick_font(L3dsFontSize sz)
{
	switch (sz) {
	case L3DS_FONT_LG: return &font_lg;
	case L3DS_FONT_MD: return &font_md;
	default:           return &font_sm;
	}
}

int ui_text_width(L3dsFontSize sz, const char *text)
{
	if (!text)
		return 0;
	const L3dsFont *f = pick_font(sz);
	int w = 0;
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		unsigned c = *p;
		if (c < f->first || c > f->last)
			c = '?';
		w += f->adv[c - f->first];
	}
	return w;
}

static void draw_glyph(L3dsSurface *s, const L3dsFont *f, unsigned c,
		       int x, int y, uint8_t r, uint8_t g, uint8_t b)
{
	if (c < f->first || c > f->last)
		c = '?';
	size_t idx = (size_t)(c - f->first) * (size_t)f->cell_h * (size_t)f->row_bytes;
	const uint8_t *rows = f->bmp + idx;
	for (int ry = 0; ry < f->cell_h; ry++) {
		int py = y + ry;
		if ((unsigned)py >= (unsigned)s->h)
			continue;
		const uint8_t *row = rows + (size_t)ry * f->row_bytes;
		for (int bx = 0; bx < f->row_bytes; bx++) {
			uint8_t packed = row[bx];
			if (!packed)
				continue;
			int px = x + bx * 2;
			uint8_t hi = packed >> 4;
			uint8_t lo = packed & 0x0Fu;
			if (hi)
				blend_px(s, px, py, r, g, b, hi);
			if (lo && bx * 2 + 1 < f->cell_w)
				blend_px(s, px + 1, py, r, g, b, lo);
		}
	}
}

void ui_draw_text(L3dsSurface *s, int x, int y, L3dsFontSize sz,
		  L3dsColor col, const char *text)
{
	if (!text)
		return;
	const L3dsFont *f = pick_font(sz);
	uint8_t r = col_r(col), g = col_g(col), b = col_b(col);
	int cx = x;
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		unsigned c = *p;
		if (c < f->first || c > f->last)
			c = '?';
		if (c != ' ')
			draw_glyph(s, f, c, cx, y, r, g, b);
		cx += f->adv[c - f->first];
	}
}

void ui_draw_text_clip(L3dsSurface *s, int x, int y, int max_w,
		       L3dsFontSize sz, L3dsColor col, const char *text)
{
	if (!text || max_w <= 0)
		return;
	if (ui_text_width(sz, text) <= max_w) {
		ui_draw_text(s, x, y, sz, col, text);
		return;
	}
	const L3dsFont *f = pick_font(sz);
	int ell_w = ui_text_width(sz, "...");
	int lim = max_w - ell_w;
	uint8_t r = col_r(col), g = col_g(col), b = col_b(col);
	int cx = x;
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		unsigned c = *p;
		if (c < f->first || c > f->last)
			c = '?';
		int adv = f->adv[c - f->first];
		if (cx - x + adv > lim)
			break;
		if (c != ' ')
			draw_glyph(s, f, c, cx, y, r, g, b);
		cx += adv;
	}
	if (lim >= 0)
		ui_draw_text(s, cx, y, sz, col, "...");
}

int ui_draw_text_wrapped(L3dsSurface *s, int x, int y, int max_w, int max_lines,
			 int line_h, L3dsFontSize sz, L3dsColor col,
			 const char *text)
{
	if (!text || max_lines <= 0 || max_w <= 8)
		return 0;
	const L3dsFont *f = pick_font(sz);
	int lines = 0;
	const char *p = text;

	while (*p && lines < max_lines) {
		if (*p == '\n') {
			p++;
			lines++;
			continue;
		}
		char line[128];
		size_t len = 0;
		size_t last_space = 0;
		int w = 0;
		const char *q = p;
		while (*q && *q != '\n' && len + 1 < sizeof(line)) {
			unsigned c = (unsigned char)*q;
			if (c == '\r') { q++; continue; }
			if (c < f->first || c > f->last) c = '?';
			int adv = f->adv[c - f->first];
			if (w + adv > max_w && len > 0)
				break;
			if (*q == ' ')
				last_space = len;
			line[len++] = (char)c;
			w += adv;
			q++;
		}
		if (*q && *q != '\n' && last_space > 0 && lines + 1 < max_lines) {
			/* Rewind to last space for clean word wrap */
			q = p + last_space + 1;
			len = last_space;
		} else if (*q == '\n') {
			q++;
		}
		while (len > 0 && line[len - 1] == ' ')
			len--;
		line[len] = '\0';

		if (lines + 1 == max_lines && *q)
			ui_draw_text_clip(s, x, y + lines * line_h, max_w, sz, col, line);
		else
			ui_draw_text(s, x, y + lines * line_h, sz, col, line);
		p = q;
		lines++;
	}
	return lines;
}

void ui_draw_badge(L3dsSurface *s, int x, int y, const char *text,
		   L3dsColor bg, L3dsColor fg, L3dsColor border)
{
	int tw = ui_text_width(L3DS_FONT_SM, text);
	int bw = tw + 10;
	int bh = 15;
	ui_fill_round_rect(s, x, y, bw, bh, 4, bg, border);
	ui_draw_text(s, x + 5, y + 2, L3DS_FONT_SM, fg, text);
}

void ui_draw_wifi_icon(L3dsSurface *s, int cx, int cy, L3dsColor col)
{
	uint8_t r = col_r(col), g = col_g(col), b = col_b(col);
	ui_fill_rect(s, cx - 1, cy - 1, 3, 3, col);
	for (int rad = 4; rad <= 10; rad += 3) {
		for (int dx = -rad; dx <= rad; dx++) {
			for (int dy = -rad; dy <= 0; dy++) {
				int d2 = dx * dx + dy * dy;
				if (d2 >= (rad - 1) * (rad - 1) + 1 && d2 <= rad * rad + 1) {
					if (-dy >= (dx < 0 ? -dx : dx) * 3 / 4)
						put_px(s, cx + dx, cy + dy, r, g, b);
				}
			}
		}
	}
}

void ui_draw_progress_bar(L3dsSurface *s, int x, int y, int w, int h,
			  int done, int total, L3dsColor fill)
{
	ui_fill_round_rect(s, x, y, w, h, 4, COL_BG_TOP, COL_BORDER);
	if (total <= 0 || done <= 0)
		return;
	if (done > total) done = total;
	int fw = ((w - 4) * done) / total;
	if (fw > 0)
		ui_fill_round_rect(s, x + 2, y + 2, fw, h - 4, 3, fill, fill);
}
