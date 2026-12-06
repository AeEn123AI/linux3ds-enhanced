/*
 * Linux fbdev + evdev surface for libnsfb (linux3ds-enhanced).
 *
 * libnsfb 0.2.x (NetSurf 3.10) ships no Linux framebuffer surface, so this
 * one was written for the Nintendo 3DS but works on any fbdev:
 *
 *  - NetSurf draws into a shadow buffer in the fb's native pixel format
 *    (16 or 32 bpp); update() copies the dirty box to /dev/fb0 with an
 *    optional rotation (the 3DS top screen is a 240x800 portrait buffer,
 *    shown with fbcon=rotate:1) and horizontal pixel doubling (the 800 px
 *    "wide mode" has half-width pixels, so 400x240 logical pixels look
 *    square).
 *  - Input comes from evdev: keyboards (incl. ctr-osk's uinput keyboard),
 *    the 3DS buttons (BTN_A.. + D-pad arrows), the circle pad (relative
 *    pointer) and the touchscreen (absolute pointer, tap = click,
 *    drag = scroll wheel).
 *  - The VT is put into KD_GRAPHICS and its keyboard into K_OFF while
 *    running so fbcon and the shell do not see anything; restored on exit.
 *
 * Environment (all optional):
 *  NSFB_FBDEV=/dev/fb0           framebuffer device
 *  NSFB_ROTATE=0|cw|ccw|ud       default: cw if the fb is portrait, else 0
 *  NSFB_XSCALE=1|2               default: 2 if the rotated fb is 800x240
 *  NSFB_TOUCH=pointer|off        initial touchscreen role (SELECT toggles)
 *  NSFB_OSK_PIDFILE=/run/ctr-osk.pid  ctr-osk to switch keyboard/touchpad
 *  NSFB_TTY=/dev/tty0            VT to put into graphics mode
 *  NSFB_FAKE_GEOM=WxHxBPP        testing: mmap NSFB_FBDEV as a plain file
 *
 * Licensed under the MIT License, like the rest of libnsfb.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>

#include "libnsfb.h"
#include "libnsfb_plot.h"
#include "libnsfb_plot_util.h"
#include "libnsfb_event.h"

#include "nsfb.h"
#include "surface.h"
#include "plot.h"
#include "cursor.h"

#define UNUSED(x) ((x) = (x))

#define MAX_DEVS 16
#define QLEN 64
#define TAP_MAX_MS 350
#define TAP_SLOP 10
#define SCROLL_STEP 14
#define CPAD_DEAD 24
#define CPAD_PERIOD_MS 20

enum rot { ROT_0, ROT_CW, ROT_CCW, ROT_UD };

struct evdev {
	int fd;
	bool touch;
	bool cpad;
	int amin[2], amax[2];
};

struct lpriv {
	int fbfd;
	uint8_t *fbmem;
	size_t fblen;
	int pw, ph, pbpp, pstride;	/* physical fb */
	enum rot rot;
	int xscale;

	struct evdev dev[MAX_DEVS];
	int ndev;

	nsfb_event_t q[QLEN];
	int qh, qt;

	/* pointer state */
	int px, py;
	bool touch_pointer;	/* touchscreen drives the pointer */
	bool t_down, t_seen, t_scrolling;
	int t_x, t_y, t_x0, t_y0, t_scroll_y;
	uint64_t t_ms0;
	int cpad_x, cpad_y;
	uint64_t cpad_next;
	bool sel_held, start_held;

	int ttyfd;
	int old_kdmode, old_kbmode;
	bool tty_ok;
};

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void q_push(struct lpriv *lp, enum nsfb_event_type_e type, int code, int x, int y)
{
	int n = (lp->qt + 1) % QLEN;
	if (n == lp->qh)
		return;	/* full: drop */
	nsfb_event_t *e = &lp->q[lp->qt];
	memset(e, 0, sizeof(*e));
	e->type = type;
	if (type == NSFB_EVENT_MOVE_ABSOLUTE || type == NSFB_EVENT_MOVE_RELATIVE) {
		e->value.vector.x = x;
		e->value.vector.y = y;
		e->value.vector.z = 0;
	} else if (type == NSFB_EVENT_CONTROL) {
		e->value.controlcode = (enum nsfb_control_e)code;
	} else {
		e->value.keycode = (enum nsfb_key_code_e)code;
	}
	lp->qt = n;
}

