# link_host: two to four consoles of the core on one link cable, headless, drawn in
# Vulkan by vk_host.  See link_host.c.
#
#   make
#   ./link_host ../../neo/boom3_libretro.so <content> <content> <frames> <out dir> [arg ...]
#
# The two contents want to be two directories (symlinks to the paks do): the
# core writes its configuration beside them.

CC      ?= cc
CFLAGS  ?= -O1 -g
override CFLAGS += -std=c89 -D_GNU_SOURCE -pedantic -Wall -Wno-long-long
override CFLAGS += -I../../neo/sys/libretro-common/include -I../../neo/renderer/vk/include

all: link_host vk_console.so

link_host: link_host.c
	$(CC) $(CFLAGS) -o $@ link_host.c -ldl -lpthread

vk_console.so: ../vk_host/vk_host.c
	$(CC) $(CFLAGS) -DVK_HOST_CONSOLE -fPIC -shared -o $@ ../vk_host/vk_host.c -ldl -lvulkan -lm

clean:
	rm -f link_host vk_console.so

.PHONY: all clean
