// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ctr-xbridge: show an X screen on the Nintendo 3DS top screen and drive it
 * with the 3DS input devices.
 *
 * Why not Xorg + xf86-video-fbdev: the 3DS top screen runs in the 800x240
 * "wide" mode whose pixels are half as wide as they are tall. Xorg's fbdev
 * driver can rotate but cannot scale, so every window, icon and glyph would
 * be squashed to half width. Instead the desktop runs on Xvfb at the real
 * 400x240 aspect (-fbdir puts its framebuffer in a tmpfs file) and this
 * daemon copies only the damaged rectangles (XDAMAGE) to /dev/fb0, rotated
 * and with every pixel doubled horizontally. Input from evdev is injected
 * with XTEST:
 *
 *   touchscreen    absolute pointer, finger down = left button held
 *                  (only while the bottom screen is the touchpad)
 *   circle pad     pointer motion
 *   A / R          left / right mouse button
 *   B              Escape
 *   X / Y          scroll wheel up / down
 *   L (hold)       Alt  (L + drag moves a window, like Alt + drag)
 *   D-pad          arrow keys
 *   START          applications menu (XB_START_CMD)
 *   SELECT         bottom screen: touchpad <-> ctr-osk keyboard
 *   SELECT+START   leave the desktop (exit status 0)
 *   any keyboard   (ctr-osk's uinput keyboard, USB) forwarded as X keys
 *
 * The VT is put into KD_GRAPHICS / K_OFF while running so neither fbcon nor
 * the shell on tty1 sees the screen or the keys.
 *
 * Environment (all optional):
 *   DISPLAY            X display (default :0)
 *   XB_XWD             Xvfb screen file (default /tmp/.l3ds-x/Xvfb_screen0)
 *   XB_FBDEV           framebuffer (default /dev/fb0)
 *   XB_ROTATE          0|cw|ccw|ud (default: cw if the fb is portrait)
 *   XB_XSCALE          1|2 (default 2 if the rotated fb is 800x240-ish)
 *   XB_TTY             VT to switch to graphics (default /dev/tty0)
 *   XB_OSK_PIDFILE     ctr-osk pid file (default /run/ctr-osk.pid)
 *   XB_START_CMD       command for START (default xfce4-popup-applicationsmenu)
 *   XB_START_KEYS      instead: evdev key codes to press for START, e.g.
 *                      "29,1" = Ctrl+Esc (IceWM start menu)
 *   XB_TOUCH           pointer|off: initial bottom screen role (default pointer)
 *   XB_FAKE_GEOM       WxHxBPP: testing, XB_FBDEV is a plain file
 */
#define _GNU_SOURCE
#include "xb_core.h"

#include <X11/Xlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/XTest.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVS 16
#define FRAME_MS 33		/* at most ~30 screen updates per second */
#define RESCAN_MS 2000		/* look for new input devices (ctr-osk) */
#define IDLE_MS 4000		/* log "screen idle" after 4 s without damage */
#define MAX_IDLE_LOGS 12
#define CURSOR_BOX 24

struct dev {
	int fd;
	char path[64];
	bool touch;		/* ABS_X/ABS_Y + BTN_TOUCH */
	int amin[2], amax[2];
};

static struct {
	Display *dpy;
	int dmg_event;
	Damage damage;
	XserverRegion parts;

	struct xb_src src;
	uint8_t *srcmem;
	size_t srclen;

	struct xb_fb fb;
	size_t fblen;
	int lw, lh;		/* logical screen = X screen */

	struct dev dev[MAX_DEVS];
	int ndev;

	struct xb_dirty dirty;
	uint64_t last_frame, last_damage, t0;
	bool first_logged, busy;
	int idle_logs;

	int px, py;		/* pointer */
	bool touch_pointer, t_down, t_seen;
	int t_x, t_y;
	bool sel_held, start_held, quit;

	int ttyfd, old_kdmode, old_kbmode;
	bool tty_ok;
	const char *osk_pidfile;
} g;

static volatile sig_atomic_t g_stop;

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static double uptime_s(void)
{
	double up = 0;
	FILE *f = fopen("/proc/uptime", "r");
	if (f) {
		if (fscanf(f, "%lf", &up) != 1)
			up = 0;
		fclose(f);
	}
	return up;
}

static const char *env_or(const char *k, const char *def)
{
	const char *v = getenv(k);
	return v && *v ? v : def;
}

/* ------------------------------------------------------------------ */
/* VT                                                                   */

static void tty_restore(void)
{
	if (!g.tty_ok)
		return;
	ioctl(g.ttyfd, KDSKBMODE, g.old_kbmode);
	ioctl(g.ttyfd, KDSETMODE, g.old_kdmode);
	g.tty_ok = false;
}

static void tty_setup(void)
{
	g.ttyfd = open(env_or("XB_TTY", "/dev/tty0"), O_RDWR | O_CLOEXEC);
	if (g.ttyfd < 0)
		return;
	if (ioctl(g.ttyfd, KDGETMODE, &g.old_kdmode) < 0 ||
	    ioctl(g.ttyfd, KDGKBMODE, &g.old_kbmode) < 0) {
		close(g.ttyfd);
		g.ttyfd = -1;
		return;
	}
	ioctl(g.ttyfd, KDSETMODE, KD_GRAPHICS);
#ifdef K_OFF
	ioctl(g.ttyfd, KDSKBMODE, K_OFF);
#endif
	g.tty_ok = true;
}

static void on_fatal(int sig)
{
	tty_restore();
	signal(sig, SIG_DFL);
	raise(sig);
}

static void on_term(int sig)
{
	(void)sig;
	g_stop = 1;
}

/* ------------------------------------------------------------------ */
/* ctr-osk: SIGUSR1 = keyboard, SIGUSR2 = touchpad card                 */

static void osk_notify(bool pointer)
{
	FILE *f = fopen(g.osk_pidfile, "r");
	int pid = 0;
	if (!f)
		return;
	if (fscanf(f, "%d", &pid) == 1 && pid > 1)
		kill(pid, pointer ? SIGUSR2 : SIGUSR1);
	fclose(f);
}

/* ------------------------------------------------------------------ */
/* framebuffer                                                          */

static int open_fb(void)
{
	const char *dev = env_or("XB_FBDEV", "/dev/fb0");
	const char *fake = getenv("XB_FAKE_GEOM");
	int fd = open(dev, O_RDWR | O_CLOEXEC | (fake ? O_CREAT : 0), 0644);
	if (fd < 0) {
		fprintf(stderr, "ctr-xbridge: cannot open %s: %s\n", dev, strerror(errno));
		return -1;
	}
	if (fake) {
		if (sscanf(fake, "%dx%dx%d", &g.fb.pw, &g.fb.ph, &g.fb.bpp) != 3)
			return -1;
		g.fb.stride = g.fb.pw * g.fb.bpp / 8;
		g.fblen = (size_t)g.fb.stride * g.fb.ph;
		if (ftruncate(fd, (off_t)g.fblen) != 0)
			return -1;
	} else {
		struct fb_var_screeninfo var;
		struct fb_fix_screeninfo fix;
		if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0 ||
		    ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0) {
			fprintf(stderr, "ctr-xbridge: %s is not a framebuffer\n", dev);
			return -1;
		}
		g.fb.pw = (int)var.xres;
		g.fb.ph = (int)var.yres;
		g.fb.bpp = (int)var.bits_per_pixel;
		g.fb.stride = (int)fix.line_length;
		g.fblen = fix.smem_len ? fix.smem_len : (size_t)g.fb.stride * g.fb.ph;
	}
	if (g.fb.bpp != 16 && g.fb.bpp != 24 && g.fb.bpp != 32) {
		fprintf(stderr, "ctr-xbridge: %d bpp framebuffers are not supported\n", g.fb.bpp);
		return -1;
	}
	g.fb.mem = mmap(NULL, g.fblen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (g.fb.mem == MAP_FAILED) {
		g.fb.mem = NULL;
		return -1;
	}
	g.fb.rot = xb_parse_rot(getenv("XB_ROTATE"), g.fb.pw, g.fb.ph);
	bool swap = g.fb.rot == XB_ROT_CW || g.fb.rot == XB_ROT_CCW;
	int rw = swap ? g.fb.ph : g.fb.pw, rh = swap ? g.fb.pw : g.fb.ph;
	const char *e = getenv("XB_XSCALE");
	g.fb.xscale = e ? atoi(e) : (rw >= 2 * rh + rh / 2 ? 2 : 1);
	if (g.fb.xscale < 1 || g.fb.xscale > 2)
		g.fb.xscale = 1;
	memset(g.fb.mem, 0, g.fblen);
	return 0;
}

static int open_xwd(void)
{
	const char *path = env_or("XB_XWD", "/tmp/.l3ds-x/Xvfb_screen0");
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) < 0) {
		fprintf(stderr, "ctr-xbridge: cannot open %s: %s\n", path, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	g.srclen = (size_t)st.st_size;
	g.srcmem = mmap(NULL, g.srclen, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (g.srcmem == MAP_FAILED) {
		g.srcmem = NULL;
		return -1;
	}
	if (xb_xwd_parse(g.srcmem, g.srclen, &g.src) != 0) {
		fprintf(stderr, "ctr-xbridge: %s is not a usable XWD screen\n", path);
		return -1;
	}
	return 0;
}

static void flush_frame(void)
{
	for (int i = 0; i < g.dirty.n; i++)
		xb_blit(&g.src, g.srcmem, &g.fb, &g.dirty.r[i]);
	xb_dirty_clear(&g.dirty);
	g.last_frame = now_ms();
}

static void mark(int x0, int y0, int x1, int y1)
{
	xb_dirty_add(&g.dirty, x0, y0, x1, y1, g.src.width, g.src.height);
}

static void mark_cursor(int x, int y)
{
	mark(x - CURSOR_BOX, y - CURSOR_BOX, x + CURSOR_BOX, y + CURSOR_BOX);
}

/* ------------------------------------------------------------------ */
/* X                                                                    */

static int open_x(void)
{
	const char *name = env_or("DISPLAY", ":0");
	int dmg_err, fx_ev, fx_err, xt_ev, xt_err, xt_maj, xt_min;

	for (int i = 0; i < 150 && !g.dpy && !g_stop; i++) {
		g.dpy = XOpenDisplay(name);
		if (!g.dpy)
			usleep(100000);
	}
	if (!g.dpy) {
		fprintf(stderr, "ctr-xbridge: cannot open display %s\n", name);
		return -1;
	}
	if (!XDamageQueryExtension(g.dpy, &g.dmg_event, &dmg_err) ||
	    !XFixesQueryExtension(g.dpy, &fx_ev, &fx_err) ||
	    !XTestQueryExtension(g.dpy, &xt_ev, &xt_err, &xt_maj, &xt_min)) {
		fprintf(stderr, "ctr-xbridge: X server lacks DAMAGE/XFIXES/XTEST\n");
		return -1;
	}
	g.damage = XDamageCreate(g.dpy, DefaultRootWindow(g.dpy), XDamageReportNonEmpty);
	g.parts = XFixesCreateRegion(g.dpy, NULL, 0);
	XTestGrabControl(g.dpy, True);
	/* an arrow instead of the X server's default "X" root cursor */
	XDefineCursor(g.dpy, DefaultRootWindow(g.dpy), XCreateFontCursor(g.dpy, XC_left_ptr));
	XSync(g.dpy, False);
	return 0;
}

static void take_damage(void)
{
	int n = 0;
	XDamageSubtract(g.dpy, g.damage, None, g.parts);
	XRectangle *r = XFixesFetchRegion(g.dpy, g.parts, &n);
	for (int i = 0; i < n; i++)
		mark(r[i].x, r[i].y, r[i].x + r[i].width, r[i].y + r[i].height);
	if (r)
		XFree(r);
	g.last_damage = now_ms();
	g.busy = true;
	if (!g.first_logged) {
		g.first_logged = true;
		fprintf(stderr, "ctr-xbridge: first frame at uptime %.2f s\n", uptime_s());
	}
}

static void move_ptr(int x, int y)
{
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x >= g.lw) x = g.lw - 1;
	if (y >= g.lh) y = g.lh - 1;
	if (x == g.px && y == g.py)
		return;
	mark_cursor(g.px, g.py);
	g.px = x;
	g.py = y;
	XTestFakeMotionEvent(g.dpy, -1, x, y, CurrentTime);
	mark_cursor(x, y);
}

static void x_button(int b, bool down)
{
	XTestFakeButtonEvent(g.dpy, (unsigned)b, down, CurrentTime);
}

static void x_key(int evcode, bool down)
{
	XTestFakeKeyEvent(g.dpy, (unsigned)(evcode + 8), down, CurrentTime);
}

/* press "a,b,c" (evdev codes) in order, release in reverse */
static void press_combo(const char *spec)
{
	int codes[8], n = 0;
	const char *p = spec;
	while (*p && n < 8) {
		char *end;
		long v = strtol(p, &end, 10);
		if (end == p)
			break;
		if (v > 0 && v < 256)
			codes[n++] = (int)v;
		p = *end == ',' ? end + 1 : end;
	}
	for (int i = 0; i < n; i++)
		x_key(codes[i], true);
	for (int i = n - 1; i >= 0; i--)
		x_key(codes[i], false);
}

static void run_cmd(const char *cmd)
{
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* ------------------------------------------------------------------ */
/* evdev                                                                */

#define BPL (sizeof(long) * 8)
#define NLONGS(x) (((x) + BPL - 1) / BPL)
static bool tbit(const unsigned long *b, int n)
{
	return (b[n / BPL] >> (n % BPL)) & 1;
}

static void scan_devices(void)
{
	DIR *d = opendir("/dev/input");
	struct dirent *de;
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && g.ndev < MAX_DEVS) {
		char path[64];
		bool known = false;
		if (strncmp(de->d_name, "event", 5) != 0)
			continue;
		if (strlen(de->d_name) > 20)
			continue;
		snprintf(path, sizeof(path), "/dev/input/%.20s", de->d_name);
		for (int i = 0; i < g.ndev; i++)
			if (!strcmp(g.dev[i].path, path))
				known = true;
		if (known)
			continue;
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		unsigned long evb[NLONGS(EV_MAX + 1)] = {0};
		unsigned long keyb[NLONGS(KEY_MAX + 1)] = {0};
		unsigned long absb[NLONGS(ABS_MAX + 1)] = {0};
		ioctl(fd, EVIOCGBIT(0, sizeof(evb)), evb);
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyb)), keyb);
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absb)), absb);
		if (!tbit(evb, EV_KEY) && !tbit(evb, EV_REL) && !tbit(evb, EV_ABS)) {
			close(fd);
			continue;
		}
		struct dev *v = &g.dev[g.ndev++];
		memset(v, 0, sizeof(*v));
		v->fd = fd;
		snprintf(v->path, sizeof(v->path), "%s", path);
		if (tbit(evb, EV_ABS) && tbit(absb, ABS_X) && tbit(absb, ABS_Y) &&
		    tbit(keyb, BTN_TOUCH)) {
			v->touch = true;
			for (int a = 0; a < 2; a++) {
				struct input_absinfo ai;
				memset(&ai, 0, sizeof(ai));
				ioctl(fd, EVIOCGABS(a ? ABS_Y : ABS_X), &ai);
				v->amin[a] = ai.minimum;
				v->amax[a] = ai.maximum > ai.minimum ? ai.maximum : ai.minimum + 1;
			}
		}
		char name[80] = "?";
		ioctl(fd, EVIOCGNAME(sizeof(name)), name);
		fprintf(stderr, "ctr-xbridge: input %s \"%s\"%s\n", path, name,
			v->touch ? " (touch)" : "");
	}
	closedir(d);
}

