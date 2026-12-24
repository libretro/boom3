# How a vehicle of Quake 4 moves and fires, on its own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined

quake4_vehicle_test: quake4_vehicle_test.c $(NEO)/d3xp/quake4_vehicle.c $(NEO)/d3xp/quake4_vehicle.h
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -o $@ quake4_vehicle_test.c $(NEO)/d3xp/quake4_vehicle.c -lm

check: quake4_vehicle_test
	./quake4_vehicle_test

clean:
	rm -f quake4_vehicle_test

.PHONY: check clean
