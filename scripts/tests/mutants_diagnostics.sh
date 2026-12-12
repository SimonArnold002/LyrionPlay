#!/bin/sh
# (c) 2026 CrystalGipsy, for LyrionPlay. MIT, as the app it tests.
#
# Planted bugs for the fixes of /code-review 2026-12-09 findings 3, 5, 7 and 9 (DIAGNOSTICS FIRST) and
# 2026-12-12 (2) finding 3 and 2026-12-12 (3) findings 1 and 2:
# each mutant goes into a COPY (the working tree is never touched) and must make its tests FAIL.
#   - Swift (`PlayerCore/Diagnostics.swift`: `sameServerAndSwitches`, `DeviceCaps.logLine`): the
#     package is copied and DiagnosticsTests run on it;
#   - shell (`scripts/diagnose.sh`): a copy is run by scripts/tests/test_diagnose.sh.
# Prints one line per mutant and exits 0 only if every mutant was caught.
#   sh scripts/tests/mutants_diagnostics.sh [scratch dir]
# The copy goes in `app`, `orig` and `sh` folders made afresh in the scratch dir, under the shared guard
# (scripts/tests/scratch_guard.sh): with no scratch dir a new temporary folder is used and removed at the end.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd -P)
. "$ROOT/scripts/tests/scratch_guard.sh"
if [ $# -ge 1 ]; then scratch_dir "$ROOT" "$1"; else scratch_dir "$ROOT"; fi
remake app orig sh
cp -R "$ROOT/app/Package.swift" "$ROOT/app/Sources" "$ROOT/app/Tests" "$WORK/app/"
FILE="$WORK/app/Sources/PlayerCore/Diagnostics.swift"
cp "$FILE" "$WORK/orig/Diagnostics.swift"
SCRIPT="$WORK/sh/diagnose.sh"
MACROS=/Library/Developer/CommandLineTools/usr/lib/swift/host/plugins/testing/libTestingMacros.dylib
XFLAGS=""   # the path has no spaces: used unquoted, as words
[ -f "$MACROS" ] && XFLAGS="-Xswiftc -load-plugin-library -Xswiftc $MACROS"

caught=0 total=0
# replace <file> <old text> <new text>: one exact replacement, which must apply once
replace() {
	python3 -I -c 'import sys; p, a, b = sys.argv[1:]; s = open(p, encoding="utf-8").read(); assert s.count(a) == 1, "anchor"; open(p, "w", encoding="utf-8").write(s.replace(a, b))' "$1" "$2" "$3"
}

# swift_mutant <name> <old text> <new text>
swift_mutant() {
	total=$((total + 1))
	cp "$WORK/orig/Diagnostics.swift" "$FILE"
	replace "$FILE" "$2" "$3" || { echo "MUTANT NOT APPLIED: $1"; return; }
	out=$(swift test --package-path "$WORK/app" --filter DiagnosticsTests $XFLAGS 2>&1)
	if printf '%s\n' "$out" | grep -qE 'Test run with [0-9]+ tests? in [0-9]+ suites? passed'; then
		echo "SURVIVED: $1"
	elif printf '%s\n' "$out" | grep -q 'recorded an issue'; then
		caught=$((caught + 1))
		echo "caught:   $1"
	else
		echo "NO RESULT (build failed?): $1"; printf '%s\n' "$out" | grep -m3 'error:'
	fi
}

# sh_mutant <name> <old text> <new text>
sh_mutant() {
	total=$((total + 1))
	cp "$ROOT/scripts/diagnose.sh" "$SCRIPT"
	replace "$SCRIPT" "$2" "$3" || { echo "MUTANT NOT APPLIED: $1"; return; }
	out=$(sh "$ROOT/scripts/tests/test_diagnose.sh" "$SCRIPT" 2>&1)
	if printf '%s\n' "$out" | grep -q '^result: PASS$'; then
		echo "SURVIVED: $1"
	elif printf '%s\n' "$out" | grep -q '^FAILED'; then
		caught=$((caught + 1))
		echo "caught:   $1"
	else
		echo "NO RESULT: $1"; printf '%s\n' "$out" | tail -3
	fi
}

swift_mutant "Settings closed: the whole Settings compared again (finding 9 as it was)" \
	'return server == other.server && keys.allSatisfy { isOn($0) == other.isOn($0) }' 'return self == other'
swift_mutant "Settings closed: the server ignored" \
	'return server == other.server && keys.allSatisfy' 'return keys.allSatisfy'
swift_mutant "Settings closed: only this side's players" \
	'let keys = Set(players.keys).union(other.players.keys)' 'let keys = Set(players.keys)'
swift_mutant "device line: the macOS output moving is a line again (2026-12-12 (3) finding 1 as it was)" \
	'if let logged, logged.map(\.name) == devices.map(\.name) { return nil }' 'if let logged, logList(logged) == logList(devices) { return nil }'
swift_mutant "device line: only the count compared" \
	'if let logged, logged.map(\.name) == devices.map(\.name) { return nil }' 'if let logged, logged.count == devices.count { return nil }'
swift_mutant "device line: none at the start" \
	'if let logged, logged.map(\.name) == devices.map(\.name) { return nil }' 'if logged?.map(\.name) ?? devices.map(\.name) == devices.map(\.name) { return nil }'

sh_mutant "status.json: \"running\" again (finding 3 as it was)" \
	'${count:-0} switched on' '${count:-0} running'
sh_mutant "status.json: no engineRunning" \
	', engine running $(json players.$i.engineRunning "$STATUS")' ''
sh_mutant "status.json: no device name said as such" \
	'on ${device:-no device},' 'on $device,'
sh_mutant "LMS: no fallback to Settings (finding 7 as it was)" \
	'typed=$(json server "$SETTINGS")' 'typed=""'
sh_mutant "LMS: the player port kept" \
	'HOST=${typed%%:*}' 'HOST=$typed'
sh_mutant "LMS: the label blames the player again (2026-12-12 (2) finding 3 as it was)" \
	'LMS_FROM=" (from settings.json)"' 'LMS_FROM=" (the address in Settings; the player has not found it)"'
sh_mutant "LMS: no fallback when status.json is missing" \
	'else
	STATUS_FACTS="missing (the player has never run)"
	HOST=""' 'else
	STATUS_FACTS="missing (the player has never run)"
	HOST=""; SETTINGS=/nonexistent'
sh_mutant "status.json: connected without LMS" \
	', LMS connected $(json' ', connected $(json'
sh_mutant "LMS: the address in Settings asked even when the player found one" \
	'if [ -z "$HOST" ]; then
	typed=' 'if true; then
	typed='
sh_mutant "LMS: an HTTP answer said as no answer" \
	'elif [ -n "$code" ] && [ "$code" != 000 ]; then' 'elif false; then'
sh_mutant "Logs folder: the test write's error printed (2026-12-12 (3) finding 2 as it was)" \
	'if ! { : > "$REPORT"; } 2>/dev/null; then' 'if ! : > "$REPORT" 2>/dev/null; then'
sh_mutant "system log: only lines naming LyrionPlay (finding 5 as it was)" \
	'process IN {"LyrionPlay", "lyrionplay-agent", "squeezelite"} OR ' ''

cp "$WORK/orig/Diagnostics.swift" "$FILE"
echo "mutants: $caught of $total caught"
[ "$caught" -eq "$total" ]
