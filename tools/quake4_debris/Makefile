# What flies about in Quake 4, and what its walls are made of, on their own.
NEO    = ../../neo
CC    ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined
SRC    = $(NEO)/d3xp/quake4_debris.c $(NEO)/renderer/quake4_types.c $(NEO)/renderer/quake4_dds.c
RDDS   = $(NEO)/sys/libretro-common/formats/dds/rdds.c
INC    = -I$(NEO)/sys/libretro-common/include

quake4_debris_test: quake4_debris_test.c $(SRC) $(SRC:.c=.h)
	$(CC) -std=c89 -pedantic -Wall -Wextra $(CFLAGS) -I$(NEO) -isystem $(NEO)/sys/libretro-common/include -c quake4_debris_test.c $(SRC)
	$(CC) $(CFLAGS) $(INC) -o $@ quake4_debris_test.o $(notdir $(SRC:.c=.o)) $(RDDS) -lm
	rm -f *.o

check: quake4_debris_test
	./quake4_debris_test

clean:
	rm -f quake4_debris_test

.PHONY: check clean
