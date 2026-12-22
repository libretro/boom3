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

sources=$(find "$neo/renderer/d3d9" "$neo/renderer/d3d11" "$neo/renderer/d3d12" -name '*.c' 2>/dev/null | sort)
# the dispatcher holds the backend in its table, so it is compiled with it
[ -n "$sources" ] && sources="$sources $neo/renderer/native_dispatch.c"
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
for hdr in $(find "$neo/renderer/d3d9" "$neo/renderer/d3d11" "$neo/renderer/d3d12" -maxdepth 1 -name '*.h' 2>/dev/null | sort); do
	# an enumerator or macro the backend itself defines, in Microsoft's prefix
	bad=$(sed -n -E 's/^[[:space:]]*(D3D(9|1[12]|[A-Z]+)_[A-Z0-9_]+)[[:space:]]*(=|,).*/\1/p; s/^[[:space:]]*#[[:space:]]*define[[:space:]]+(D3D(9|1[12]|[A-Z]+)_[A-Z0-9_]+).*/\1/p' "$hdr" \
		| grep -v -E '^(D3D9|D3D11|D3D12)_(INTERNAL|BACKEND)_H$' || true)
	if [ -n "$bad" ]; then
		echo "FAILED  ${hdr#$neo/} defines these in Microsoft's namespace:"
		echo "$bad" | sed 's/^/          /'
		echo "        the backends' own names are DX9_, DX11_ and DX12_"
		fail=1
	fi
done

for src in $sources; do
	printf '%s: ' "${src#$neo/}"
	if "$CC" -std=c89 -pedantic -Wall -Wextra -Wno-long-long -Wno-unused-parameter \
			-Werror=implicit-function-declaration -c -o /dev/null "$src" \
			-I"$neo" -I"$neo/sys/libretro-common/include" \
			-I"$neo/renderer" -DHAVE_D3D9_RENDERER -DHAVE_D3D11 -DHAVE_D3D11_RENDERER -DHAVE_D3D12 -DHAVE_D3D12_RENDERER -DBOOM3_NATIVE_DISPATCH 2>"$here/err.log"; then
		echo ok
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
done
rm -f "$here/err.log"

# Every d3d11_/d3d12_ function the backend's own files call is defined by
# one of them.  Compiling each on its own never says otherwise - the call is
# just an undefined symbol - so a module that is declared and never written
# looks fine until the renderer is turned on and the link fails.
if [ $fail -eq 0 ] && command -v "${NM_MINGW:-x86_64-w64-mingw32-nm}" > /dev/null 2>&1; then
	NM=${NM_MINGW:-x86_64-w64-mingw32-nm}
	objdir=$(mktemp -d)
	for src in $sources; do
		"$CC" -std=c89 -c -o "$objdir/$(basename "$src" .c).o" "$src" \
			-I"$neo" -I"$neo/sys/libretro-common/include" \
			-I"$neo/renderer" -DHAVE_D3D9_RENDERER -DHAVE_D3D11 -DHAVE_D3D11_RENDERER -DHAVE_D3D12 -DHAVE_D3D12_RENDERER -DBOOM3_NATIVE_DISPATCH 2> /dev/null || true
	done
	defined=$("$NM" --defined-only "$objdir"/*.o 2>/dev/null | sed -n 's/.* [TtDdBbRr] //p' | sort -u)
	wanted=$("$NM" --undefined-only "$objdir"/*.o 2>/dev/null | sed -n 's/.* U //p' | sort -u \
		| grep -E '^(d3d9|dx9|d3d1[12]|dx1[12])_' || true)
	missing=""
	for sym in $wanted; do
		echo "$defined" | grep -qx "$sym" || missing="$missing $sym"
	done
	rm -rf "$objdir"
	if [ -n "$missing" ]; then
		echo "FAILED  the backends call these and define none of them:"
		for sym in $missing; do
			echo "          $sym"
		done
		fail=1
	else
		echo "every backend function the backends call is defined"
	fi
fi

# The host the renderer is run under (tools/d3d11_host) builds with the same
# compiler, so a change to the render interface it serves is caught here.
if [ -f "$here/../d3d11_host/d3d11_host.c" ]; then
	printf 'tools/d3d11_host/d3d11_host.c: '
	if "$CC" -std=c89 -pedantic -Wall -Wno-long-long -c -o /dev/null "$here/../d3d11_host/d3d11_host.c" \
			-I"$neo/sys/libretro-common/include" 2>"$here/err.log"; then
		echo ok
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
	rm -f "$here/err.log"
fi

if [ -f "$here/../d3d9_host/d3d9_host.c" ]; then
	printf 'tools/d3d9_host/d3d9_host.c: '
	if "$CC" -std=c89 -pedantic -Wall -Wno-long-long -c -o /dev/null "$here/../d3d9_host/d3d9_host.c" \
			-I"$neo/sys/libretro-common/include" 2>"$here/err.log"; then
		echo ok
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
	rm -f "$here/err.log"
fi

if [ -f "$here/../d3d12_host/d3d12_host.c" ]; then
	printf 'tools/d3d12_host/d3d12_host.c: '
	if "$CC" -std=c89 -pedantic -Wall -Wno-long-long -c -o /dev/null "$here/../d3d12_host/d3d12_host.c" \
			-I"$neo/sys/libretro-common/include" 2>"$here/err.log"; then
		echo ok
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
	rm -f "$here/err.log"
fi

# The description itself needs no comparing any more: d3d11_backend.h is
# expanded from the same list as the dispatcher's table, with the types
# vk_backend.h declares, so a backend that took a different struct or
# argument list would not have compiled above.  What is left to check is
# that the table links - that every one of the functions it names is
# defined - which the loop above did, with the dispatcher among the
# sources.

[ $fail -eq 0 ] || { echo FAILED; exit 1; }
echo "the Direct3D backends compile"