static void drop_device(int i)
{
	close(g.dev[i].fd);
	g.dev[i] = g.dev[--g.ndev];
}

static void touch_sync(struct dev *v)
{
	if (!g.touch_pointer) {
		if (g.t_down)
			x_button(1, false);
		g.t_down = false;
		return;
	}
	int x = xb_abs_map(g.t_x, v->amin[0], v->amax[0], g.lw);
	int y = xb_abs_map(g.t_y, v->amin[1], v->amax[1], g.lh);
	if (g.t_seen) {
		move_ptr(x, y);
		if (!g.t_down) {
			g.t_down = true;
			x_button(1, true);
		}
	} else if (g.t_down) {
		g.t_down = false;
		x_button(1, false);
	}
}

static void handle_key(int code, int val)
{
	bool down = val != 0;
	struct xb_binding b = xb_button_binding(code);

	if (val == 2 && b.act != XB_ACT_KEY)
		return;	/* autorepeat only for real keys */
	switch (b.act) {
	case XB_ACT_KEY:
		x_key(b.arg, val != 0);	/* 2 = repeat -> press again */
		break;
	case XB_ACT_BUTTON:
		x_button(b.arg, down);
		break;
	case XB_ACT_WHEEL:
		if (down) {
			x_button(b.arg, true);
			x_button(b.arg, false);
		}
		break;
	case XB_ACT_MODIFIER:
		x_key(b.arg, down);
		break;
	case XB_ACT_ESCAPE:
		x_key(KEY_ESC, down);
		break;
	case XB_ACT_SELECT:
		g.sel_held = down;
		if (down && g.start_held) {
			g.quit = true;
		} else if (!down && !g.quit) {
			g.touch_pointer = !g.touch_pointer;
			if (g.t_down) {
				x_button(1, false);
				g.t_down = false;
			}
			osk_notify(g.touch_pointer);
		}
		break;
	case XB_ACT_START:
		g.start_held = down;
		if (down && g.sel_held)
			g.quit = true;
		else if (!down && !g.quit && getenv("XB_START_KEYS"))
			press_combo(getenv("XB_START_KEYS"));
		else if (!down && !g.quit)
			run_cmd(env_or("XB_START_CMD", "xfce4-popup-applicationsmenu"));
		break;
	default:
		break;
	}
}

