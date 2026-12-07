/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-mouse: the 3DS circle pad + face buttons as a plain uinput mouse
 * ("3DS circle pad mouse"), so any program that understands a mouse works:
 * NetSurf's framebuffer surface, the X desktops (via ctr-xbridge), etc.
 * The touchscreen stays the ctr-osk keyboard. Mapping: see mouse_core.h.
 *
 * Reads the circle pad (REL_X/REL_Y on the kernel touch device) and the
 * button device passively (no grab), so ctr-osk still sees everything.
 *
 *   ctr-mouse [--pidfile FILE] [--quit-pid PID]
 *     --quit-pid  send SIGTERM to PID on SELECT+START (browser mode)
 */
#define _GNU_SOURCE
#include "mouse_core.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MOUSE_NAME "3DS circle pad mouse"
#define MAX_DEVS 4

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

#define BPL (8 * sizeof(unsigned long))
#define NLONGS(x) (((x) + BPL - 1) / BPL)
static bool tbit(const unsigned long *b, unsigned n)
{
	return (b[n / BPL] >> (n % BPL)) & 1;
}

static void emit_cb(void *ctx, uint16_t type, uint16_t code, int32_t value)
{
	int fd = *(int *)ctx;
	struct input_event ev;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	ev.code = code;
	ev.value = value;
	if (write(fd, &ev, sizeof(ev)) < 0 && errno != EAGAIN)
		perror("ctr-mouse: write");
}

static int setup_uinput(void)
{
	int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		fd = open("/dev/input/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		perror("ctr-mouse: /dev/uinput");
		return -1;
	}
	ioctl(fd, UI_SET_EVBIT, EV_KEY);
	ioctl(fd, UI_SET_EVBIT, EV_REL);
	ioctl(fd, UI_SET_EVBIT, EV_SYN);
	for (unsigned i = 0; i < mc_key_count; i++)
		ioctl(fd, UI_SET_KEYBIT, mc_key_codes[i]);
	for (unsigned i = 0; i < mc_rel_count; i++)
		ioctl(fd, UI_SET_RELBIT, mc_rel_codes[i]);

	struct uinput_user_dev ud;
	memset(&ud, 0, sizeof(ud));
	snprintf(ud.name, sizeof(ud.name), "%s", MOUSE_NAME);
	ud.id.bustype = BUS_VIRTUAL;
	ud.id.vendor = 0x057e;
	ud.id.product = 0x3d51;
	ud.id.version = 1;
	if (write(fd, &ud, sizeof(ud)) != (ssize_t)sizeof(ud) ||
	    ioctl(fd, UI_DEV_CREATE) < 0) {
		perror("ctr-mouse: UI_DEV_CREATE");
		close(fd);
		return -1;
	}
	return fd;
}

/* circle pad: the touch device (BTN_TOUCH) that also reports REL_X/REL_Y;
 * buttons: the device with BTN_A */
static int find_devs(int *fds, bool *is_pad)
{
	int n = 0;
	for (int i = 0; i < 32 && n < MAX_DEVS; i++) {
		char path[32], name[128] = "";
		unsigned long evb[NLONGS(EV_MAX + 1)] = {0};
		unsigned long keyb[NLONGS(KEY_MAX + 1)] = {0};
		unsigned long relb[NLONGS(REL_MAX + 1)] = {0};

		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
		ioctl(fd, EVIOCGBIT(0, sizeof(evb)), evb);
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyb)), keyb);
		ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relb)), relb);
		bool pad = tbit(evb, EV_REL) && tbit(relb, REL_X) &&
			   tbit(evb, EV_KEY) && tbit(keyb, BTN_TOUCH);
		bool btn = tbit(evb, EV_KEY) && tbit(keyb, BTN_A) &&
			   strcmp(name, MOUSE_NAME) != 0;
		if (!pad && !btn) {
			close(fd);
			continue;
		}
		fprintf(stderr, "ctr-mouse: %s \"%s\" (%s)\n", path, name,
			pad ? "circle pad" : "buttons");
		fds[n] = fd;
		is_pad[n] = pad;
		n++;
	}
	return n;
}

int main(int argc, char **argv)
{
	const char *pidfile = NULL;
	pid_t quit_pid = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--pidfile") && i + 1 < argc) {
			pidfile = argv[++i];
		} else if (!strcmp(argv[i], "--quit-pid") && i + 1 < argc) {
			quit_pid = (pid_t)atoi(argv[++i]);
		} else {
			fprintf(stderr, "usage: ctr-mouse [--pidfile FILE] [--quit-pid PID]\n");
			return 2;
		}
	}

	int fds[MAX_DEVS];
	bool is_pad[MAX_DEVS];
	int ndev = find_devs(fds, is_pad);
	if (ndev == 0) {
		fprintf(stderr, "ctr-mouse: no circle pad / button device, exiting\n");
		return 0;
	}
	int ufd = setup_uinput();
	if (ufd < 0)
		return 1;

	if (pidfile) {
		FILE *f = fopen(pidfile, "w");
		if (f) {
			fprintf(f, "%d\n", (int)getpid());
			fclose(f);
		}
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);

	McState st;
	mc_init(&st, emit_cb, &ufd);

	while (!g_stop) {
		struct pollfd p[MAX_DEVS];
		int timeout = mc_tick(&st, now_ms());

		for (int i = 0; i < ndev; i++) {
			p[i].fd = fds[i];
			p[i].events = POLLIN;
			p[i].revents = 0;
		}
		int rc = poll(p, (nfds_t)ndev, timeout);
		if (rc < 0 && errno != EINTR)
			break;
		for (int i = 0; rc > 0 && i < ndev; i++) {
			struct input_event evs[32];
			ssize_t rd;

			if (!(p[i].revents & POLLIN))
				continue;
			while ((rd = read(fds[i], evs, sizeof(evs))) > 0) {
				for (size_t e = 0; e < (size_t)rd / sizeof(evs[0]); e++) {
					const struct input_event *ev = &evs[e];
					if (is_pad[i] && ev->type == EV_REL)
						mc_rel(&st, ev->code, ev->value);
					else if (!is_pad[i] && ev->type == EV_KEY)
						mc_key(&st, ev->code, ev->value, now_ms());
					else if (ev->type == EV_SYN && ev->code == SYN_REPORT)
						mc_sync(&st);
				}
			}
		}
		mc_sync(&st);
		if (st.quit && quit_pid > 1) {
			fprintf(stderr, "ctr-mouse: SELECT+START: stopping pid %d\n", (int)quit_pid);
			kill(quit_pid, SIGTERM);
			st.quit = false;
		}
	}

	/* never leave a button stuck down */
	emit_cb(&ufd, EV_KEY, BTN_LEFT, 0);
	emit_cb(&ufd, EV_KEY, BTN_RIGHT, 0);
	emit_cb(&ufd, EV_SYN, SYN_REPORT, 0);
	ioctl(ufd, UI_DEV_DESTROY);
	close(ufd);
	if (pidfile)
		unlink(pidfile);
	return 0;
}
