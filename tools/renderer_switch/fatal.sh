#!/bin/sh
# A fatal error ends the game and never the frontend's process: the core asks
# to be unloaded, says why, and plays the next game as if nothing had been.
#
#   sh tools/renderer_switch/fatal.sh <core.so> [<path>/demo00.pk4 [<renderer>]]
#
# Without a game: data that is not one, made here.  With the free demo of
# Doom 3 also a script that does not compile, a fatal error in the game, and
# a game that is left while it starts or loads; the demo is loaded after each
# of them in the same copy of the core, and has to be what it is alone.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
if [ $# -lt 1 ]; then
	echo "usage: $0 <core.so> [<demo00.pk4> [<renderer>]]"
	exit 2
fi
CORE=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
DEMO=$2
RENDERER=${3:-arb2}
HOST=egl_host
[ "$RENDERER" = vulkan ] && HOST=vk_host

make -s -C "$HERE" renderer_switch $HOST.so
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
fail=0

if nm -D "$CORE" | grep -qE ' U (exit|_exit|_Exit|quick_exit)(@|$)'; then
	echo "FAIL  the core can end the process"
	fail=1
fi

mkdir -p "$OUT/none/base" "$OUT/bare/base"
python3 - "$OUT" <<'EOF'
import sys, zipfile
out = sys.argv[1]
z = zipfile.ZipFile(out + '/none/base/pak000.pk4', 'w')
z.writestr('readme.txt', 'nothing of a game')
z.close()
z = zipfile.ZipFile(out + '/bare/base/pak000.pk4', 'w')
z.writestr('default.cfg', '\n')
z.writestr('script/doom_main.script', 'void doom_main() {}\n')
z.close()
EOF

turn() {
	echo "$HERE/$HOST.so|$1|$2|sound=1|doom_renderer=$RENDERER|doom_resolution=480x272"
}
run() {
	# run <name> <turn> ...
	name=$1; shift
	i=0
	while [ $i -lt $# ]; do mkdir -p "$OUT/$name.$i.sys"; i=$((i + 1)); done
	"$HERE/renderer_switch" "$CORE" "$OUT/$name" "$@" 2> "$OUT/$name.log"
}
printed() {
	grep '^frame\|^sound' "$1" || true
}

# the one kind after the other, and again
if run made "$(turn "$OUT/none/base/pak000.pk4" 60)" "$(turn "$OUT/bare/base/pak000.pk4" 60)" \
		"$(turn "$OUT/none/base/pak000.pk4" 60)" \
		&& [ "$(grep -c 'The game had to stop' "$OUT/made.log")" = 3 ] \
		&& [ "$(grep -c 'asked to shut down' "$OUT/made.log")" = 3 ]; then
	echo "ok    no game data, half of it, none again"
else
	echo "FAIL  data that is not a game"
	tail -5 "$OUT/made.log"
	fail=1
fi

if [ -n "$DEMO" ]; then
	DEMO=$(cd "$(dirname "$DEMO")" && pwd)/$(basename "$DEMO")
	for d in good script error; do
		mkdir -p "$OUT/$d/demo"
		ln -s "$DEMO" "$OUT/$d/demo/demo00.pk4"
		printf 'seta com_skipIntroVideo "1"\nwait 60\nmap game/demo_mars_city1\n' > "$OUT/$d/demo/autoexec.cfg"
	done
	mkdir "$OUT/script/demo/script"
	echo 'void doom_main() { nosuch(); }' > "$OUT/script/demo/script/doom_main.script"
	printf 'wait 100\nset com_allowConsole 1\nset developer 1\nset net_allowCheats 1\nerror 1\n' >> "$OUT/error/demo/autoexec.cfg"

	good=$(turn "$OUT/good/demo/demo00.pk4" 300)
	run alone "$good"
	printed "$OUT/alone.0" > "$OUT/alone.txt"
	after() {
		# after <what> <stops or not> <turn>
		if run after "$3" "$good" && [ "$(grep -c 'The game had to stop' "$OUT/after.log")" = "$2" ] \
				&& printed "$OUT/after.1" | cmp -s - "$OUT/alone.txt"; then
			echo "ok    the game after $1"
		else
			echo "FAIL  the game after $1"
			tail -5 "$OUT/after.log"
			fail=1
		fi
		rm -rf "$OUT"/after*
	}
	after "a script that does not compile" 1 "$(turn "$OUT/script/demo/demo00.pk4" 300)"
	after "a fatal error in the game" 1 "$(turn "$OUT/error/demo/demo00.pk4" 400)"
	after "one that was still starting" 0 "$(turn "$OUT/good/demo/demo00.pk4" 14)"
	after "one that was in the menu" 0 "$(turn "$OUT/good/demo/demo00.pk4" 40)"
	after "one that was loading its level" 0 "$(turn "$OUT/good/demo/demo00.pk4" 90)"
fi
[ $fail -eq 0 ] || { echo "FAILED"; exit 1; }