static bool q_pop(struct lpriv *lp, nsfb_event_t *ev)
{
	if (lp->qh == lp->qt)
		return false;
	*ev = lp->q[lp->qh];
	lp->qh = (lp->qh + 1) % QLEN;
	return true;
}

/* ------------------------------------------------------------------ */
/* VT handling                                                          */

static struct lpriv *g_lp;

static void tty_restore(void)
{
	struct lpriv *lp = g_lp;
	if (!lp || !lp->tty_ok)
		return;
	ioctl(lp->ttyfd, KDSKBMODE, lp->old_kbmode);
	ioctl(lp->ttyfd, KDSETMODE, lp->old_kdmode);
	lp->tty_ok = false;
}

static void on_fatal(int sig)
{
	tty_restore();
	signal(sig, SIG_DFL);
	raise(sig);
}

static void tty_setup(struct lpriv *lp)
{
	const char *tty = getenv("NSFB_TTY");
	lp->ttyfd = open(tty ? tty : "/dev/tty0", O_RDWR | O_CLOEXEC);
	if (lp->ttyfd < 0)
		return;
	if (ioctl(lp->ttyfd, KDGETMODE, &lp->old_kdmode) < 0 ||
	    ioctl(lp->ttyfd, KDGKBMODE, &lp->old_kbmode) < 0) {
		close(lp->ttyfd);
		lp->ttyfd = -1;
		return;
	}
	ioctl(lp->ttyfd, KDSETMODE, KD_GRAPHICS);
#ifdef K_OFF
	ioctl(lp->ttyfd, KDSKBMODE, K_OFF);
#endif
	lp->tty_ok = true;
	g_lp = lp;
	atexit(tty_restore);
	signal(SIGSEGV, on_fatal);
	signal(SIGABRT, on_fatal);
	signal(SIGBUS, on_fatal);
	signal(SIGFPE, on_fatal);
	signal(SIGTERM, on_fatal);
	signal(SIGINT, on_fatal);
}

/* ------------------------------------------------------------------ */
/* ctr-osk coordination: SIGUSR1 = show keyboard, SIGUSR2 = touchpad card */

static void osk_notify(struct lpriv *lp)
{
	const char *pf = getenv("NSFB_OSK_PIDFILE");
	FILE *f = fopen(pf ? pf : "/run/ctr-osk.pid", "r");
	int pid = 0;
	if (!f)
		return;
	if (fscanf(f, "%d", &pid) == 1 && pid > 1)
		kill(pid, lp->touch_pointer ? SIGUSR2 : SIGUSR1);
	fclose(f);
}

/* ------------------------------------------------------------------ */
/* evdev                                                                */

#define BITS_PER_LONG_ (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG_ - 1) / BITS_PER_LONG_)
static bool test_bit_(const unsigned long *b, int n)
{
	return (b[n / BITS_PER_LONG_] >> (n % BITS_PER_LONG_)) & 1;
}

static void evdev_scan(struct lpriv *lp)
{
	DIR *d = opendir("/dev/input");
	struct dirent *de;
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && lp->ndev < MAX_DEVS) {
		char path[300];
		unsigned long evbits[NLONGS(EV_MAX + 1)] = {0};
		unsigned long keybits[NLONGS(KEY_MAX + 1)] = {0};
		unsigned long absbits[NLONGS(ABS_MAX + 1)] = {0};
		if (strncmp(de->d_name, "event", 5) != 0)
			continue;
		snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits);
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
		struct evdev *ed = &lp->dev[lp->ndev];
		memset(ed, 0, sizeof(*ed));
		ed->fd = fd;
		if (test_bit_(evbits, EV_ABS) && test_bit_(absbits, ABS_X) &&
		    test_bit_(absbits, ABS_Y)) {
			struct input_absinfo ai;
			ed->touch = test_bit_(evbits, EV_KEY) && test_bit_(keybits, BTN_TOUCH);
			ed->cpad = !ed->touch;
			for (int a = 0; a < 2; a++) {
				memset(&ai, 0, sizeof(ai));
				ioctl(fd, EVIOCGABS(a ? ABS_Y : ABS_X), &ai);
				ed->amin[a] = ai.minimum;
				ed->amax[a] = ai.maximum > ai.minimum ? ai.maximum : ai.minimum + 1;
			}
		} else if (!test_bit_(evbits, EV_KEY)) {
			close(fd);
			continue;
		}
		lp->ndev++;
	}
	closedir(d);
}

