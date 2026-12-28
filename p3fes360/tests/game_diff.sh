#!/bin/sh
# Every function of the game on the same pseudo-random machines, x86-64 against big-endian PowerPC:
#   tests/game_diff.sh <x86 build> <ppc build> [seeds]        (host/game_diff.cpp says what is compared)
set -eu
x86=$1 ppc=$2 seeds=${3:-8} n=$(nproc)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
pids=
i=0
while [ $i -lt "$n" ]; do
  ( "$x86/game_diff" "$seeds" $i "$n" > "$out/x86.$i" 2> "$out/err.$i" &&
    qemu-ppc "$ppc/game_diff" "$seeds" $i "$n" > "$out/ppc.$i" 2>> "$out/err.$i" ) & pids="$pids $!"
  i=$((i + 1))
done
for p in $pids; do wait "$p" || { cat "$out"/err.*; exit 1; }; done
cat "$out"/x86.* | sort > "$out/x86"
cat "$out"/ppc.* | sort > "$out/ppc"
awk '$4 == "return" { r[$1] } { a[$1] } END { print NR " runs of " length(a) " entry points; " length(r) " ran to their end at least once" }' "$out/x86"
if diff "$out/x86" "$out/ppc" > "$out/diff"; then echo "identical"; else head -20 "$out/diff"; exit 1; fi
