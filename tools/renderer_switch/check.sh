#!/bin/sh
# Games one after another in one loaded copy of the core, each on a renderer
# of its own: every frame and its share of the sound has to be what the same
# game gives alone, in a process of its own.
#
#   sh tools/renderer_switch/check.sh <core> <frames> <renderer>:<content> ...
#
# as in
#
#   sh tools/renderer_switch/check.sh neo/boom3_libretro.so 300 \
#       arb2:/games/doom3/base/pak000.pk4 vulkan:/games/quake4/q4base/pak001.pk4 \
#       arb2:/games/quake4/q4base/pak001.pk4 vulkan:/games/doom3/base/pak000.pk4
#
# The renderers are doom_renderer's values.  A core of Windows (.dll) takes
# d3d9, d3d11 and d3d12, under $WINE where this is not Windows.  Data that
# waits in the menu gets an autoexec.cfg: tools/gate_data/README.md.
#
# OPTIONS="key=value|key=value" is given to every host, OUT is a directory
# to keep what was printed in.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
if [ $# -lt 3 ]; then
	echo "usage: $0 <core> <frames> <renderer>:<content> ..."
	exit 2
fi
CORE=$1
FRAMES=$2
shift 2

case $CORE in
*.dll) make -s -C "$HERE" windows; EXE=.exe; SO=dll; RUN=${WINE-} ;;
*)     make -s -C "$HERE" all;     EXE=;     SO=so;  RUN= ;;
esac

if [ -z "$OUT" ]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"

turn() {
	case ${1%%:*} in
	vulkan)            host=vk_host ;;
	d3d9|d3d11|d3d12)  host=${1%%:*}_host ;;
	*)                 host=egl_host ;;
	esac
	echo "$HERE/$host.$SO|${1#*:}|$FRAMES|sound=1|doom_renderer=${1%%:*}${OPTIONS:+|$OPTIONS}"
}

# the save directories are the runs' own: a config of an earlier run shifts
# the frame that a level comes on
rm -rf "$OUT"/alone* "$OUT"/turns*
n=0
for t in "$@"; do
	mkdir -p "$OUT/alone$n.0.sys" "$OUT/turns.$n.sys"
	if ! $RUN "$HERE/renderer_switch$EXE" "$CORE" "$OUT/alone$n" "$(turn "$t")" 2> "$OUT/alone$n.log"; then
		echo "FAIL  $t does not run alone"
		tail -5 "$OUT/alone$n.log"
		exit 1
	fi
	# what the core says itself, in between, names its directories
	grep "^frame\|^sound" "$OUT/alone$n.0" > "$OUT/alone$n.txt" || true
	echo "$t" > "$OUT/alone$n.turn"
	n=$((n + 1))
done
turns=$n

# (a list of arguments that can have spaces in them)
i=$#
while [ $i -gt 0 ]; do
	t=$1
	shift
	set -- "$@" "$(turn "$t")"
	i=$((i - 1))
done
fail=0
if ! $RUN "$HERE/renderer_switch$EXE" "$CORE" "$OUT/turns" "$@" 2> "$OUT/turns.log"; then
	echo "FAIL  the turns stopped"
	tail -5 "$OUT/turns.log"
	fail=1
fi

n=0
while [ $n -lt $turns ]; do
	t=$(cat "$OUT/alone$n.turn")
	grep "^frame\|^sound" "$OUT/turns.$n" > "$OUT/turns$n.txt" 2>/dev/null || true
	total=$(grep -c "^frame" "$OUT/alone$n.txt" || true)
	kinds=$(sed -n 's/^frame [0-9]* //p' "$OUT/alone$n.txt" | sort -u | wc -l)
	if [ "$kinds" -lt 10 ]; then
		echo "FAIL  turn $n, $t: only $kinds different pictures in $total frames, which shows nothing"
		fail=1
	elif cmp -s "$OUT/alone$n.txt" "$OUT/turns$n.txt"; then
		echo "ok    turn $n, $t: $total frames, $kinds pictures"
	else
		echo "FAIL  turn $n, $t: not as it is alone, from"
		diff "$OUT/alone$n.txt" "$OUT/turns$n.txt" | head -4 || true
		fail=1
	fi
	n=$((n + 1))
done
[ $fail -eq 0 ] || { echo "FAILED"; exit 1; }
