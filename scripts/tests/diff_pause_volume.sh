#!/bin/sh
# (c) 2026 CrystalGipsy, for LyrionPlay. GNU General Public License v3 or later, as the engine it tests.
#
# The differential for A PAUSE LEAVES THE DEVICE ALONE: what the engine does to the device, before
# the change and after. The engine output suite's 480 differential scenarios (pause, resume, stop and
# play, LMS's volume and mute, the Mac's volume and mute keys, the sleep timer, a synced group's mute,
# a reconnect, the idle release; on three devices, shared and exclusive, from playing, paused, stopped
# and muted) are run through the engine as committed (output_coreaudio.c at <revision>, HEAD if none is
# given) and through the working tree's, each built into the same suite (`-DOCA_SOURCE`, with the
# Makefile's own compile line) in a new temporary folder, removed at the end; the working tree is never
# touched. Every call each engine made to the device (level, mute, rate) and every level it reported to
# the agent is written down, scenario by scenario, and the two are compared. Left out: the IOProc's
# start and stop and exclusive access taken and let go, which the change does not touch and whose order
# against the other calls varies from one run of the same engine to the next.
# The committed engine is given the levels the new one is to put on the device, by LMS's own commands
# and nothing else (em, in the test file): at a pause or a stop, the level from before LMS's fade goes
# back on; while paused or stopped, LMS's 0, or the rest of a fade a stop came in, is not put on; a
# resume's fade up is not put on until it reaches the device's level; after levels were kept off, the
# first put on unmutes a muted device. So the two must be the same, call for call: the change does
# nothing else to the device.
# Prints how many scenarios differ, and the first differences; exits 0 only if none do.
#   sh scripts/tests/diff_pause_volume.sh [<revision>]
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd -P)
REV=${1:-HEAD}
SHOW=${SHOW:-4}                  # the differing scenarios shown in full
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
cd "$ROOT/engine" || exit 1

if ! git -C "$ROOT" show "$REV:engine/output_coreaudio.c" > "$WORK/old.c" 2> "$WORK/git.log"; then
	echo "no engine at $REV:"; cat "$WORK/git.log"; exit 1
fi
cp output_coreaudio.c "$WORK/new.c"

BUILD=$(make -n -B -f Makefile.coreaudio tests/test_output_coreaudio | tr '\n\t' '  ' | sed 's/\\//g')
case "$BUILD" in
	*"-o tests/test_output_coreaudio "*) ;;
	*) echo "the Makefile's compile line was not understood: $BUILD"; exit 1 ;;
esac

for which in old new; do
	line=$(printf '%s' "$BUILD" | sed "s|-o tests/test_output_coreaudio |-DOCA_SOURCE='\"$WORK/$which.c\"' -I. -o $WORK/$which |")
	if ! sh -c "$line" > "$WORK/build-$which.log" 2>&1; then
		echo "the suite did not build with the $which engine:"; grep -m5 'error:' "$WORK/build-$which.log"; exit 1
	fi
	mkdir "$WORK/$which.out"
	if ! PAUSE_DIFF="$WORK/$which.out" "$WORK/$which" > "$WORK/run-$which.log" 2>&1; then
		echo "the $which engine's run did not finish:"; tail -5 "$WORK/run-$which.log"; exit 1
	fi
	echo "$(tail -1 "$WORK/run-$which.log")"
done

total=0 same=0 differ=0 shown=0
for f in "$WORK"/old.out/*.txt; do
	n=$(basename "$f")
	total=$((total + 1))
	for which in old new; do
		grep -v -x -e started -e stopped -e taken -e 'let go' "$WORK/$which.out/$n" > "$WORK/$which.cmp"
	done
	if cmp -s "$WORK/old.cmp" "$WORK/new.cmp"; then
		same=$((same + 1))
		continue
	fi
	differ=$((differ + 1))
	if [ "$shown" -lt "$SHOW" ]; then
		shown=$((shown + 1))
		echo
		echo "DIFFERS: $n: $(head -1 "$f")"
		diff -u --label "engine at $REV" --label "the working tree's" "$WORK/old.cmp" "$WORK/new.cmp" | sed -n '3,60p'
	fi
done
echo
echo "$total scenarios: $same the same, $differ differ"
[ "$total" -gt 0 ] && [ "$differ" -eq 0 ]