static int map_key(int code)
{
	static const struct { int lk; int nk; } tab[] = {
		{ KEY_ESC, NSFB_KEY_ESCAPE }, { KEY_BACKSPACE, NSFB_KEY_BACKSPACE },
		{ KEY_TAB, NSFB_KEY_TAB }, { KEY_ENTER, NSFB_KEY_RETURN },
		{ KEY_KPENTER, NSFB_KEY_RETURN }, { KEY_SPACE, NSFB_KEY_SPACE },
		{ KEY_MINUS, NSFB_KEY_MINUS }, { KEY_EQUAL, NSFB_KEY_EQUALS },
		{ KEY_LEFTBRACE, NSFB_KEY_LEFTBRACKET }, { KEY_RIGHTBRACE, NSFB_KEY_RIGHTBRACKET },
		{ KEY_SEMICOLON, NSFB_KEY_SEMICOLON }, { KEY_APOSTROPHE, NSFB_KEY_QUOTE },
		{ KEY_GRAVE, NSFB_KEY_BACKQUOTE }, { KEY_BACKSLASH, NSFB_KEY_BACKSLASH },
		{ KEY_COMMA, NSFB_KEY_COMMA }, { KEY_DOT, NSFB_KEY_PERIOD },
		{ KEY_SLASH, NSFB_KEY_SLASH }, { KEY_DELETE, NSFB_KEY_DELETE },
		{ KEY_UP, NSFB_KEY_UP }, { KEY_DOWN, NSFB_KEY_DOWN },
		{ KEY_LEFT, NSFB_KEY_LEFT }, { KEY_RIGHT, NSFB_KEY_RIGHT },
		{ KEY_HOME, NSFB_KEY_HOME }, { KEY_END, NSFB_KEY_END },
		{ KEY_PAGEUP, NSFB_KEY_PAGEUP }, { KEY_PAGEDOWN, NSFB_KEY_PAGEDOWN },
		{ KEY_INSERT, NSFB_KEY_INSERT },
		{ KEY_LEFTSHIFT, NSFB_KEY_LSHIFT }, { KEY_RIGHTSHIFT, NSFB_KEY_RSHIFT },
		{ KEY_LEFTCTRL, NSFB_KEY_LCTRL }, { KEY_RIGHTCTRL, NSFB_KEY_RCTRL },
		{ KEY_LEFTALT, NSFB_KEY_LALT }, { KEY_RIGHTALT, NSFB_KEY_RALT },
	};
	static const char letters[] = "qwertyuiop\0\0\0\0asdfghjkl\0\0\0\0\0zxcvbnm";
	if (code >= KEY_1 && code <= KEY_9)
		return NSFB_KEY_1 + (code - KEY_1);
	if (code == KEY_0)
		return NSFB_KEY_0;
	if (code >= KEY_Q && code <= KEY_M) {
		char c = letters[code - KEY_Q];
		if (c)
			return c;
	}
	if (code >= KEY_F1 && code <= KEY_F10)
		return NSFB_KEY_F1 + (code - KEY_F1);
	for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
		if (tab[i].lk == code)
			return tab[i].nk;
	return NSFB_KEY_UNKNOWN;
}

static void clamp_ptr(nsfb_t *nsfb, struct lpriv *lp)
{
	if (lp->px < 0) lp->px = 0;
	if (lp->py < 0) lp->py = 0;
	if (lp->px >= nsfb->width) lp->px = nsfb->width - 1;
	if (lp->py >= nsfb->height) lp->py = nsfb->height - 1;
}

static void click(struct lpriv *lp)
{
	q_push(lp, NSFB_EVENT_KEY_DOWN, NSFB_KEY_MOUSE_1, 0, 0);
	q_push(lp, NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_1, 0, 0);
}

