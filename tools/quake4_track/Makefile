# How things on tracks go in Quake 4, on its own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

quake4_track_test: quake4_track_test.c $(NEO)/d3xp/quake4_track.c $(NEO)/d3xp/quake4_track.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ quake4_track_test.c $(NEO)/d3xp/quake4_track.c -lm

check: quake4_track_test
	./quake4_track_test

clean:
	rm -f quake4_track_test

.PHONY: check clean
