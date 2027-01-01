# The game's memory put back where it was, and the pages it says were
# written against the ones that were.  The Windows half of page_watch.c is
# built and run the same way:
#   make check CC=x86_64-w64-mingw32-gcc EXE=.exe RUN=wine
NEO     = ../../neo
LRC     = $(NEO)/sys/libretro-common
CC     ?= cc
CFLAGS ?= -O2
CPPFLAGS += -I$(NEO)/idlib -I$(LRC)/include -Wall
EXE     =
RUN     =
SRCS    = game_arena_test.c $(NEO)/idlib/game_arena.c $(NEO)/idlib/page_watch.c \
	$(LRC)/memmap/memalign.c
TARGET  = game_arena_test$(EXE)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(SRCS)

check: $(TARGET)
	$(RUN) ./$(TARGET)

clean:
	rm -f game_arena_test game_arena_test.exe

.PHONY: check clean
