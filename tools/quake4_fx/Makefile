# Where the particles of a Quake 4 effect are, on its own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

quake4_fx_test: quake4_fx_test.c $(NEO)/renderer/quake4_fx.c $(NEO)/renderer/quake4_fx.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ quake4_fx_test.c $(NEO)/renderer/quake4_fx.c -lm

check: quake4_fx_test
	./quake4_fx_test

clean:
	rm -f quake4_fx_test

.PHONY: check clean
