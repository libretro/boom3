#!/bin/sh
# Every shader the Vulkan renderer draws with still gets as far as the
# bytecode the Direct3D renderers carry.
#
# What the core carries is DXBC for D3D11 and DXIL for D3D12, and building
# either needs the Windows SDK, so what CI can check is the stages before
# it: that no change under neo/renderer/vk/shaders has left a variant that
# glslang or spirv-cross cannot get through. Nothing is written into the
# tree - the HLSL fxc and dxc have to be handed lives in a temporary
# directory and goes with it - so there is nothing here to compare against,
# only a run that has to succeed for all of them.
set -e
here=$(cd "$(dirname "$0")" && pwd)

if ! command -v glslangValidator > /dev/null 2>&1 || ! command -v spirv-cross > /dev/null 2>&1; then
	echo "glslangValidator or spirv-cross not found; Direct3D shader stages not checked"
	exit 0
fi

log=$(mktemp)
trap 'rm -f "$log"' EXIT

if ! sh "$here/compile.sh" stages=cross > "$log" 2>&1; then
	echo "FAILED: a shader variant no longer gets through to HLSL"
	cat "$log"
	exit 1
fi

n=$(grep -c ': cross-compiled$' "$log" || true)
if [ "${n:-0}" -lt 40 ]; then
	echo "FAILED: only ${n:-0} variants came through; expected the whole set"
	cat "$log"
	exit 1
fi

# and nothing may have been left behind in the tree
stray=$(find "$here" "$here/../../neo/renderer/d3d11" "$here/../../neo/renderer/d3d12" \
	-name '*.hlsl' 2>/dev/null || true)
if [ -n "$stray" ]; then
	echo "FAILED: HLSL was written into the tree:"
	echo "$stray" | sed 's/^/          /'
	echo "        the renderers carry bytecode; HLSL is a temporary the toolchain needs"
	exit 1
fi

echo "$n shader variants reach the bytecode stage, no HLSL left in the tree"
