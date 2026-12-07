/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "mouse_core.h"

#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>

const uint16_t mc_key_codes[] = { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE };
const unsigned mc_key_count = sizeof(mc_key_codes) / sizeof(mc_key_codes[0]);
const uint16_t mc_rel_codes[] = { REL_X, REL_Y, REL_WHEEL, REL_HWHEEL };
const unsigned mc_rel_count = sizeof(mc_rel_codes) / sizeof(mc_rel_codes[0]);

/* pixels per 33 ms report: fine control near the dead zone, fast at the rim */
static const int accel_tab[] = { 0, 1, 2, 3, 4, 6, 8, 10, 13, 16, 20, 24, 28, 32 };

int mc_accel(int v)
{
	int a = abs(v);
	int n = (int)(sizeof(accel_tab) / sizeof(accel_tab[0]));
	int out = a < n ? accel_tab[a] : accel_tab[n - 1];
	return v < 0 ? -out : out;
}

static void emit(McState *st, uint16_t type, uint16_t code, int32_t value)
{
	if (st->emit)
		st->emit(st->ctx, type, code, value);
	st->sent = true;
}

void mc_init(McState *st, McEmitFn fn, void *ctx)
{
	memset(st, 0, sizeof(*st));
	st->emit = fn;
	st->ctx = ctx;
}

static void wheel(McState *st, uint16_t code, int32_t v)
{
	if (v)
		emit(st, EV_REL, code, v);
}

void mc_rel(McState *st, uint16_t code, int32_t value)
{
	if (code != REL_X && code != REL_Y)
		return;
	if (st->l_held) {
		/* L + circle pad = scroll; pad down (REL_Y > 0) scrolls down */
		int *acc = code == REL_X ? &st->scroll_acc_x : &st->scroll_acc_y;
		*acc += value;
		while (*acc >= MC_SCROLL_STEP) {
			*acc -= MC_SCROLL_STEP;
			wheel(st, code == REL_X ? REL_HWHEEL : REL_WHEEL,
			      code == REL_X ? 1 : -1);
		}
		while (*acc <= -MC_SCROLL_STEP) {
			*acc += MC_SCROLL_STEP;
			wheel(st, code == REL_X ? REL_HWHEEL : REL_WHEEL,
			      code == REL_X ? -1 : 1);
		}
		return;
	}
	int d = mc_accel(value);
	if (d)
		emit(st, EV_REL, code, d);
}

static void set_button(McState *st, bool *state, uint16_t code, bool down)
{
	if (*state == down)
		return;
	*state = down;
	emit(st, EV_KEY, code, down ? 1 : 0);
}

static bool chord_mode(const McState *st)
{
	return st->l_held || st->sel_held;
}

void mc_key(McState *st, uint16_t code, int32_t value, uint64_t now_ms)
{
	bool down = value != 0;

	if (value == 2)
		return;		/* ignore key autorepeat */
	switch (code) {
	case BTN_TL:
		st->l_held = down;
		st->scroll_acc_x = st->scroll_acc_y = 0;
		return;
	case BTN_SELECT:
		st->sel_held = down;
		if (down && st->start_held)
			st->quit = true;
		return;
	case BTN_START:
		st->start_held = down;
		if (down && st->sel_held)
			st->quit = true;
		return;
	case BTN_A:
		if (down && chord_mode(st))
			return;
		set_button(st, &st->a_btn, BTN_LEFT, down);
		return;
	case BTN_B:
		if (down && chord_mode(st))
			return;
		set_button(st, &st->b_btn, BTN_RIGHT, down);
		return;
	case BTN_X:
	case BTN_Y: {
		int dir = code == BTN_X ? 1 : -1;
		if (!down) {
			if (st->wheel_held == dir)
				st->wheel_held = 0;
			return;
		}
		if (chord_mode(st))
			return;
		wheel(st, REL_WHEEL, dir);
		st->wheel_held = dir;
		st->wheel_next_ms = now_ms + MC_WHEEL_DELAY_MS;
		return;
	}
	default:
		return;
	}
}

void mc_sync(McState *st)
{
	if (!st->sent)
		return;
	st->sent = false;
	if (st->emit)
		st->emit(st->ctx, EV_SYN, SYN_REPORT, 0);
}

int mc_tick(McState *st, uint64_t now_ms)
{
	if (!st->wheel_held)
		return -1;
	if (now_ms >= st->wheel_next_ms) {
		wheel(st, REL_WHEEL, st->wheel_held);
		mc_sync(st);
		st->wheel_next_ms = now_ms + MC_WHEEL_REPEAT_MS;
	}
	return (int)(st->wheel_next_ms - now_ms);
}
