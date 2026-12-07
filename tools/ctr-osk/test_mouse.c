/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "mouse_core.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>

typedef struct { uint16_t type, code; int32_t value; } Ev;
static Ev evs[256];
static int nev;

static void rec(void *ctx, uint16_t type, uint16_t code, int32_t value)
{
	(void)ctx;
	assert(nev < 256);
	evs[nev++] = (Ev){ type, code, value };
}

static int sum(uint16_t type, uint16_t code, int *count)
{
	int s = 0, n = 0;
	for (int i = 0; i < nev; i++)
		if (evs[i].type == type && evs[i].code == code) {
			s += evs[i].value;
			n++;
		}
	if (count)
		*count = n;
	return s;
}

int main(void)
{
	McState st;
	int n;

	/* acceleration: monotonic, odd, fine near the dead zone */
	assert(mc_accel(0) == 0 && mc_accel(1) == 1 && mc_accel(-1) == -1);
	for (int v = 1; v < 20; v++) {
		assert(mc_accel(v) >= mc_accel(v - 1));
		assert(mc_accel(-v) == -mc_accel(v));
	}
	assert(mc_accel(10) >= 16 && mc_accel(99) == mc_accel(13));

	mc_init(&st, rec, NULL);
	mc_rel(&st, REL_X, 4);
	mc_rel(&st, REL_Y, -2);
	mc_sync(&st);
	assert(sum(EV_REL, REL_X, NULL) == mc_accel(4));
	assert(sum(EV_REL, REL_Y, NULL) == -2);
	assert(evs[nev - 1].type == EV_SYN);
	nev = 0;
	mc_sync(&st);
	assert(nev == 0);		/* no empty frames */

	/* A = left (held), B = right */
	mc_key(&st, BTN_A, 1, 0);
	mc_key(&st, BTN_A, 2, 10);	/* autorepeat ignored */
	mc_key(&st, BTN_A, 0, 20);
	mc_key(&st, BTN_B, 1, 30);
	mc_key(&st, BTN_B, 0, 40);
	assert(sum(EV_KEY, BTN_LEFT, &n) == 1 && n == 2);
	assert(sum(EV_KEY, BTN_RIGHT, &n) == 1 && n == 2);

	/* X = wheel up with repeat; Y = wheel down */
	nev = 0;
	mc_key(&st, BTN_X, 1, 1000);
	assert(sum(EV_REL, REL_WHEEL, NULL) == 1);
	assert(mc_tick(&st, 1100) == (int)MC_WHEEL_DELAY_MS - 100);
	mc_tick(&st, 1300);
	mc_tick(&st, 1390);
	assert(sum(EV_REL, REL_WHEEL, &n) == 3 && n == 3);
	mc_key(&st, BTN_X, 0, 1400);
	assert(mc_tick(&st, 2000) == -1);
	nev = 0;
	mc_key(&st, BTN_Y, 1, 3000);
	mc_key(&st, BTN_Y, 0, 3010);
	assert(sum(EV_REL, REL_WHEEL, NULL) == -1);

	/* L + circle pad = scroll, no pointer motion */
	nev = 0;
	mc_key(&st, BTN_TL, 1, 4000);
	for (int i = 0; i < 4; i++)
		mc_rel(&st, REL_Y, 3);	/* pad down */
	mc_rel(&st, REL_X, -7);
	assert(sum(EV_REL, REL_Y, NULL) == 0 && sum(EV_REL, REL_X, NULL) == 0);
	assert(sum(EV_REL, REL_WHEEL, NULL) == -2);
	assert(sum(EV_REL, REL_HWHEEL, NULL) == -1);

	/* chords: L+B is ctr-osk's ^C, not a right click; B release still ok */
	nev = 0;
	mc_key(&st, BTN_B, 1, 4100);
	mc_key(&st, BTN_B, 0, 4150);
	mc_key(&st, BTN_X, 1, 4200);
	mc_key(&st, BTN_X, 0, 4250);
	assert(sum(EV_KEY, BTN_RIGHT, &n) == 0 && n == 0);
	assert(sum(EV_REL, REL_WHEEL, &n) == 0 && n == 0);
	mc_key(&st, BTN_TL, 0, 4300);
	/* A held, then L pressed: release still reaches the consumer */
	mc_key(&st, BTN_A, 1, 4400);
	mc_key(&st, BTN_TL, 1, 4410);
	mc_key(&st, BTN_A, 0, 4420);
	mc_key(&st, BTN_TL, 0, 4430);
	assert(sum(EV_KEY, BTN_LEFT, &n) == 1 && n == 2);

	/* SELECT + START = quit, either order */
	assert(!st.quit);
	mc_key(&st, BTN_SELECT, 1, 5000);
	mc_key(&st, BTN_START, 1, 5010);
	assert(st.quit);
	st.quit = false;
	mc_key(&st, BTN_START, 0, 5020);
	mc_key(&st, BTN_SELECT, 0, 5030);
	mc_key(&st, BTN_START, 1, 5040);
	mc_key(&st, BTN_SELECT, 1, 5050);
	assert(st.quit);

	printf("  [PASS] test_mouse_core\n");
	return 0;
}
