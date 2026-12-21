# d3d11_host: a headless libretro Direct3D 11 frontend that hashes every
# frame the core presents, for comparing the D3D11 renderer with the
# others.  See d3d11_host.c.
#
# Windows, or Wine on anything: built with mingw-w64.
#
#   make
#   ./d3d11_host.exe ../../neo/boom3_libretro.dll <content> <frames> [key=value ...]
#
# Under Wine the device is wined3d's, which wants a display; without one:
#
#   xvfb-run -a wine ./d3d11_host.exe 'Z:\path\to\boom3_libretro.dll' \
#       'Z:\path\to\base\pak000.pk4' 400 doom_renderer=d3d11 ppm=out shots=399
#
# The core for it is the mingw build with the renderer on:
#
#   make -C ../../neo platform=win CC=x86_64-w64-mingw32-gcc \
#       CXX=x86_64-w64-mingw32-g++ HAVE_D3D11_RENDERER=1

CC       = x86_64-w64-mingw32-gcc
CFLAGS  ?= -O1 -g
override CFLAGS += -std=c89 -pedantic -Wall -Wno-long-long
LIBS     = -ld3d11 -ldxguid
override CFLAGS += -I../../neo/sys/libretro-common/include

TARGET = d3d11_host.exe

all: $(TARGET)

$(TARGET): d3d11_host.c
	$(CC) $(CFLAGS) -o $@ d3d11_host.c $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
