# The Vulkan pipeline cache file: written when there is more to keep, given
# back whole, and never given back damaged or to another driver.
NEO     = ../../neo
LRC     = $(NEO)/sys/libretro-common
CC     ?= cc

CFLAGS ?= -O2
CPPFLAGS += -I$(NEO) -I$(NEO)/renderer/vk/include -I$(LRC)/include -Wall
LRC_SRCS = \
	$(LRC)/streams/file_stream.c \
	$(LRC)/vfs/vfs_implementation.c \
	$(LRC)/vfs/vfs_hybrid.c \
	$(LRC)/encodings/encoding_deflate.c \
	$(LRC)/encodings/encoding_crc32.c \
	$(LRC)/encodings/encoding_utf.c \
	$(LRC)/file/file_path.c \
	$(LRC)/file/file_path_io.c \
	$(LRC)/compat/compat_strl.c \
	$(LRC)/compat/compat_posix_string.c \
	$(LRC)/compat/compat_strcasestr.c \
	$(LRC)/compat/fopen_utf8.c \
	$(LRC)/string/stdstring.c \
	$(LRC)/time/rtime.c \
	$(LRC)/memmap/memalign.c \
	$(LRC)/memmap/memmap.c \
	$(LRC)/string/rstrtod.c \
	$(LRC)/file/retro_dirent.c \
	$(LRC)/features/features_cpu.c
OBJS = vk_cache_test.o vk_cache.o $(notdir $(LRC_SRCS:.c=.o))

vpath %.c $(NEO)/renderer/vk $(sort $(dir $(LRC_SRCS)))

vk_cache_test: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) -lm

%.o: %.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

check: vk_cache_test
	./vk_cache_test

clean:
	rm -rf vk_cache_test *.o

.PHONY: check clean
