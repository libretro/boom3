# Material templates: found, filled in, and nothing read past a file cut short.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

decl_guide_test: decl_guide_test.c $(NEO)/framework/decl_guide.c $(NEO)/framework/decl_guide.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ decl_guide_test.c $(NEO)/framework/decl_guide.c

check: decl_guide_test
	./decl_guide_test

clean:
	rm -f decl_guide_test

.PHONY: check clean
