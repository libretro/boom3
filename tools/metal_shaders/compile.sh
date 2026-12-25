#!/bin/sh
# compile.sh: the Metal renderer's shaders, as the AIR the core carries:
# neo/renderer/metal/air/*.h, one per shader, and air_index.h.
#
# The pictures have to match, so the shaders are not written twice: the
# GLSL under neo/renderer/vk/shaders is compiled to SPIR-V exactly as
# tools/vk_shaders/compile.sh compiles it, made one function, and
# translated by gen_air.py to AIR - the Apple Intermediate Representation,
# in the .metallib container Metal loads.  The variants are
# tools/d3d_shaders/compile.sh's list, less the compute shaders: the Metal
# backend builds no shadow volumes on the GPU.
#
# What the core carries is AIR and nothing else.  No Metal shading language
# is written anywhere, not even into a temporary: gen_air.py goes from the
# SPIR-V to LLVM IR itself.
#
# Run after changing anything under neo/renderer/vk/shaders and commit the
# output; the core itself links nothing of the shader toolchain.  Needs
# glslangValidator (glslang-tools), spirv-opt and spirv-val (spirv-tools),
# python3, and the opt of LLVM 3.5, which gen_air.py says how to build:
#
#   OPT=<opt of LLVM 3.5> ./compile.sh [KEEP=<dir>]     from tools/metal_shaders
#
# stages=spv stops before the translation and writes nothing: every variant
# is taken as far as the one-function SPIR-V gen_air.py reads, which needs
# no LLVM.  check.sh runs that.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../neo/renderer/vk/shaders"
out="$here/../../neo/renderer/metal/air"

stages=
for arg in "$@"; do
	case $arg in
		KEEP=*) KEEP=${arg#KEEP=}; export KEEP ;;
		stages=spv) stages=spv ;;
		*) echo "unknown argument: $arg" >&2; exit 2 ;;
	esac
done

have() { command -v "$1" > /dev/null 2>&1; }
have glslangValidator || { echo "glslangValidator not found (glslang-tools)" >&2; exit 1; }
have spirv-opt        || { echo "spirv-opt not found (spirv-tools)" >&2; exit 1; }
[ "$stages" = spv ] || { [ -n "$OPT" ] && [ -x "$OPT" ]; } || { echo "OPT has to name the opt of LLVM 3.5 (see gen_air.py)" >&2; exit 1; }
export OPT

mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# name  source  stage  defines
sed -n '/^variants="/,/^"/p' "$here/../d3d_shaders/compile.sh" | sed 's/^variants="//; s/^"$//' > "$tmp/variants"

while read -r name file profile defines; do
	[ -z "$name" ] && continue
	case $profile in
		vs) stage=vert ;;
		ps) stage=frag ;;
		*)  continue ;;
	esac
	glslangValidator -V --target-env vulkan1.0 -S "$stage" -I"$src" $defines \
		-o "$tmp/$name.spv" "$src/$file" > "$tmp/log" 2>&1 \
		|| { echo "$name: GLSL to SPIR-V failed"; cat "$tmp/log"; exit 1; }
	spirv-val --target-env vulkan1.0 "$tmp/$name.spv"
	# one function, as gen_air.py wants it: a function that returns from
	# its middle is not inlined until its returns are one
	spirv-opt --merge-return --inline-entry-points-exhaustive --eliminate-dead-functions \
		"$tmp/$name.spv" -o "$tmp/$name.one.spv" > "$tmp/log" 2>&1 \
		|| { echo "$name: SPIR-V could not be made one function"; cat "$tmp/log"; exit 1; }
	if [ "$stages" = spv ]; then
		echo "$name: one function"
		continue
	fi
	hash=$(python3 "$here/../d3d_shaders/dxbc.py" srchash "$file" $defines)
	python3 "$here/gen_air.py" "$name" "$hash" "$tmp/$name.one.spv" "$out/$name.h"
	echo "$name: $(stat -c %s "$out/$name.h") bytes of header"
done < "$tmp/variants"

[ "$stages" = spv ] || python3 "$here/air.py" index
