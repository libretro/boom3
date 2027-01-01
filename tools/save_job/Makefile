# The job that writes a saved game: both files as they should be, whatever
# the size, a failure told, and the handles closed either way.
NEO     = ../../neo
LRC     = $(NEO)/sys/libretro-common
CC     ?= cc
CFLAGS ?= -O2
CPPFLAGS += -I$(NEO) -I$(LRC)/include -Wall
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
OBJS = save_job_test.o save_job.o $(notdir $(LRC_SRCS:.c=.o))

vpath %.c $(NEO)/framework $(sort $(dir $(LRC_SRCS)))

save_job_test: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) -lm

%.o: %.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

check: save_job_test
	mkdir -p work && ./save_job_test work

clean:
	rm -rf save_job_test *.o work

.PHONY: check clean
