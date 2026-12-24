#!/bin/sh
# build.sh: what deko3d_host needs that is not in this tree, into build/:
#
#   libdeko3d_host.a   devkitPro's deko3d with its checks on, for this
#                      machine, over the stand-in for libnx in libnx/
#   glsl/*.glsl        the text the deko3d backend's shaders were compiled
#                      from, made as tools/d3d_shaders/compile.sh makes it
#   dksh_names.h       which bytecode is which text
#
#   DEKO3D=<deko3d's sources> DEKOTOOLS=<where dekodef and dekomme are> ./build.sh
#
# Both are at github.com/devkitPro.  glslangValidator and spirv-cross do
# the shaders.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="${DEKO3D:?set DEKO3D to the sources of deko3d}/source"
tools="${DEKOTOOLS:+$DEKOTOOLS/}"
out="$here/build"
shaders="$here/../../neo/renderer/vk/shaders"
dksh="$here/../../neo/renderer/deko3d/dksh"
mkdir -p "$out/obj" "$out/glsl"

for d in "$src"/maxwell/*.def; do
	n=$(basename "$d" .def)
	case $n in
		*_3d) "${tools}dekodef" -h "$out/obj/$n.h" -m "$out/obj/$n.mme" "$d" ;;
		*)    "${tools}dekodef" -h "$out/obj/$n.h" "$d" ;;
	esac
done
"${tools}dekomme" -o "$out/obj/mme_macros.h" "$out/obj/engine_3d.mme" "$src"/maxwell/*.mme
# the functions dk_gl.c stands in front of are there as real_*
sed -n 's/^.*real_\(dk[A-Za-z]*\)(.*;.*REAL.*$/\1 real_\1/p' "$here/dk_gl.c" > "$out/obj/names"
rm -f "$out"/obj/*.o "$out/libdeko3d_host.a"
for f in "$src"/*.cpp "$src"/maxwell/*.cpp; do
	n=$(basename "$f" .cpp)
	# a window's, and what is written in the Switch's own assembly
	case $n in dk_swapchain|dk_variable) continue ;; esac
	${CXX:-g++} -std=gnu++17 -O1 -g -w -fno-rtti -fno-exceptions -DDEBUG -D__DK_INTERNAL__ \
		-I"$here/libnx" -I"$out/obj" -I"$src" -I"$src/maxwell" -I"$DEKO3D/include" -c "$f" -o "$out/obj/$n.o"
	objcopy --redefine-syms="$out/obj/names" "$out/obj/$n.o"
done
ar rcs "$out/libdeko3d_host.a" "$out"/obj/*.o

sed -n '/^variants="/,/^"/p' "$here/../d3d_shaders/compile.sh" | sed 's/^variants="//; s/^"$//' > "$out/obj/variants"
{
	echo "/* made by build.sh */"
	for h in "$dksh"/*_vert.h "$dksh"/*_frag.h "$dksh"/*_comp.h; do echo "#include \"$h\""; done
	echo "static const struct { const char *name; const unsigned char *code; unsigned bytes; int stage; } dksh_names[] = {"
	while read -r name file profile defines; do
		[ -n "$name" ] && [ -f "$dksh/$name.h" ] || continue
		case $profile in vs) stage=0 ;; ps) stage=1 ;; cs) stage=2 ;; esac
		echo "   { \"$name\", dksh_$name, sizeof(dksh_$name), $stage },"
	done < "$out/obj/variants"
	echo "};"
	echo "#define DKSH_NAMES ((int)(sizeof(dksh_names) / sizeof(dksh_names[0])))"
} > "$out/dksh_names.h"
while read -r name file profile defines; do
	[ -n "$name" ] && [ -f "$dksh/$name.h" ] || continue
	case $profile in vs) stage=vert ;; ps) stage=frag ;; cs) stage=comp ;; esac
	glslangValidator -V --target-env vulkan1.0 -S $stage -I"$shaders" $defines \
		-o "$out/obj/$name.spv" "$shaders/$file" > "$out/obj/log" 2>&1 || { cat "$out/obj/log"; exit 1; }
	spirv-cross --version 460 --no-es --separate-shader-objects --glsl-emit-push-constant-as-ubo --output "$out/glsl/$name.glsl" "$out/obj/$name.spv" \
		> "$out/obj/log" 2>&1 || { cat "$out/obj/log"; exit 1; }
	# Mesa's software driver ends at 4.50, and nothing in them needs more;
	# the units dk_gl.c binds: the textures' bindings less common.glsl's TEX_BINDING
	awk '/^#version/ { print "#version 450"; next } { if (match($0, /layout\(binding = [0-9]+\) uniform sampler/)) {
		s = substr($0, RSTART); n = s; sub(/^layout\(binding = /, "", n); sub(/\).*/, "", n)
		sub(/binding = [0-9]+/, "binding = " (n - 2)) } print }' "$out/glsl/$name.glsl" > "$out/obj/t" \
		&& mv "$out/obj/t" "$out/glsl/$name.glsl"
done < "$out/obj/variants"
echo "built for $(grep -c 'dksh_.*sizeof' "$out/dksh_names.h") shaders"