static bool read_dev(struct dev *v)
{
	struct input_event evs[32];
	for (;;) {
		ssize_t rd = read(v->fd, evs, sizeof(evs));
		if (rd < 0 && errno == EAGAIN)
			return true;
		if (rd <= 0)
			return false;	/* device gone */
		for (size_t i = 0; i < (size_t)rd / sizeof(evs[0]); i++) {
			const struct input_event *ev = &evs[i];
			if (v->touch && ev->type == EV_KEY && ev->code == BTN_TOUCH) {
				g.t_seen = ev->value != 0;
			} else if (v->touch && ev->type == EV_ABS && ev->code == ABS_X) {
				g.t_x = ev->value;
			} else if (v->touch && ev->type == EV_ABS && ev->code == ABS_Y) {
				g.t_y = ev->value;
			} else if (v->touch && ev->type == EV_SYN && ev->code == SYN_REPORT) {
				touch_sync(v);
			} else if (ev->type == EV_REL && ev->code == REL_X) {
				move_ptr(g.px + ev->value, g.py);
			} else if (ev->type == EV_REL && ev->code == REL_Y) {
				move_ptr(g.px, g.py + ev->value);
			} else if (ev->type == EV_REL && ev->code == REL_WHEEL && ev->value) {
				int b = ev->value > 0 ? 4 : 5;
				x_button(b, true);
				x_button(b, false);
			} else if (ev->type == EV_KEY && ev->code != BTN_TOUCH) {
				handle_key(ev->code, ev->value);
			}
		}
	}
}