static void handle_button(nsfb_t *nsfb, struct lpriv *lp, int code, int val)
{
	bool down = val != 0;
	int nk;

	if (val == 2 && code >= BTN_MISC && code < KEY_OK)
		return;	/* no autorepeat for gamepad buttons */
	switch (code) {
	case BTN_SELECT:
		lp->sel_held = down;
		if (down && lp->start_held) {
			q_push(lp, NSFB_EVENT_CONTROL, NSFB_CONTROL_QUIT, 0, 0);
		} else if (!down) {
			/* SELECT tap: switch the bottom screen between the
			 * keyboard and the touchpad (pointer) role. */
			lp->touch_pointer = !lp->touch_pointer;
			lp->t_down = false;
			osk_notify(lp);
		}
		return;
	case BTN_START:
		lp->start_held = down;
		if (down && lp->sel_held)
			q_push(lp, NSFB_EVENT_CONTROL, NSFB_CONTROL_QUIT, 0, 0);
		return;
	case BTN_A:
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_1, 0, 0);
		return;
	case BTN_B:	/* back (see 0002 netsurf patch) */
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_BACKSPACE, 0, 0);
		return;
	case BTN_TL:
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_PAGEUP, 0, 0);
		return;
	case BTN_TR:
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_PAGEDOWN, 0, 0);
		return;
	case BTN_X:
		if (down) {	/* wheel up */
			q_push(lp, NSFB_EVENT_KEY_DOWN, NSFB_KEY_MOUSE_4, 0, 0);
			q_push(lp, NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_4, 0, 0);
		}
		return;
	case BTN_Y:
		if (down) {	/* wheel down */
			q_push(lp, NSFB_EVENT_KEY_DOWN, NSFB_KEY_MOUSE_5, 0, 0);
			q_push(lp, NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_5, 0, 0);
		}
		return;
	case BTN_LEFT:
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_1, 0, 0);
		return;
	case BTN_RIGHT:
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_3, 0, 0);
		return;
	default:
		break;
	}
	nk = map_key(code);
	if (nk != NSFB_KEY_UNKNOWN)
		q_push(lp, down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, nk, 0, 0);
	(void)nsfb;
}

static void touch_sync(nsfb_t *nsfb, struct lpriv *lp, struct evdev *ed, bool down, int rx, int ry)
{
	int x = (int)((long)(rx - ed->amin[0]) * nsfb->width / (ed->amax[0] - ed->amin[0] + 1));
	int y = (int)((long)(ry - ed->amin[1]) * nsfb->height / (ed->amax[1] - ed->amin[1] + 1));

	if (!lp->touch_pointer) {
		lp->t_down = false;
		return;
	}
	if (down && !lp->t_down) {
		lp->t_down = true;
		lp->t_scrolling = false;
		lp->t_x0 = lp->t_x = x;
		lp->t_y0 = lp->t_y = lp->t_scroll_y = y;
		lp->t_ms0 = now_ms();
		lp->px = x;
		lp->py = y;
		clamp_ptr(nsfb, lp);
		q_push(lp, NSFB_EVENT_MOVE_ABSOLUTE, 0, lp->px, lp->py);
	} else if (down) {
		lp->t_x = x;
		lp->t_y = y;
		if (!lp->t_scrolling &&
		    (abs(x - lp->t_x0) > TAP_SLOP || abs(y - lp->t_y0) > TAP_SLOP))
			lp->t_scrolling = true;
		if (lp->t_scrolling) {
			/* drag up = content moves up = scroll down (wheel 5) */
			while (y - lp->t_scroll_y >= SCROLL_STEP) {
				q_push(lp, NSFB_EVENT_KEY_DOWN, NSFB_KEY_MOUSE_4, 0, 0);
				q_push(lp, NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_4, 0, 0);
				lp->t_scroll_y += SCROLL_STEP;
			}
			while (lp->t_scroll_y - y >= SCROLL_STEP) {
				q_push(lp, NSFB_EVENT_KEY_DOWN, NSFB_KEY_MOUSE_5, 0, 0);
				q_push(lp, NSFB_EVENT_KEY_UP, NSFB_KEY_MOUSE_5, 0, 0);
				lp->t_scroll_y -= SCROLL_STEP;
			}
		}
	} else if (lp->t_down) {
		lp->t_down = false;
		if (!lp->t_scrolling && now_ms() - lp->t_ms0 <= TAP_MAX_MS)
			click(lp);
	}
}

