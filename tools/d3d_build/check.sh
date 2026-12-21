#!/bin/sh
# The Direct3D backends still compile.
#
# They are off in every build until each can answer a draw, so nothing
# links them and a change elsewhere can break them without anything
# noticing.  This compiles them for Windows with mingw-w64, as C89, with
# the warnings the core is held to.
set -e
here=$(cd "$(dirname "$0")" && pwd)
neo="$here/../../neo"

CC=${CC_MINGW:-x86_64-w64-mingw32-gcc}
if ! command -v "$CC" > /dev/null 2>&1; then
	echo "$CC not found; Direct3D backends not compiled"
	exit 0
fi

sources=$(find "$neo/renderer/d3d11" "$neo/renderer/d3d12" -name '*.c' 2>/dev/null | sort)
if [ -z "$sources" ]; then
	echo "no Direct3D sources yet"
	exit 0
fi

fail=0

# The backends must define nothing in Microsoft's namespace.  D3D11_ and
# D3D12_ belong to d3d11.h and d3d12.h, which already have
# D3D11_CULL_NONE, D3D11_CULL_BACK and D3D11_CULL_FRONT among a few
# hundred others; a backend enumerator that collides with one of those is
# a build error on the day someone turns the renderer on, and a silent
# wrong value if the collision is between two enumerators of the same
# spelling.  The backends' own enumerations are DX11_ and DX12_.
for hdr in $(find "$neo/renderer/d3d11" "$neo/renderer/d3d12" -name '*.h' 2>/dev/null | sort); do
	# an enumerator or macro the backend itself defines, in Microsoft's prefix
	bad=$(sed -n -E 's/^[[:space:]]*(D3D1[12]_[A-Z0-9_]+)[[:space:]]*(=|,).*/\1/p; s/^[[:space:]]*#[[:space:]]*define[[:space:]]+(D3D1[12]_[A-Z0-9_]+).*/\1/p' "$hdr" \
		| grep -v -E '^(D3D11|D3D12)_(INTERNAL|BACKEND)_H$' || true)
	if [ -n "$bad" ]; then
		echo "FAILED  ${hdr#$neo/} defines these in Microsoft's namespace:"
		echo "$bad" | sed 's/^/          /'
		echo "        the backends' own names are DX11_ and DX12_"
		fail=1
	fi
done

for src in $sources; do
	printf '%s: ' "${src#$neo/}"
	if "$CC" -std=c89 -pedantic -Wall -Wextra -Wno-long-long -Wno-unused-parameter \
			-c -o /dev/null "$src" \
			-I"$neo" -I"$neo/sys/libretro-common/include" \
			-DHAVE_D3D11 -DHAVE_D3D12 2>"$here/err.log"; then
		echo ok
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
done
rm -f "$here/err.log"

[ $fail -eq 0 ] || { echo FAILED; exit 1; }
echo "the Direct3D backends compile"