/* ------------------------------------------------------------------ */

int main(void)
{
	g.ttyfd = -1;
	g.osk_pidfile = env_or("XB_OSK_PIDFILE", "/run/ctr-osk.pid");
	g.touch_pointer = strcmp(env_or("XB_TOUCH", "pointer"), "off") != 0;
	g.t0 = now_ms();

	signal(SIGCHLD, SIG_IGN);
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	signal(SIGHUP, on_term);
	signal(SIGSEGV, on_fatal);
	signal(SIGABRT, on_fatal);
	signal(SIGBUS, on_fatal);

	if (open_fb() != 0 || open_x() != 0 || open_xwd() != 0)
		return 1;
	xb_logical_size(&g.fb, &g.lw, &g.lh);
	if (g.lw > g.src.width) g.lw = g.src.width;
	if (g.lh > g.src.height) g.lh = g.src.height;
	g.px = g.lw / 2;
	g.py = g.lh / 2;
	XTestFakeMotionEvent(g.dpy, -1, g.px, g.py, CurrentTime);
	if (!getenv("XB_FAKE_GEOM"))
		tty_setup();
	scan_devices();
	osk_notify(g.touch_pointer);
	fprintf(stderr, "ctr-xbridge: fb %dx%d@%d rot=%d xscale=%d, X screen %dx%d@%d, %d input devices\n",
		g.fb.pw, g.fb.ph, g.fb.bpp, (int)g.fb.rot, g.fb.xscale,
		g.src.width, g.src.height, g.src.bpp, g.ndev);

	mark(0, 0, g.src.width, g.src.height);
	flush_frame();
	uint64_t next_scan = now_ms() + RESCAN_MS;
	int xfd = ConnectionNumber(g.dpy);

	while (!g_stop && !g.quit) {
		struct pollfd pfd[MAX_DEVS + 1];
		int n = 0;
		pfd[n].fd = xfd;
		pfd[n].events = POLLIN;
		pfd[n++].revents = 0;
		for (int i = 0; i < g.ndev; i++) {
			pfd[n].fd = g.dev[i].fd;
			pfd[n].events = POLLIN;
			pfd[n++].revents = 0;
		}
		uint64_t t = now_ms();
		int wait = (int)(next_scan > t ? next_scan - t : 0);
		if (g.dirty.n) {
			uint64_t due = g.last_frame + FRAME_MS;
			int w = due > t ? (int)(due - t) : 0;
			if (w < wait)
				wait = w;
		}
		if (g.busy && g.idle_logs < MAX_IDLE_LOGS && wait > 500)
			wait = 500;
		if (XPending(g.dpy))
			wait = 0;
		int r = poll(pfd, (nfds_t)n, wait);
		if (r < 0 && errno != EINTR)
			break;

		for (int i = g.ndev - 1; i >= 0; i--)
			if ((pfd[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) && !read_dev(&g.dev[i])) {
				fprintf(stderr, "ctr-xbridge: input %s gone\n", g.dev[i].path);
				drop_device(i);
			}
		XFlush(g.dpy);

		while (XPending(g.dpy)) {
			XEvent ev;
			XNextEvent(g.dpy, &ev);
			if (ev.type == g.dmg_event + XDamageNotify)
				take_damage();
		}

		t = now_ms();
		if (g.dirty.n && t >= g.last_frame + FRAME_MS) {
			XSync(g.dpy, False);	/* let the server finish drawing */
			flush_frame();
		}
		if (t >= next_scan) {
			scan_devices();
			next_scan = t + RESCAN_MS;
		}
		/* startup-time measurement: when did the screen stop changing */
		if (g.busy && g.idle_logs < MAX_IDLE_LOGS && t - g.last_damage >= IDLE_MS) {
			g.busy = false;
			g.idle_logs++;
			fprintf(stderr, "ctr-xbridge: screen idle at uptime %.2f s (last change %.1f s after bridge start)\n",
				uptime_s() - (double)(t - g.last_damage) / 1000.0,
				(double)(g.last_damage - g.t0) / 1000.0);
		}
	}

	fprintf(stderr, "ctr-xbridge: %s\n", g.quit ? "SELECT+START: leaving the desktop" : "stopped");
	osk_notify(false);	/* bottom screen back to the keyboard */
	tty_restore();
	if (g.fb.mem)
		memset(g.fb.mem, 0, g.fblen);
	return 0;
}
