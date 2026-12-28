#!/bin/sh
# Boot test: the emulator must stay up and draw something.
# Usage: tests/smoke.sh path/to/basilisk2 path/to/mac.rom [boot-disk.img]
# Needs: xvfb-run, ImageMagick. A disk image is copied, never modified.
set -eu
[ $# -ge 2 ] || { echo "usage: $0 basilisk2 rom [disk]"; exit 2; }
BIN=$(realpath "$1"); ROM=$(realpath "$2")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
printf 'rom %s\nramsize 33554432\nmodelid 14\ncpu 4\nfpu true\nether slirp\nnocdrom true\nscreen win/640/480\n' "$ROM" > "$T/.basilisk_ii_prefs"
if [ $# -ge 3 ]; then cp "$3" "$T/disk.img"; echo "disk $T/disk.img" >> "$T/.basilisk_ii_prefs"; fi
export HOME="$T" SDL_AUDIO_DRIVER=dummy SDL_VIDEO_DRIVER=x11 BIN T
xvfb-run -a -s "-screen 0 640x480x24" sh -c '
	"$BIN" > "$T/log" 2>&1 & P=$!
	sleep 15
	if ! kill -0 $P 2>/dev/null; then echo "FAIL: emulator exited"; cat "$T/log"; exit 1; fi
	import -window root "$T/screen.png"
	kill -9 $P
	mean=$(convert "$T/screen.png" -format "%[fx:int(mean*100)]" info:)
	if [ "$mean" -lt 10 ]; then echo "FAIL: screen is black"; exit 1; fi
	echo "PASS (screen brightness $mean%)"
'
