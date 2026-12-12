#!/bin/sh
# The regression suite: every test this repo has, none of which touches an audio device, the
# installed app, the keychain or the LMS server.
#   engine conversion   every 24-bit sample through the Float32 the HAL gets (exhaustive)
#   engine output       output_coreaudio.c against a fake HAL, linked with upstream's own output.c,
#                       buffer.c, output_pack.c and dop.c (hog, rates, retries, volume both ways),
#                       and the scenario matrix: ~25,700 plays through LMS's strm commands, every
#                       frame the device gets checked (silence format, rate, order, delay, switches)
#   engine name         slimproto.c's player name: the answer to LMS's name query, the name and
#                       its server stored, and a model of LMS's side (no loop with a held rename)
#   engine pcm header   pcm.c's WAV/AIFF header reader (-W): a header's depth, rate and byte order
#                       over LMS's announce, from what SqueezeDSP, FFmpeg and macOS write
#   swift               PlayerCore: probe parsing, arguments, settings, menu lock, volume curve and
#                       pushes, following the macOS output, App Transport Security, the server
#                       choice, agent.log's LMS lines, Now Playing (the setting, which player holds
#                       the slot, streams, artwork, commands, the cometd feed) and the update notice
#                       (versions, when a check is due, what a check shows); the diagnostics (an error's
#                       codes from a real refused write, the log lines, the menu's run of diagnose.sh and
#                       its time limit); built outside the repo, in the folder scripts/build.sh uses
#   install.sh          the installer in a sandbox with shimmed system tools
#   diagnose.sh         the diagnostics in a sandbox with shimmed system tools: each folder state
#                       (writable, read-only, locked, missing) reported, nothing changed or left behind
#   scratch guard       the planted-bug runners' scratch dir guard (scripts/tests/scratch_guard.sh)
#                       on hostile paths in a fake repo: never the repo, never a folder it did not make
# Each suite is judged by its summary line AND its exit code; a suite that dies before its summary
# fails. Exits 0 only if every suite passed. scripts/build.sh runs it, and stops on a failure.
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
LOGS=$(mktemp -d)
trap 'rm -rf "$LOGS"' EXIT
results=""
bad=0

# $1 name, $2 the summary line's pattern for a pass, then the command
suite() {
	name=$1 pattern=$2
	shift 2
	echo "== $name"
	"$@" > "$LOGS/$name.log" 2>&1
	status=$?
	grep -E 'FAILED|✘|error:|result:|Test run with|tests, [0-9]+ passed|^conversion:' "$LOGS/$name.log" | grep -v 'search path' | sed 's/^/   /'
	if [ $status -eq 0 ] && grep -qE "$pattern" "$LOGS/$name.log"; then
		results="$results
PASS  $name"
	else
		bad=1
		summary=$(grep -E 'tests, [0-9]+ passed|Test run with|^conversion:' "$LOGS/$name.log" | tail -1)
		results="$results
FAIL  $name (exit $status, ${summary:-no summary line: it died first})"
		tail -20 "$LOGS/$name.log" | sed 's/^/   | /'
	fi
}

make -C "$ROOT/engine" -f Makefile.coreaudio tests/test_conversion tests/test_output_coreaudio tests/test_slimproto_name tests/test_pcm_header > "$LOGS/make.log" 2>&1 ||
	{ cat "$LOGS/make.log"; echo "FAIL: the engine tests did not build"; exit 1; }

suite "engine conversion" '^result: PASS$' "$ROOT/engine/tests/test_conversion"
suite "engine output" '^result: PASS$' "$ROOT/engine/tests/test_output_coreaudio"
suite "engine name" '^result: PASS$' "$ROOT/engine/tests/test_slimproto_name"
suite "engine pcm header" '^result: PASS$' "$ROOT/engine/tests/test_pcm_header"
# Command Line Tools 27.0 (Swift 6.4): found by search, the Swift Testing macro plugin fails to load
# in about half the compiles ("plugin for module 'TestingMacros' not found"), even for a package
# with one test; named directly, 12 of 12 loaded (measured 2026-10-10). Xcode keeps it elsewhere.
TESTING_MACROS=/Library/Developer/CommandLineTools/usr/lib/swift/host/plugins/testing/libTestingMacros.dylib
set --
[ -f "$TESTING_MACROS" ] && set -- -Xswiftc -load-plugin-library -Xswiftc "$TESTING_MACROS"
# Outside the repo, in scripts/build.sh's folder (it sets LYRIONPLAY_BUILD_DIR; the same default here): in
# an iCloud Drive folder the File Provider stamps com.apple.FinderInfo on the new test bundle, and codesign
# refuses it ("detritus not allowed", measured 2026-11-26)
SWIFT_BUILD="${LYRIONPLAY_BUILD_DIR:-$HOME/Library/Caches/LyrionPlay-build}/swift"
suite "swift" 'Test run with [0-9]+ tests? in [0-9]+ suites? passed' swift test --package-path "$ROOT/app" --scratch-path "$SWIFT_BUILD" "$@"
suite "install.sh" '^result: PASS$' sh "$ROOT/scripts/tests/test_install.sh"
suite "diagnose.sh" '^result: PASS$' sh "$ROOT/scripts/tests/test_diagnose.sh"
suite "scratch guard" '^result: PASS$' sh "$ROOT/scripts/tests/test_scratch_guard.sh"

echo "$results"
[ $bad -eq 0 ] && echo "regression suite: PASS" || echo "regression suite: FAIL"
exit $bad
