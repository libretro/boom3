# What a Quake 4 character does next, on its own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

quake4_ai_test: quake4_ai_test.c $(NEO)/d3xp/ai/quake4_ai.c $(NEO)/d3xp/ai/quake4_cover.c $(NEO)/d3xp/ai/quake4_ai.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ quake4_ai_test.c $(NEO)/d3xp/ai/quake4_ai.c $(NEO)/d3xp/ai/quake4_cover.c -lm

check: quake4_ai_test
	./quake4_ai_test

clean:
	rm -f quake4_ai_test

.PHONY: check clean
