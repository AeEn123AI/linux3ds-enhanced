/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-osk daemon: draws the on-screen keyboard on the Nintendo 3DS bottom
 * simple-framebuffer (/dev/fb1, 240x320 rotated to 320x240 landscape), reads
 * touchscreen + hardware buttons via evdev, and injects keyboard events via
 * /dev/uinput.
 *
 * Event-driven via poll(): 0% CPU when idle; redraws ONLY when key/modifier/
 * page/flash state changes.
 */
#define _GNU_SOURCE
#include "osk_core.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define OSK_UINPUT_NAME "Nintendo 3DS userspace OSK"
#define PAD_UINPUT_NAME "Nintendo 3DS OSK trackpad"
#define MAX_EV_FDS 4

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_want_mode = -1;	/* set by SIGUSR1/SIGUSR2 */

static void on_mode_signal(int sig)
{
	g_want_mode = (sig == SIGUSR2) ? OSK_MODE_PAD : OSK_MODE_OSK;
}

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint64_t monotonic_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static inline bool test_bit(const unsigned long *arr, unsigned bit)
{
	return (arr[bit / (8 * sizeof(unsigned long))] &
		(1UL << (bit % (8 * sizeof(unsigned long))))) != 0;
}

static void uinput_emit_cb(void *ctx, uint16_t type, uint16_t code, int32_t value)
{
	int ufd = *(int *)ctx;
	if (ufd < 0)
		return;
	struct input_event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.code = code;
	ev.value = value;
	(void)write(ufd, &ev, sizeof(ev));
}

