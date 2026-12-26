# renderer_switch: see renderer_switch.c and check.sh.
#
#   make             the Linux one, with the OpenGL and Vulkan hosts
#   make windows     with the Direct3D hosts, for Windows or Wine

CC      ?= cc
MINGW   ?= x86_64-w64-mingw32-gcc
CFLAGS  ?= -O1 -g
override CFLAGS += -std=c89 -pedantic -Wall -Wno-long-long
INC      = -I../../neo/sys/libretro-common/include -I../../neo/renderer/vk/include
# a host as a module, its main() to be found by the switch
MODULE   = -shared -Dmain=host_main

all: renderer_switch egl_host.so vk_host.so

windows: renderer_switch.exe d3d9_host.dll d3d11_host.dll d3d12_host.dll

renderer_switch: renderer_switch.c
	$(CC) $(CFLAGS) -o $@ $< -ldl -Wl,--no-as-needed -lm

egl_host.so: ../egl_host/egl_host.c
	$(CC) $(CFLAGS) $(INC) -fPIC $(MODULE) -o $@ $< -ldl -lEGL -lm

vk_host.so: ../vk_host/vk_host.c
	$(CC) $(CFLAGS) $(INC) -fPIC $(MODULE) -o $@ $< -ldl -lvulkan -lm

renderer_switch.exe: renderer_switch.c
	$(MINGW) $(CFLAGS) -o $@ $<

d3d9_host.dll: ../d3d9_host/d3d9_host.c
	$(MINGW) $(CFLAGS) $(INC) $(MODULE) -o $@ $< -ld3d9

d3d11_host.dll: ../d3d11_host/d3d11_host.c
	$(MINGW) $(CFLAGS) $(INC) $(MODULE) -o $@ $< -ld3d11 -ldxguid

d3d12_host.dll: ../d3d12_host/d3d12_host.c
	$(MINGW) $(CFLAGS) $(INC) $(MODULE) -o $@ $< -ld3d12 -ldxguid

clean:
	rm -f renderer_switch *.so *.exe *.dll

.PHONY: all windows clean