static void read_dev(nsfb_t *nsfb, struct lpriv *lp, struct evdev *ed)
{
	struct input_event evs[32];
	for (;;) {
		ssize_t rd = read(ed->fd, evs, sizeof(evs));
		if (rd <= 0)
			break;
		for (size_t i = 0; i < (size_t)rd / sizeof(evs[0]); i++) {
			const struct input_event *ev = &evs[i];
			if (ed->touch) {
				if (ev->type == EV_KEY && ev->code == BTN_TOUCH) {
					lp->t_seen = ev->value != 0;
				} else if (ev->type == EV_ABS && ev->code == ABS_X) {
					lp->t_x = ev->value;
				} else if (ev->type == EV_ABS && ev->code == ABS_Y) {
					lp->t_y = ev->value;
				} else if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
					touch_sync(nsfb, lp, ed, lp->t_seen, lp->t_x, lp->t_y);
				} else if (ev->type == EV_REL && ev->code == REL_X) {
					/* the 3DS circle pad lives on the touch device */
					q_push(lp, NSFB_EVENT_MOVE_RELATIVE, 0, ev->value, 0);
				} else if (ev->type == EV_REL && ev->code == REL_Y) {
					q_push(lp, NSFB_EVENT_MOVE_RELATIVE, 0, 0, ev->value);
				}
				continue;
			}
			if (ed->cpad && ev->type == EV_ABS) {
				int mid0 = (ed->amin[0] + ed->amax[0]) / 2;
				int mid1 = (ed->amin[1] + ed->amax[1]) / 2;
				if (ev->code == ABS_X)
					lp->cpad_x = ev->value - mid0;
				else if (ev->code == ABS_Y)
					lp->cpad_y = ev->value - mid1;
				continue;
			}
			if (ev->type == EV_KEY)
				handle_button(nsfb, lp, ev->code, ev->value);
			else if (ev->type == EV_REL && ev->code == REL_X)
				q_push(lp, NSFB_EVENT_MOVE_RELATIVE, 0, ev->value, 0);
			else if (ev->type == EV_REL && ev->code == REL_Y)
				q_push(lp, NSFB_EVENT_MOVE_RELATIVE, 0, 0, ev->value);
		}
	}
}

static void cpad_tick(nsfb_t *nsfb, struct lpriv *lp)
{
	uint64_t t = now_ms();
	int dx = abs(lp->cpad_x) > CPAD_DEAD ? lp->cpad_x / 12 : 0;
	int dy = abs(lp->cpad_y) > CPAD_DEAD ? lp->cpad_y / 12 : 0;
	if ((dx || dy) && t >= lp->cpad_next) {
		lp->px += dx;
		lp->py -= dy;	/* circle pad up is positive */
		clamp_ptr(nsfb, lp);
		q_push(lp, NSFB_EVENT_MOVE_ABSOLUTE, 0, lp->px, lp->py);
		lp->cpad_next = t + CPAD_PERIOD_MS;
	}
}

/* ------------------------------------------------------------------ */
/* framebuffer                                                          */

static int linux_defaults(nsfb_t *nsfb)
{
	nsfb->width = 400;
	nsfb->height = 240;
	nsfb->format = NSFB_FMT_RGB565;
	select_plotters(nsfb);
	return 0;
}

static enum rot parse_rot(const char *s, int pw, int ph)
{
	if (!s || !*s)
		return ph > pw ? ROT_CW : ROT_0;
	if (!strcmp(s, "cw") || !strcmp(s, "1") || !strcmp(s, "90"))
		return ROT_CW;
	if (!strcmp(s, "ccw") || !strcmp(s, "3") || !strcmp(s, "270"))
		return ROT_CCW;
	if (!strcmp(s, "ud") || !strcmp(s, "2") || !strcmp(s, "180"))
		return ROT_UD;
	return ROT_0;
}