static int setup_uinput(void)
{
	int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		fd = open("/dev/input/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "ctr-osk: open /dev/uinput failed: %s\n", strerror(errno));
		return -1;
	}

	if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
	    ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0) {
		fprintf(stderr, "ctr-osk: UI_SET_EVBIT failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}

	uint16_t codes[160];
	size_t n = osk_all_keycodes(codes, sizeof(codes) / sizeof(codes[0]));
	for (size_t i = 0; i < n; i++) {
		if (ioctl(fd, UI_SET_KEYBIT, (unsigned long)codes[i]) < 0) {
			fprintf(stderr, "ctr-osk: UI_SET_KEYBIT(%u) failed: %s\n",
				codes[i], strerror(errno));
			close(fd);
			return -1;
		}
	}

#ifdef UI_DEV_SETUP
	struct uinput_setup usetup;
	memset(&usetup, 0, sizeof(usetup));
	usetup.id.bustype = BUS_VIRTUAL;
	usetup.id.vendor  = 0x057e;
	usetup.id.product = 0x3d50;
	usetup.id.version = 1;
	snprintf(usetup.name, sizeof(usetup.name), "%s", OSK_UINPUT_NAME);
	if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0) {
		struct uinput_user_dev udev;
		memset(&udev, 0, sizeof(udev));
		snprintf(udev.name, sizeof(udev.name), "%s", OSK_UINPUT_NAME);
		udev.id = usetup.id;
		if (write(fd, &udev, sizeof(udev)) != (ssize_t)sizeof(udev)) {
			close(fd);
			return -1;
		}
	}
#else
	struct uinput_user_dev udev;
	memset(&udev, 0, sizeof(udev));
	snprintf(udev.name, sizeof(udev.name), "%s", OSK_UINPUT_NAME);
	udev.id.bustype = BUS_VIRTUAL;
	if (write(fd, &udev, sizeof(udev)) != (ssize_t)sizeof(udev)) {
		close(fd);
		return -1;
	}
#endif

	if (ioctl(fd, UI_DEV_CREATE) < 0) {
		fprintf(stderr, "ctr-osk: UI_DEV_CREATE failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

/* Trackpad mode: a pure relative mouse so X and NetSurf treat it as one. */
static int setup_uinput_pad(void)
{
	int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		fd = open("/dev/input/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	ioctl(fd, UI_SET_EVBIT, EV_REL);
	ioctl(fd, UI_SET_EVBIT, EV_SYN);
	ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
	ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
	ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);
	ioctl(fd, UI_SET_RELBIT, REL_X);
	ioctl(fd, UI_SET_RELBIT, REL_Y);
	ioctl(fd, UI_SET_RELBIT, REL_WHEEL);

	struct uinput_user_dev udev;
	memset(&udev, 0, sizeof(udev));
	snprintf(udev.name, sizeof(udev.name), "%s", PAD_UINPUT_NAME);
	udev.id.bustype = BUS_VIRTUAL;
	udev.id.vendor  = 0x057e;
	udev.id.product = 0x3d52;
	udev.id.version = 1;
	if (write(fd, &udev, sizeof(udev)) != (ssize_t)sizeof(udev) ||
	    ioctl(fd, UI_DEV_CREATE) < 0) {
		fprintf(stderr, "ctr-osk: trackpad uinput failed: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

static int open_bottom_fb(const char *override_path, uint8_t **out_map,
			  size_t *out_len, OskFbFmt *out_fmt)
{
	char path[32];
	int start = override_path ? -1 : 0;
	int end   = override_path ? 0 : 8;

	for (int i = start; i < end; i++) {
		const char *p = override_path;
		if (!p) {
			snprintf(path, sizeof(path), "/dev/fb%d", i);
			p = path;
		}
		int fd = open(p, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;

		struct fb_var_screeninfo vi;
		struct fb_fix_screeninfo fi;
		if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) < 0 ||
		    ioctl(fd, FBIOGET_FSCREENINFO, &fi) < 0) {
			close(fd);
			continue;
		}

		/* Match 3DS bottom screen specifically (240x320 portrait); never grab top fb0 (240x800). */
		if (!override_path && !(vi.xres == OSK_H && vi.yres == OSK_W)) {
			close(fd);
			continue;
		}
		if (vi.xres < OSK_H || vi.yres < OSK_W || fi.smem_len < fi.line_length * OSK_W) {
			close(fd);
			continue;
		}

		void *map = mmap(NULL, fi.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (map == MAP_FAILED) {
			fprintf(stderr, "ctr-osk: mmap %s (%u B) failed: %s\n",
				p, fi.smem_len, strerror(errno));
			close(fd);
			continue;
		}

		out_fmt->xres        = vi.xres;
		out_fmt->yres        = vi.yres;
		out_fmt->line_length = fi.line_length;
		out_fmt->bpp         = vi.bits_per_pixel;
		out_fmt->r_off       = vi.red.offset;
		out_fmt->r_len       = vi.red.length;
		out_fmt->g_off       = vi.green.offset;
		out_fmt->g_len       = vi.green.length;
		out_fmt->b_off       = vi.blue.offset;
		out_fmt->b_len       = vi.blue.length;
		*out_map = (uint8_t *)map;
		*out_len = fi.smem_len;
		return fd;
	}
	return -1;
}

typedef struct {
	int fd;
	bool is_touch;
	bool is_buttons;
	/* Pending touch frame fields accumulated until SYN_REPORT */
	bool pending_down;
	int32_t pending_x;
	int32_t pending_y;
	bool touch_changed;
} EvDev;

static size_t discover_evdevs(EvDev *devs, size_t cap, OskState *st)
{
	size_t count = 0;
	for (int i = 0; i < 16 && count < cap; i++) {
		char path[32];
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;

		char name[128] = {0};
		(void)ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
		if (strcmp(name, OSK_UINPUT_NAME) == 0) {
			close(fd);
			continue;
		}

		unsigned long evbits[1 + EV_MAX / (8 * sizeof(unsigned long))] = {0};
		unsigned long keybits[1 + KEY_MAX / (8 * sizeof(unsigned long))] = {0};
		unsigned long absbits[1 + ABS_MAX / (8 * sizeof(unsigned long))] = {0};
		if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) {
			close(fd);
			continue;
		}
		bool has_key = test_bit(evbits, EV_KEY) &&
			       ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0;
		bool has_abs = test_bit(evbits, EV_ABS) &&
			       ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) >= 0;

		bool is_touch = has_key && has_abs &&
				test_bit(keybits, BTN_TOUCH) &&
				test_bit(absbits, ABS_X) &&
				test_bit(absbits, ABS_Y);
		bool is_buttons = has_key &&
				  (test_bit(keybits, BTN_B) || test_bit(keybits, BTN_TL) ||
				   test_bit(keybits, BTN_SELECT));

		if (!is_touch && !is_buttons) {
			close(fd);
			continue;
		}

		if (is_touch) {
			struct input_absinfo ax, ay;
			if (ioctl(fd, EVIOCGABS(ABS_X), &ax) == 0 && ax.maximum > ax.minimum) {
				st->abs_min_x = ax.minimum;
				st->abs_max_x = ax.maximum;
			}
			if (ioctl(fd, EVIOCGABS(ABS_Y), &ay) == 0 && ay.maximum > ay.minimum) {
				st->abs_min_y = ay.minimum;
				st->abs_max_y = ay.maximum;
			}
		}

		memset(&devs[count], 0, sizeof(devs[count]));
		devs[count].fd = fd;
		devs[count].is_touch = is_touch;
		devs[count].is_buttons = is_buttons;
		count++;
	}
	return count;
}

static int render_previews(const char *dir)
{
	uint8_t *rgb = malloc((size_t)OSK_W * OSK_H * 3u);
	if (!rgb) return 1;
	OskState st;
	char p[256];

	osk_init(&st, OSK_MODE_OSK, NULL, NULL);
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-abc.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	st.ctrl = OSK_MOD_ONESHOT;
	st.shift = OSK_MOD_LOCKED;
	st.pressed_idx = osk_hit_test(OSK_PAGE_ABC, 105, 165); /* 'c' pressed */
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-ctrl-shift.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	osk_init(&st, OSK_MODE_OSK, NULL, NULL);
	st.page = OSK_PAGE_SYM;
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-sym.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	osk_init(&st, OSK_MODE_STATUS, NULL, NULL);
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-status.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	osk_init(&st, OSK_MODE_OSK, NULL, NULL);
	osk_enable_pad(&st, NULL, NULL);
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-abc-padkey.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	osk_set_mode(&st, OSK_MODE_PAD);
	osk_render_rgb(&st, rgb, 0);
	snprintf(p, sizeof(p), "%s/osk-pad.ppm", dir);
	if (osk_write_ppm(p, rgb) != 0) { free(rgb); return 1; }

	free(rgb);
	return 0;
}

int main(int argc, char **argv)
{
	OskDisplayMode mode = OSK_MODE_OSK;
	const char *fb_override = NULL;
	const char *pidfile = NULL;
	bool pad = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
			const char *m = argv[++i];
			if (strcmp(m, "status") == 0)     mode = OSK_MODE_STATUS;
			else if (strcmp(m, "dim") == 0)   mode = OSK_MODE_DIM;
			else                              mode = OSK_MODE_OSK;
		} else if (strcmp(argv[i], "--fb") == 0 && i + 1 < argc) {
			fb_override = argv[++i];
		} else if (strcmp(argv[i], "--pidfile") == 0 && i + 1 < argc) {
			pidfile = argv[++i];
		} else if (strcmp(argv[i], "--pad") == 0) {
			pad = true;
		} else if (strcmp(argv[i], "--render-ppm") == 0 && i + 1 < argc) {
			return render_previews(argv[++i]);
		} else {
			fprintf(stderr, "usage: ctr-osk [--mode osk|status|dim] [--pad] [--fb /dev/fb1] [--pidfile PATH] [--render-ppm DIR]\n");
			return 2;
		}
	}

	uint8_t *fb_map = NULL;
	size_t fb_len = 0;
	OskFbFmt fmt;
	int fb_fd = open_bottom_fb(fb_override, &fb_map, &fb_len, &fmt);
	if (fb_fd < 0) {
		/* Normal on headless/QEMU kernels without a 240x320 bottom screen. */
		fprintf(stderr, "ctr-osk: no 240x320 bottom framebuffer found; exiting cleanly\n");
		return 0;
	}

	int ufd = setup_uinput();
	if (ufd < 0) {
		munmap(fb_map, fb_len);
		close(fb_fd);
		return 1;
	}

	OskState st;
	osk_init(&st, mode, uinput_emit_cb, &ufd);
	int pfd = pad ? setup_uinput_pad() : -1;
	if (pfd >= 0)
		osk_enable_pad(&st, uinput_emit_cb, &pfd);

	EvDev devs[MAX_EV_FDS];
	size_t ndevs = discover_evdevs(devs, MAX_EV_FDS, &st);
	if (ndevs == 0)
		fprintf(stderr, "ctr-osk: warning: no touch/button evdev devices found\n");

	uint8_t *rgb = malloc((size_t)OSK_W * OSK_H * 3u);
	if (!rgb) {
		ioctl(ufd, UI_DEV_DESTROY);
		close(ufd);
		munmap(fb_map, fb_len);
		close(fb_fd);
		return 1;
	}

	if (pidfile) {
		FILE *pf = fopen(pidfile, "w");
		if (pf) {
			fprintf(pf, "%d\n", (int)getpid());
			fclose(pf);
		}
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sa.sa_handler = on_mode_signal;
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGUSR2, &sa, NULL);

	while (!g_stop) {
		uint64_t now = monotonic_ms();
		if (g_want_mode >= 0) {
			osk_set_mode(&st, (OskDisplayMode)g_want_mode);
			g_want_mode = -1;
		}
		int timeout = osk_tick(&st, now);

		if (st.dirty) {
			osk_render_rgb(&st, rgb, now);
			osk_blit_rotated(rgb, fb_map, &fmt);
		}

		struct pollfd pfds[MAX_EV_FDS];
		for (size_t i = 0; i < ndevs; i++) {
			pfds[i].fd = devs[i].fd;
			pfds[i].events = POLLIN;
			pfds[i].revents = 0;
		}

		int prc = poll(pfds, (nfds_t)ndevs, timeout);
		if (prc < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (prc == 0)
			continue;

		now = monotonic_ms();
		for (size_t i = 0; i < ndevs; i++) {
			if (!(pfds[i].revents & POLLIN))
				continue;
			struct input_event evs[32];
			for (;;) {
				ssize_t rd = read(devs[i].fd, evs, sizeof(evs));
				if (rd <= 0)
					break;
				size_t nev = (size_t)rd / sizeof(evs[0]);
				for (size_t e = 0; e < nev; e++) {
					const struct input_event *ev = &evs[e];
					if (devs[i].is_touch) {
						if (ev->type == EV_KEY && ev->code == BTN_TOUCH) {
							devs[i].pending_down = (ev->value != 0);
							devs[i].touch_changed = true;
						} else if (ev->type == EV_ABS && ev->code == ABS_X) {
							devs[i].pending_x = ev->value;
							devs[i].touch_changed = true;
						} else if (ev->type == EV_ABS && ev->code == ABS_Y) {
							devs[i].pending_y = ev->value;
							devs[i].touch_changed = true;
						} else if (ev->type == EV_SYN && ev->code == SYN_REPORT &&
							   devs[i].touch_changed) {
							devs[i].touch_changed = false;
							osk_touch_sync(&st, devs[i].pending_down,
								       devs[i].pending_x,
								       devs[i].pending_y, now);
						}
					}
					if (devs[i].is_buttons && ev->type == EV_KEY) {
						osk_hw_button(&st, ev->code, ev->value, now);
					}
				}
			}
		}
	}

	/* Ensure no modifiers are left stuck on exit. */
	uinput_emit_cb(&ufd, EV_KEY, KEY_LEFTCTRL, 0);
	uinput_emit_cb(&ufd, EV_KEY, KEY_LEFTALT, 0);
	uinput_emit_cb(&ufd, EV_KEY, KEY_LEFTSHIFT, 0);
	uinput_emit_cb(&ufd, EV_SYN, SYN_REPORT, 0);

	if (pidfile)
		unlink(pidfile);
	free(rgb);
	for (size_t i = 0; i < ndevs; i++)
		close(devs[i].fd);
	ioctl(ufd, UI_DEV_DESTROY);
	close(ufd);
	if (pfd >= 0) {
		ioctl(pfd, UI_DEV_DESTROY);
		close(pfd);
	}
	munmap(fb_map, fb_len);
	close(fb_fd);
	return 0;
}
