CC ?= cc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror
SANFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined

.PHONY: all test clean

all: ctr-osk ctr-mouse ctr-powerd

ctr-osk: ctr_osk.c osk_core.c osk_core.h osk_font.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ ctr_osk.c osk_core.c

ctr-mouse: ctr_mouse.c mouse_core.c mouse_core.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ ctr_mouse.c mouse_core.c

ctr-powerd: ctr_powerd.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ ctr_powerd.c

test_osk: test_osk.c osk_core.c osk_core.h osk_font.h
	$(CC) $(SANFLAGS) -o $@ test_osk.c osk_core.c

test_mouse: test_mouse.c mouse_core.c mouse_core.h
	$(CC) $(SANFLAGS) -o $@ test_mouse.c mouse_core.c

test: test_osk test_mouse ctr-osk ctr-mouse ctr-powerd
	./test_osk
	./test_mouse

clean:
	rm -f ctr-osk ctr-mouse ctr-powerd test_osk test_mouse