static int open_fb(struct lpriv *lp)
{
	const char *dev = getenv("NSFB_FBDEV");
	const char *fake = getenv("NSFB_FAKE_GEOM");
	if (!dev)
		dev = "/dev/fb0";
	lp->fbfd = open(dev, O_RDWR | O_CLOEXEC);
	if (lp->fbfd < 0) {
		fprintf(stderr, "nsfb-linux: cannot open %s: %s\n", dev, strerror(errno));
		return -1;
	}
	if (fake) {
		if (sscanf(fake, "%dx%dx%d", &lp->pw, &lp->ph, &lp->pbpp) != 3)
			return -1;
		lp->pstride = lp->pw * lp->pbpp / 8;
		lp->fblen = (size_t)lp->pstride * lp->ph;
		if (ftruncate(lp->fbfd, (off_t)lp->fblen) != 0)
			return -1;
	} else {
		struct fb_var_screeninfo var;
		struct fb_fix_screeninfo fix;
		if (ioctl(lp->fbfd, FBIOGET_VSCREENINFO, &var) < 0 ||
		    ioctl(lp->fbfd, FBIOGET_FSCREENINFO, &fix) < 0) {
			fprintf(stderr, "nsfb-linux: %s is not a framebuffer\n", dev);
			return -1;
		}
		lp->pw = (int)var.xres;
		lp->ph = (int)var.yres;
		lp->pbpp = (int)var.bits_per_pixel;
		lp->pstride = (int)fix.line_length;
		lp->fblen = fix.smem_len ? fix.smem_len : (size_t)lp->pstride * lp->ph;
	}
	if (lp->pbpp != 16 && lp->pbpp != 32) {
		fprintf(stderr, "nsfb-linux: %d bpp framebuffers are not supported\n", lp->pbpp);
		return -1;
	}
	lp->fbmem = mmap(NULL, lp->fblen, PROT_READ | PROT_WRITE, MAP_SHARED, lp->fbfd, 0);
	if (lp->fbmem == MAP_FAILED) {
		lp->fbmem = NULL;
		return -1;
	}
	return 0;
}

/* logical size of the fb after rotation, before x scaling */
static void rotated_size(const struct lpriv *lp, int *w, int *h)
{
	bool swap = lp->rot == ROT_CW || lp->rot == ROT_CCW;
	*w = swap ? lp->ph : lp->pw;
	*h = swap ? lp->pw : lp->ph;
}

static int alloc_shadow(nsfb_t *nsfb)
{
	size_t size = (size_t)nsfb->width * nsfb->height * nsfb->bpp / 8;
	uint8_t *p = realloc(nsfb->ptr, size);
	if (!p)
		return -1;
	memset(p, 0, size);
	nsfb->ptr = p;
	nsfb->linelen = nsfb->width * nsfb->bpp / 8;
	return 0;
}

static int linux_set_geometry(nsfb_t *nsfb, int width, int height, enum nsfb_format_e format)
{
	struct lpriv *lp = nsfb->surface_priv;
	if (width > 0)
		nsfb->width = width;
	if (height > 0)
		nsfb->height = height;
	/* The shadow buffer always uses the fb's native depth so update() is
	 * a plain (rotated) copy. Before initialise() we do not know it yet. */
	if (lp) {
		format = lp->pbpp == 16 ? NSFB_FMT_RGB565 : NSFB_FMT_XRGB8888;
	} else if (format == NSFB_FMT_ANY) {
		format = nsfb->format;
	}
	nsfb->format = format;
	select_plotters(nsfb);
	if (lp && nsfb->ptr)
		return alloc_shadow(nsfb);
	return 0;
}

