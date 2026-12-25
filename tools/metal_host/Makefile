# metal_host: the Metal backend held up against the Vulkan one, with no Mac
# and no game.  See metal_host.c and mtlsim.h.
#
# Linux on x86-64, with Mesa's Vulkan software driver, the loader and its
# headers (libvulkan-dev, mesa-vulkan-drivers), clang and llvm-dis of an
# LLVM that still reads bitcode of LLVM 3.5 (18 does), and python3.
#
#   make check
#
# Nothing here needs the opt of LLVM 3.5: the AIR is the tree's, as built
# by tools/metal_shaders/compile.sh.

CFLAGS    ?= -O2 -g
CLANG     ?= clang
LVP       ?= /usr/share/vulkan/icd.d/lvp_icd.json
FRAMES    ?= 213

NEO      = ../../neo
AIR_SRC  = $(filter-out $(NEO)/renderer/metal/air/air_index.h,$(wildcard $(NEO)/renderer/metal/air/*.h))
AIR_OBJ  = $(patsubst $(NEO)/renderer/metal/air/%.h,native/%.o,$(AIR_SRC))
override CFLAGS += -std=gnu11 -Wall -Wextra -Wdeclaration-after-statement -Wno-unused-parameter $(if $(SAN),-fsanitize=$(SAN))
# the stand-in's headers are the system's: <objc/runtime.h>, <TargetConditionals.h>
INC      = -isystem . -I$(NEO) -I$(NEO)/renderer -I$(NEO)/sys/libretro-common/include \
           -I$(NEO)/renderer/vk/include
DEFS     = -DHAVE_VULKAN_RENDERER -DHAVE_METAL_RENDERER -DBOOM3_NATIVE_DISPATCH
BACKENDS = $(wildcard $(NEO)/renderer/vk/*.c) $(wildcard $(NEO)/renderer/metal/*.c) \
           $(NEO)/renderer/native_dispatch.c $(NEO)/renderer/range_alloc.c
# the work pool, as the core has it
LRC      = $(NEO)/sys/libretro-common
POOL     = $(NEO)/framework/workpool.c $(LRC)/rthreads/rthreads.c $(LRC)/rthreads/retro_eventcount.c \
           $(LRC)/features/features_cpu.c
POOLDEFS = -DHAVE_THREADS
# the backend itself is C89, and is held to it here
C89      = -std=c89 -ansi -pedantic -Werror=pedantic -Werror=declaration-after-statement

all: metal_host

native/air_native.c: air_native.py $(AIR_SRC)
	@mkdir -p native
	python3 air_native.py native $(AIR_SRC)

native/%.o: native/air_native.c
	$(CLANG) -O2 -fPIC -w -c -x ir native/$*.ll -o $@

c89:
	@for f in $(NEO)/renderer/metal/*.c; do \
	   $(CC) $(C89) -Wall -Wextra -Wno-unused-parameter $(DEFS) $(INC) -fsyntax-only $$f || exit 1; \
	done; echo "the Metal backend is C89"

metal_host: metal_host.c mtlsim.c mtlsim.h native/air_native.c $(AIR_OBJ) $(BACKENDS) $(POOL) $(wildcard $(NEO)/renderer/metal/*.h)
	$(CC) $(CFLAGS) $(DEFS) $(POOLDEFS) $(INC) -o $@ metal_host.c mtlsim.c native/air_native.c $(AIR_OBJ) $(BACKENDS) $(POOL) \
		-lvulkan -lpthread -lm

# The stand-in as a library, for a core that is built with the Metal
# renderer where there is no Mac (neo/Makefile's METAL_HEADERS and
# METAL_LIBS): that the glue compiles and the core links is all it shows.
libmtlsim.a: mtlsim.c mtlsim.h native/air_native.c $(AIR_OBJ)
	$(CC) $(CFLAGS) -fPIC -isystem . -c mtlsim.c -o native/mtlsim.o
	$(CC) $(CFLAGS) -fPIC -isystem . -c native/air_native.c -o native/air_native.o
	rm -f $@
	$(AR) rcs $@ native/mtlsim.o native/air_native.o $(AIR_OBJ)

# On a Mac: the same frames on Metal itself, with its API validation on,
# held against the pictures the stand-in drew on Linux (save=).  Exits 77
# where there is no Metal device, 4 where the pictures differ and nothing
# else is wrong.
#
#   make -C tools/metal_host pictures PICTURES=<dir>        on Linux
#   make -C tools/metal_host check-mac PICTURES=<dir>       on the Mac
PICTURES ?= pictures
MAC_BACKENDS = $(wildcard $(NEO)/renderer/metal/*.c) $(NEO)/renderer/vk/vk_thread.c \
               $(NEO)/renderer/native_dispatch.c $(NEO)/renderer/range_alloc.c

metal_host_mac: metal_host.c $(MAC_BACKENDS) $(POOL) $(wildcard $(NEO)/renderer/metal/*.h)
	$(CC) $(CFLAGS) -DHOST_MAC $(POOLDEFS) -DHAVE_METAL_RENDERER -DBOOM3_NATIVE_DISPATCH \
		-I$(NEO) -I$(NEO)/renderer -I$(NEO)/sys/libretro-common/include \
		-o $@ metal_host.c $(MAC_BACKENDS) $(POOL) -framework Metal -framework Foundation -lobjc -lm

pictures: metal_host
	mkdir -p $(PICTURES)
	VK_ICD_FILENAMES=$(LVP) ./metal_host frames=153 save=$(PICTURES)

check-mac: metal_host_mac
	MTL_DEBUG_LAYER=1 ./metal_host_mac frames=153 ahead=1 against=$(PICTURES) ppm=mac_

# Which context a core built with the Metal renderer asks for
pick_check: pick_check.c
	$(CC) $(CFLAGS) $(INC) -o $@ pick_check.c -ldl

check: c89 metal_host
	VK_ICD_FILENAMES=$(LVP) ./metal_host frames=$(FRAMES)
	VK_ICD_FILENAMES=$(LVP) ./metal_host frames=153 lag=2 seed=2 ahead=1
	VK_ICD_FILENAMES=$(LVP) MTLSIM_OLD=1 ./metal_host frames=153 lag=1 seed=3
	VK_ICD_FILENAMES=$(LVP) ./metal_host frames=153 bc=0 seed=4

clean:
	rm -rf metal_host metal_host_mac pick_check libmtlsim.a native

.PHONY: all c89 check check-mac pictures clean
