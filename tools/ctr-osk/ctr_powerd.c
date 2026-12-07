/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ctr-powerd: ACPI-style power button for Nintendo 3DS Linux.
 *
 * The MCU reports a short press of the POWER button as KEY_POWER (the
 * mcu_buttons gpio-keys device). On a press this runs a handler (default
 * /usr/sbin/power-button) that asks for a clean shutdown: the desktop's
 * power dialog, or sync + unmount + MCU power off. Holding the button for
 * a few seconds still powers the console off in hardware (MCU), as always.
 *
 *   ctr-powerd [--handler PATH] [--pidfile FILE]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVS 4
#define DEBOUNCE_MS 1500u

#define BPL (8 * sizeof(unsigned long))
#define NLONGS(x) (((x) + BPL - 1) / BPL)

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

int main(int argc, char **argv)
{
	const char *handler = "/usr/sbin/power-button";
	const char *pidfile = NULL;
	struct pollfd p[MAX_DEVS];
	int n = 0;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--handler") && i + 1 < argc)
			handler = argv[++i];
		else if (!strcmp(argv[i], "--pidfile") && i + 1 < argc)
			pidfile = argv[++i];
		else {
			fprintf(stderr, "usage: ctr-powerd [--handler PATH] [--pidfile FILE]\n");
			return 2;
		}
	}

	for (int i = 0; i < 32 && n < MAX_DEVS; i++) {
		char path[32];
		unsigned long keyb[NLONGS(KEY_MAX + 1)] = {0};

		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyb)), keyb) < 0 ||
		    !((keyb[KEY_POWER / BPL] >> (KEY_POWER % BPL)) & 1)) {
			close(fd);
			continue;
		}
		p[n].fd = fd;
		p[n].events = POLLIN;
		n++;
	}
	if (n == 0) {
		fprintf(stderr, "ctr-powerd: no KEY_POWER device, exiting\n");
		return 0;
	}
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
	signal(SIGCHLD, SIG_IGN);	/* no zombies */

	uint64_t last = 0;
	while (!g_stop) {
		if (poll(p, (nfds_t)n, -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		for (int i = 0; i < n; i++) {
			struct input_event evs[16];
			ssize_t rd;

			if (!(p[i].revents & POLLIN))
				continue;
			while ((rd = read(p[i].fd, evs, sizeof(evs))) > 0) {
				for (size_t e = 0; e < (size_t)rd / sizeof(evs[0]); e++) {
					if (evs[e].type != EV_KEY || evs[e].code != KEY_POWER ||
					    evs[e].value != 1)
						continue;
					uint64_t t = now_ms();
					if (last && t - last < DEBOUNCE_MS)
						continue;
					last = t;
					fprintf(stderr, "ctr-powerd: power button -> %s\n", handler);
					if (fork() == 0) {
						setsid();
						execl(handler, handler, "short", (char *)NULL);
						_exit(127);
					}
				}
			}
		}
	}
	if (pidfile)
		unlink(pidfile);
	return 0;
}
