/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-mouse core: turns the 3DS circle pad and face buttons into a plain
 * relative mouse (pure logic, no devices, so it is unit tested on the host).
 *
 *   circle pad        pointer (with acceleration)
 *   L + circle pad    scroll wheel (vertical and horizontal)
 *   A                 left button (hold to drag)
 *   B                 right button
 *   X / Y             wheel up / down (repeats while held)
 *   SELECT + START    quit request (MC_OUT_QUIT)
 *
 * While L or SELECT is held, A/B/X/Y belong to ctr-osk's Ctrl chords
 * (^L ^C ^D ^Z) and are not turned into mouse buttons.
 */
#ifndef CTR_MOUSE_CORE_H
#define CTR_MOUSE_CORE_H

#include <stdbool.h>
#include <stdint.h>

#define MC_WHEEL_DELAY_MS    300u
#define MC_WHEEL_REPEAT_MS    90u
#define MC_SCROLL_STEP         6	/* circle pad units per wheel click */

/* The kernel reports the circle pad as REL_X/REL_Y in units of 150 raw
 * counts (1..13) every 33 ms while it is pushed past its dead zone. */
int mc_accel(int v);

typedef void (*McEmitFn)(void *ctx, uint16_t type, uint16_t code, int32_t value);

typedef struct {
	bool l_held, sel_held, start_held;
	bool a_btn, b_btn;		/* mouse buttons currently down */
	int wheel_held;			/* +1 X held (up), -1 Y held (down), 0 */
	uint64_t wheel_next_ms;
	int scroll_acc_x, scroll_acc_y;
	bool quit;			/* SELECT+START seen (sticky) */
	bool sent;			/* events since the last SYN */
	McEmitFn emit;
	void *ctx;
} McState;

void mc_init(McState *st, McEmitFn emit, void *ctx);

/* EV_REL REL_X / REL_Y from the circle pad (touch device). */
void mc_rel(McState *st, uint16_t code, int32_t value);

/* EV_KEY from the 3DS button device. */
void mc_key(McState *st, uint16_t code, int32_t value, uint64_t now_ms);

/* End of an input frame: emits SYN_REPORT if anything was sent. */
void mc_sync(McState *st);

/* Wheel auto-repeat. Returns the next poll timeout in ms (-1 = none). */
int mc_tick(McState *st, uint64_t now_ms);

/* Codes the uinput mouse must advertise. */
extern const uint16_t mc_key_codes[];
extern const unsigned mc_key_count;
extern const uint16_t mc_rel_codes[];
extern const unsigned mc_rel_count;

#endif
