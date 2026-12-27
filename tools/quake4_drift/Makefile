# How projectiles leave their way in Quake 4, on its own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

quake4_drift_test: quake4_drift_test.c $(NEO)/d3xp/quake4_drift.c $(NEO)/d3xp/quake4_drift.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ quake4_drift_test.c $(NEO)/d3xp/quake4_drift.c -lm

check: quake4_drift_test
	./quake4_drift_test

clean:
	rm -f quake4_drift_test

.PHONY: check clean