static int linux_initialise(nsfb_t *nsfb)
{
	struct lpriv *lp = calloc(1, sizeof(*lp));
	const char *e;
	int rw, rh;

	if (!lp)
		return -1;
	lp->fbfd = -1;
	lp->ttyfd = -1;
	if (open_fb(lp) != 0) {
		if (lp->fbfd >= 0)
			close(lp->fbfd);
		free(lp);
		return -1;
	}
	lp->rot = parse_rot(getenv("NSFB_ROTATE"), lp->pw, lp->ph);
	rotated_size(lp, &rw, &rh);
	e = getenv("NSFB_XSCALE");
	lp->xscale = e ? atoi(e) : (rw >= 2 * rh + rh / 2 ? 2 : 1);	/* 800x240 */
	if (lp->xscale < 1 || lp->xscale > 2)
		lp->xscale = 1;

	/* clamp the requested geometry to what fits on the screen */
	if (nsfb->width <= 0 || nsfb->width * lp->xscale > rw)
		nsfb->width = rw / lp->xscale;
	if (nsfb->height <= 0 || nsfb->height > rh)
		nsfb->height = rh;

	nsfb->surface_priv = lp;
	linux_set_geometry(nsfb, nsfb->width, nsfb->height, NSFB_FMT_ANY);
	if (alloc_shadow(nsfb) != 0)
		return -1;

	/* clear the whole physical screen once */
	memset(lp->fbmem, 0, lp->fblen);

	e = getenv("NSFB_TOUCH");
	lp->touch_pointer = !(e && !strcmp(e, "off"));
	lp->px = nsfb->width / 2;
	lp->py = nsfb->height / 2;
	evdev_scan(lp);
	if (!getenv("NSFB_FAKE_GEOM"))
		tty_setup(lp);
	osk_notify(lp);
	fprintf(stderr, "nsfb-linux: fb %dx%d@%d rot=%d xscale=%d logical %dx%d, %d input devices\n",
		lp->pw, lp->ph, lp->pbpp, (int)lp->rot, lp->xscale,
		nsfb->width, nsfb->height, lp->ndev);
	return 0;
}

static int linux_finalise(nsfb_t *nsfb)
{
	struct lpriv *lp = nsfb->surface_priv;
	if (lp) {
		/* give the keyboard back to ctr-osk */
		lp->touch_pointer = false;
		osk_notify(lp);
		tty_restore();
		for (int i = 0; i < lp->ndev; i++)
			close(lp->dev[i].fd);
		if (lp->fbmem) {
			memset(lp->fbmem, 0, lp->fblen);
			munmap(lp->fbmem, lp->fblen);
		}
		if (lp->fbfd >= 0)
			close(lp->fbfd);
		if (lp->ttyfd >= 0)
			close(lp->ttyfd);
		if (g_lp == lp)
			g_lp = NULL;
		free(lp);
	}
	free(nsfb->ptr);
	nsfb->ptr = NULL;
	return 0;
}

/* logical (x,y) -> physical byte offset for horizontal sub-pixel s */
static inline size_t phys_off(const struct lpriv *lp, int x, int y, int s, int bypp)
{
	int rw, rh, X, Y, px, py;
	rotated_size(lp, &rw, &rh);
	X = x * lp->xscale + s;	/* rotated-space coordinates */
	Y = y;
	switch (lp->rot) {
	case ROT_CW:  px = lp->pw - 1 - Y; py = X; break;
	case ROT_CCW: px = Y; py = lp->ph - 1 - X; break;
	case ROT_UD:  px = lp->pw - 1 - X; py = lp->ph - 1 - Y; break;
	default:      px = X; py = Y; break;
	}
	(void)rw; (void)rh;
	return (size_t)py * lp->pstride + (size_t)px * bypp;
}

static void blit(nsfb_t *nsfb, struct lpriv *lp, const nsfb_bbox_t *b)
{
	int bypp = nsfb->bpp / 8;
	int x0 = b->x0 < 0 ? 0 : b->x0, y0 = b->y0 < 0 ? 0 : b->y0;
	int x1 = b->x1 > nsfb->width ? nsfb->width : b->x1;
	int y1 = b->y1 > nsfb->height ? nsfb->height : b->y1;

	if (lp->rot == ROT_0 && lp->xscale == 1) {
		for (int y = y0; y < y1; y++)
			memcpy(lp->fbmem + phys_off(lp, x0, y, 0, bypp),
			       nsfb->ptr + (size_t)y * nsfb->linelen + (size_t)x0 * bypp,
			       (size_t)(x1 - x0) * bypp);
		return;
	}
	for (int y = y0; y < y1; y++) {
		const uint8_t *src = nsfb->ptr + (size_t)y * nsfb->linelen;
		for (int x = x0; x < x1; x++) {
			for (int s = 0; s < lp->xscale; s++) {
				uint8_t *dst = lp->fbmem + phys_off(lp, x, y, s, bypp);
				if (bypp == 2)
					*(uint16_t *)dst = ((const uint16_t *)src)[x];
				else
					*(uint32_t *)dst = ((const uint32_t *)src)[x];
			}
		}
	}
}

