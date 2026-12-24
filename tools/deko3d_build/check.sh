#!/bin/sh
# The deko3d backend still compiles.
#
# It is built only for the Switch, so nothing else compiles it and a change
# to the interface the backends share can break it without anything
# noticing.  This compiles it, syntax only, against deko3d.h - which is
# devkitPro's and not in the tree: the check runs where $DEVKITPRO has it,
# or where DEKO3D_INCLUDE names a directory holding it, and says so and
# passes where neither does.  deko3d.h is plain C with nothing of the
# Switch in it, so any C99 compiler will do for this; the build that
# counts is devkitA64's.
set -e
here=$(cd "$(dirname "$0")" && pwd)
neo="$here/../../neo"

fail=0

# The backend must define nothing in deko3d's namespace: dk, Dk and DK_
# are the library's.  The backend's own names are deko3d_, dko_ and DKO_.
bad=$(grep -n -E '^[[:space:]]*#[[:space:]]*define[[:space:]]+DK_|^(static[[:space:]]+)?[A-Za-z_][A-Za-z0-9_ \*]*[[:space:]\*](dk[A-Z][A-Za-z0-9]*|Dk[A-Z][A-Za-z0-9]*)[[:space:]]*\(' \
	"$neo"/renderer/deko3d/*.c "$neo"/renderer/deko3d/*.h 2>/dev/null \
	| grep -v -E '^\S+:[0-9]+:[[:space:]]+(return|if|else|while|for)\b' || true)
if [ -n "$bad" ]; then
	echo "FAILED  the deko3d backend defines these in deko3d's namespace:"
	echo "$bad" | sed 's/^/          /'
	fail=1
fi

inc=${DEKO3D_INCLUDE:-}
if [ -z "$inc" ] && [ -n "$DEVKITPRO" ] && [ -f "$DEVKITPRO/libnx/include/deko3d.h" ]; then
	inc="$DEVKITPRO/libnx/include"
fi
if [ -z "$inc" ] || [ ! -f "$inc/deko3d.h" ]; then
	[ $fail -eq 0 ] || { echo FAILED; exit 1; }
	echo "deko3d.h not found (DEKO3D_INCLUDE or DEVKITPRO); deko3d backend not compiled, names checked"
	exit 0
fi

CC=${CC:-cc}

for src in "$neo"/renderer/deko3d/*.c "$neo/renderer/native_dispatch.c"; do
	printf '%s: ' "${src#$neo/}"
	if "$CC" -std=gnu11 -fsyntax-only -Wall -Wextra -Wno-unused-parameter \
			-Wdeclaration-after-statement -Werror=implicit-function-declaration "$src" \
			-I"$inc" -I"$neo" -I"$neo/sys/libretro-common/include" -I"$neo/renderer" \
			-DHAVE_DEKO3D_RENDERER -DBOOM3_NATIVE_DISPATCH 2>"$here/err.log"; then
		if [ -s "$here/err.log" ]; then
			echo WARNINGS
			cat "$here/err.log"
			fail=1
		else
			echo ok
		fi
	else
		echo FAILED
		cat "$here/err.log"
		fail=1
	fi
done
rm -f "$here/err.log"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# The library is the frontend's, which may have been built without: every
# function of it is referred to weakly, so that the core links there too
for src in "$neo"/renderer/deko3d/*.c; do
	"$CC" -std=gnu11 -O1 -c -w "$src" -o "$tmp/o.o" -I"$inc" -I"$neo" -I"$neo/sys/libretro-common/include" \
		-I"$neo/renderer" -DHAVE_DEKO3D_RENDERER -DBOOM3_NATIVE_DISPATCH || { fail=1; continue; }
	strong=$(nm "$tmp/o.o" | sed -n 's/^ *U \(dk[A-Z].*\)/\1/p')
	[ -z "$strong" ] || { echo "FAILED  not in DKO_LIBRARY and the weak list (deko3d_internal.h):" $strong; fail=1; }
done

# The right side of a triangle, and with the Switch 2's header and shaders
echo '#include <deko3d.h>' > "$tmp/drako3d.h"
for s2 in "" -D__SWITCH2__; do
	"$CC" -std=gnu11 -O1 -Wall -Wextra $s2 -o "$tmp/faces_test" "$here/faces_test.c" -I"$tmp" -I"$inc" -I"$neo" \
		-I"$neo/sys/libretro-common/include" -I"$neo/renderer" -DHAVE_DEKO3D_RENDERER -DBOOM3_NATIVE_DISPATCH \
		&& "$tmp/faces_test" || fail=1
done

[ $fail -eq 0 ] || { echo FAILED; exit 1; }
echo "the deko3d backend compiles, for either Switch, and draws the right side of a triangle"
