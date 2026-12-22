# d3d12_host: a headless libretro Direct3D 12 frontend that hashes every
# frame the core presents, for comparing the D3D12 renderer with the
# others.  See d3d12_host.c.
#
# Windows, or Wine on anything: built with mingw-w64.
#
#   make
#   ./d3d12_host.exe ../../neo/boom3_libretro.dll <content> <frames> [key=value ...]
#
# Under Wine the device is vkd3d's, on whatever Vulkan driver is there;
# Wine itself wants a display, and without one:
#
#   xvfb-run -a wine ./d3d12_host.exe 'Z:\path\to\boom3_libretro.dll' \
#       'Z:\path\to\base\pak000.pk4' 400 doom_renderer=d3d12 ppm=out shots=399
#
# vkd3d does not read the DXIL the renderer ships (Mesa's spirv2dxil
# wrote it; a Windows runtime is what has to), and the renderer then says
# at start that it did not come up.  To run everything else of it under
# Wine, the core is built with CFLAGS=-DDX12_SHADERS_DXBC, which swaps in
# the Direct3D 11 renderer's DXBC of the same shaders.  A test build
# only: nothing ships that way.
#
# The core for it is the mingw build with the renderer on:
#
#   make -C ../../neo platform=win CC=x86_64-w64-mingw32-gcc \
#       CXX=x86_64-w64-mingw32-g++ HAVE_D3D12_RENDERER=1

CC       = x86_64-w64-mingw32-gcc
CFLAGS  ?= -O1 -g
override CFLAGS += -std=c89 -pedantic -Wall -Wno-long-long
LIBS     = -ld3d12 -ldxguid
override CFLAGS += -I../../neo/sys/libretro-common/include

TARGET = d3d12_host.exe

all: $(TARGET)

$(TARGET): d3d12_host.c
	$(CC) $(CFLAGS) -o $@ d3d12_host.c $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
