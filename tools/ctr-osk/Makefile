CC ?= cc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Werror
SANFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined

.PHONY: all test clean

all: ctr-osk

ctr-osk: ctr_osk.c osk_core.c osk_core.h osk_font.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ ctr_osk.c osk_core.c

test_osk: test_osk.c osk_core.c osk_core.h osk_font.h
	$(CC) $(SANFLAGS) -o $@ test_osk.c osk_core.c

test: test_osk ctr-osk
	./test_osk

clean:
	rm -f ctr-osk test_osk
