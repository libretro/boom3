# link_pace: the lag and the steps of two linked consoles over a network
CC     ?= cc
CFLAGS ?= -O1 -g
L       = ../../neo/sys/libretro

check: link_pace
	./link_pace

link_pace: link_pace.c $(L)/link_pace.c $(L)/link_pace.h
	$(CC) $(CFLAGS) -std=c89 -pedantic -Wall -Wextra -o $@ link_pace.c $(L)/link_pace.c

clean:
	rm -f link_pace

.PHONY: check clean
