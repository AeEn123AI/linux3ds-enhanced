CC ?= gcc
CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I../include
LDFLAGS := -fsanitize=address,undefined -lz -lcrypto

CORE_SRCS := \
	../source/clock_sync.c \
	../source/crypto_util.c \
	../source/wifi_cfg.c \
	../source/nwm_fw.c \
	../source/dtb_patch.c \
	../source/settings.c \
	../source/luma_launch.c \
	../source/sd_install.c \
	../source/boot_trace.c \
	../source/distro.c \
	../source/net_dl.c \
	../source/ui_draw.c \
	../source/ui_menu.c

.PHONY: test clean

test: test_core
	./test_core

test_core: test_core.c $(CORE_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f test_core
