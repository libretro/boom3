# deko3d_host: the deko3d backend held up against the Vulkan one, with no
# Switch and no game.  See deko3d_host.c.
#
# Linux, with Mesa: its Vulkan and OpenGL software drivers, the loaders
# and their headers (libvulkan-dev, libegl-dev, libgl-dev), glslang-tools
# and spirv-cross.  And from github.com/devkitPro: deko3d's sources, and
# dekotools, built with meson.
#
#   git clone https://github.com/devkitPro/deko3d
#   git clone https://github.com/devkitPro/dekotools
#   make check DEKO3D=<deko3d> DEKOTOOLS=<dekotools>/build

DEKO3D    ?= deko3d
DEKOTOOLS ?=
CFLAGS    ?= -O1 -g
LVP       ?= /usr/share/vulkan/icd.d/lvp_icd.json
FRAMES    ?= 243
FRAMES_S2 ?= 143

NEO      = ../../neo
override CFLAGS += -std=gnu11 -Wall -Wextra -Wdeclaration-after-statement -Wno-unused-parameter $(if $(SAN),-fsanitize=$(SAN))
INC      = -Ilibnx -Ibuild -I$(DEKO3D)/include -I$(NEO) -I$(NEO)/renderer \
           -I$(NEO)/sys/libretro-common/include -I$(NEO)/renderer/vk/include
DEFS     = -DHAVE_VULKAN_RENDERER -DHAVE_DEKO3D_RENDERER -DBOOM3_NATIVE_DISPATCH
BACKENDS = $(wildcard $(NEO)/renderer/vk/*.c) $(wildcard $(NEO)/renderer/deko3d/*.c) \
           $(NEO)/renderer/native_dispatch.c $(NEO)/renderer/range_alloc.c

all: deko3d_host deko3d_host_s2

build/libdeko3d_host.a: build.sh libnx/switch.h dk_gl.c $(wildcard $(NEO)/renderer/deko3d/dksh/*.h)
	DEKO3D=$(DEKO3D) DEKOTOOLS=$(DEKOTOOLS) ./build.sh

deko3d_host: deko3d_host.c dk_gl.c dk_gl.h $(BACKENDS) $(wildcard $(NEO)/renderer/deko3d/*.h) build/libdeko3d_host.a
	$(CC) $(CFLAGS) $(DEFS) $(INC) -o $@ deko3d_host.c dk_gl.c $(BACKENDS) \
		-Wl,--whole-archive build/libdeko3d_host.a -Wl,--no-whole-archive -lstdc++ -lEGL -lGL -lvulkan -lpthread -lm

# the same with the Switch 2's origin, for which RetroArch's build has the
# library under another name
deko3d_host_s2: deko3d_host
	echo '#include <deko3d.h>' > build/drako3d.h
	$(CC) $(CFLAGS) -D__SWITCH2__ $(DEFS) $(INC) -o $@ deko3d_host.c dk_gl.c $(BACKENDS) \
		-Wl,--whole-archive build/libdeko3d_host.a -Wl,--no-whole-archive -lstdc++ -lEGL -lGL -lvulkan -lpthread -lm

check: deko3d_host deko3d_host_s2
	VK_ICD_FILENAMES=$(LVP) ./deko3d_host frames=$(FRAMES)
	VK_ICD_FILENAMES=$(LVP) ./deko3d_host_s2 frames=$(FRAMES_S2)
	VK_ICD_FILENAMES=$(LVP) ./deko3d_host full

clean:
	rm -rf deko3d_host deko3d_host_s2 build

.PHONY: all check clean
