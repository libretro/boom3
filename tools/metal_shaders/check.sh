#!/bin/sh
# The AIR the Metal renderer carries is whole, and is this GLSL's.
#
# CI does not rebuild the AIR: that takes the opt of LLVM 3.5, which no
# runner has.  It checks what it can without it: that every variant still
# gets as far as the one-function SPIR-V gen_air.py reads (where glslang
# and spirv-tools are installed), that each committed container is whole
# and carries both platforms, that each was built from the GLSL as it now
# is, that the index is the program table's, that a vertex shader and the
# fragment shader it is paired with agree on what passes between them -
# and that no Metal shading language, and no loose shader file of any
# kind, has been written into the tree.
set -e
here=$(cd "$(dirname "$0")" && pwd)

if command -v glslangValidator > /dev/null 2>&1 && command -v spirv-opt > /dev/null 2>&1 \
		&& command -v spirv-val > /dev/null 2>&1; then
	log=$(mktemp)
	trap 'rm -f "$log"' EXIT
	if ! sh "$here/compile.sh" stages=spv > "$log" 2>&1; then
		echo "FAILED: a shader variant no longer gets through to one-function SPIR-V"
		cat "$log"
		exit 1
	fi
	n=$(grep -c ': one function$' "$log" || true)
	if [ "${n:-0}" -lt 40 ]; then
		echo "FAILED: only ${n:-0} variants came through; expected the whole set"
		cat "$log"
		exit 1
	fi
	echo "$n shader variants reach the SPIR-V the AIR is made from"
else
	echo "glslangValidator or spirv-tools not found; the stages before the AIR not checked"
fi

python3 "$here/air.py" check
