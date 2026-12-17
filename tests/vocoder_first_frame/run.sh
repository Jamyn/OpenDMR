#!/bin/sh
# sh run.sh TREE SPEECH   the first frame of 72 modelled transmissions (first_frame.c), exit status 1 if one is not silence
#   TREE: an OpenDMR checkout with its submodules; SPEECH: 8 kHz 16-bit mono (vocoder/py/zh6_input.py writes one)
[ $# -eq 2 ] || { sed -n '2,3p' "$0"; exit 2; }
T=$(cd "$1" && pwd) && IN=$(realpath "$2") && [ -r "$IN" ] && cd "$(dirname "$0")" || exit 2
B=$(grep -q 'bool vocoderEncodeFrame(' "$T/src/dmr/vocoder.h" && echo -DHAVE_BOOL)
V=$T/vocoder/c/ambe
X=$(mktemp) || exit 2
trap 'rm -f "$X"' EXIT
echo "OpenDMR $(git -C "$T" describe --always --abbrev=7 --exclude '*'), vocoder $(git -C "$T/vocoder" rev-parse --short HEAD)"
gcc -O1 -w $B -Istubs -I"$T/src" -I"$T/src/dmr" -I"$V" -I"$T/p25/c/imbe" first_frame.c "$V"/*.c "$T"/p25/c/imbe/*.c -lm -o "$X" &&
    "$X" "$IN"
