#!/bin/sh
# Every shader the Vulkan renderer draws with still gets as far as the
# bytecode the Direct3D renderers carry.
#
# What the core carries is DXBC for D3D11 and DXIL for D3D12.  CI does not
# rebuild either; it checks the stages before them - that no change under
# neo/renderer/vk/shaders has left a variant that glslang or spirv-cross
# cannot get through - and then that the committed D3D11 bytecode is whole
# and was built from the GLSL as it now is (dxbc.py check).  The HLSL the
# bytecode compilers have to be handed lives in a temporary directory and
# goes with it; none may appear in the tree.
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
	"$here/../../neo/renderer/deko3d" "$here/../../neo/renderer/d3d9" \
	\( -name '*.hlsl' -o -name '*.glsl' -o -name '*.dksh' \) 2>/dev/null || true)
if [ -n "$stray" ]; then
	echo "FAILED: shader source or loose bytecode was written into the tree:"
	echo "$stray" | sed 's/^/          /'
	echo "        the renderers carry bytecode as headers; HLSL and the GLSL uam"
	echo "        reads are temporaries the toolchain needs"
	exit 1
fi

echo "$n shader variants reach the bytecode stage, no HLSL left in the tree"

# the D3D11 bytecode the tree carries: whole, and built from this GLSL
python3 "$here/dxbc.py" check
python3 "$here/d3dbc.py" check