static int linux_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	struct nsfb_cursor_s *cursor = nsfb->cursor;
	if (cursor && cursor->plotted && nsfb_plot_bbox_intersect(box, &cursor->loc))
		nsfb_cursor_clear(nsfb, cursor);
	return 0;
}

static int linux_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	struct lpriv *lp = nsfb->surface_priv;
	struct nsfb_cursor_s *cursor = nsfb->cursor;
	if (cursor && !cursor->plotted)
		nsfb_cursor_plot(nsfb, cursor);
	blit(nsfb, lp, box);
	return 0;
}

static int linux_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
	struct lpriv *lp = nsfb->surface_priv;
	nsfb_bbox_t redraw, fbarea;
	if (cursor && cursor->plotted) {
		nsfb_bbox_t loc = cursor->loc;
		loc.x0 -= cursor->hotspot_x;
		loc.y0 -= cursor->hotspot_y;
		loc.x1 -= cursor->hotspot_x;
		loc.y1 -= cursor->hotspot_y;
		nsfb_plot_add_rect(&cursor->savloc, &loc, &redraw);
		fbarea.x0 = 0;
		fbarea.y0 = 0;
		fbarea.x1 = nsfb->width;
		fbarea.y1 = nsfb->height;
		nsfb_plot_clip(&fbarea, &redraw);
		nsfb_cursor_clear(nsfb, cursor);
		nsfb_cursor_plot(nsfb, cursor);
		blit(nsfb, lp, &redraw);
	}
	return true;
}

static bool linux_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
	struct lpriv *lp = nsfb->surface_priv;
	uint64_t deadline = timeout >= 0 ? now_ms() + (uint64_t)timeout : 0;

	for (;;) {
		if (q_pop(lp, event))
			return true;
		cpad_tick(nsfb, lp);
		if (q_pop(lp, event))
			return true;

		struct pollfd pfd[MAX_DEVS];
		for (int i = 0; i < lp->ndev; i++) {
			pfd[i].fd = lp->dev[i].fd;
			pfd[i].events = POLLIN;
			pfd[i].revents = 0;
		}
		int wait;
		if (timeout < 0) {
			wait = -1;
		} else {
			uint64_t t = now_ms();
			wait = t >= deadline ? 0 : (int)(deadline - t);
		}
		bool cpad_active = abs(lp->cpad_x) > CPAD_DEAD || abs(lp->cpad_y) > CPAD_DEAD;
		if (cpad_active && (wait < 0 || wait > CPAD_PERIOD_MS))
			wait = CPAD_PERIOD_MS;
		int n = lp->ndev ? poll(pfd, (nfds_t)lp->ndev, wait) : 0;
		if (!lp->ndev && wait > 0)
			usleep((useconds_t)wait * 1000u);
		if (n > 0) {
			for (int i = 0; i < lp->ndev; i++)
				if (pfd[i].revents & POLLIN)
					read_dev(nsfb, lp, &lp->dev[i]);
		}
		if (q_pop(lp, event))
			return true;
		if (timeout >= 0 && now_ms() >= deadline && !cpad_active) {
			event->type = NSFB_EVENT_CONTROL;
			event->value.controlcode = NSFB_CONTROL_TIMEOUT;
			return true;
		}
		if (timeout == 0)
			return false;
	}
}

const nsfb_surface_rtns_t linux_rtns = {
	.defaults = linux_defaults,
	.initialise = linux_initialise,
	.finalise = linux_finalise,
	.input = linux_input,
	.claim = linux_claim,
	.update = linux_update,
	.cursor = linux_cursor,
	.geometry = linux_set_geometry,
};

NSFB_SURFACE_DEF(linux, NSFB_SURFACE_LINUX, &linux_rtns)
