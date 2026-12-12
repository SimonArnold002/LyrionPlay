#!/bin/sh
# Regression tests for scripts/diagnose.sh, run in a sandbox: HOME, TMPDIR and the app are in a temp
# directory, and every tool that could reach the real player, keychain, system log, LMS or Finder
# (launchctl, sfltool, sudo, log, system_profiler, systemextensionsctl, profiles, curl, codesign, security,
# open, ps) is a shim that records what it was asked. Nothing on this Mac is read or changed beyond
# the sandbox; the script refuses to run if a shim would be bypassed.
#
#   sh scripts/tests/test_diagnose.sh [diagnose.sh]   (default: the repo's)
#
# Prints one line per test and a summary line; exits 0 only if every test passed.
set -u

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DIAGNOSE="${1:-$ROOT/scripts/diagnose.sh}"
LABEL=com.crystalgipsy.lyrionplay.agent
TOOLS="launchctl sfltool sudo log system_profiler systemextensionsctl profiles curl codesign security open ps"
passed=0
failed=0

ok() { passed=$((passed + 1)); echo "ok     $1"; }
bad() { failed=$((failed + 1)); echo "FAILED $1"; shift; for line in "$@"; do echo "    $line"; done; }

# a home with LyrionPlay's folders, a launch agent whose program is missing, settings, a status that
# names an LMS server, and an installed app (version 9.9.9)
sandbox() {
	T=$(mktemp -d)
	H="$T/home"
	LA="$H/Library/LaunchAgents"
	SUPPORT="$H/Library/Application Support/LyrionPlay"
	mkdir -p "$LA" "$SUPPORT" "$H/Library/Logs/LyrionPlay" "$T/bin" "$T/tmp" "$T/app/LyrionPlay.app/Contents/MacOS"
	cat > "$LA/$LABEL.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>Label</key><string>$LABEL</string><key>Program</key><string>$T/gone/lyrionplay-agent</string></dict></plist>
EOF
	cat > "$T/app/LyrionPlay.app/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleShortVersionString</key><string>9.9.9</string></dict></plist>
EOF
	printf '{"version":2,"server":"lms.test","players":{"follow":{"enabled":true}}}' > "$SUPPORT/settings.json"
	printf '{"updated":"2026-12-09T10:00:00Z","serverHost":"lms.test","serverWebPort":9000,"players":[{"name":"testMac","deviceName":"Speakers","engineRunning":true,"connected":true,"mode":"stop"}]}' > "$SUPPORT/status.json"
	printf '2026-12-09T10:00:00Z [1] agent started\n' > "$H/Library/Logs/LyrionPlay/agent.log"
	printf '{"id":1,"result":{"version":"9.2.0","players_loop":[{"name":"testMac","playerid":"aa:bb:cc:dd:ee:ff","connected":1}]}}' > "$T/lms-reply"
	# the job is loaded: its own lines are indented by one tab, a part's by two
	shim launchctl 'echo "launchctl $*" >> "$T/calls"
case "$1" in
print) [ -e "$T/loaded" ] || { echo "Could not find service"; exit 113; }
	printf "%s = {\n\tstate = running\n\tpid = 4242\n\truns = 3\n\tlast exit code = (never exited)\n\tendpoints = {\n\t\tstate = active\n\t}\n}\n" "$2" ;;
print-disabled) printf "disabled services = {\n\t\"%s\" => enabled\n}\n" "'"$LABEL"'" ;;
esac'
	: > "$T/loaded"
	# tools that need administrator rights (sfltool dumpbtm asked for them, measured 2026-12-09): only recorded
	shim sfltool 'echo "sfltool $*" >> "$T/calls"'
	shim sudo 'echo "sudo $*" >> "$T/calls"'
	shim log 'echo "log $*" >> "$T/calls"; echo "a log line"'
	shim system_profiler 'echo "system_profiler $*" >> "$T/calls"; echo "Audio:"'
	shim systemextensionsctl 'echo "0 extension(s)"'
	shim profiles 'echo "Enrolled via DEP: No"; echo "MDM enrollment: No"'
	# as curl does (captured 2026-12-12): no answer is exit 7, no file, and -w prints 000; an answer is
	# exit 0 with its body in the file, whatever its HTTP status (a 401 included), and -w prints the status
	shim curl 'echo "curl $*" >> "$T/calls"
out=""; w=""; while [ $# -gt 0 ]; do case "$1" in -o) out=$2; shift ;; -w) w=1; shift ;; esac; shift; done
[ -f "$T/lms-reply" ] || { [ -n "$w" ] && printf 000; exit 7; }
cat "$T/lms-reply" > "$out"
[ -n "$w" ] && cat "$T/lms-code" 2>/dev/null || { [ -n "$w" ] && printf 200; }
exit 0'
	shim codesign 'case "$1" in -dv) echo "Authority=LyrionPlay Signing" >&2 ;; esac'
	shim security 'echo "  1) 0123456789ABCDEF0123456789ABCDEF01234567 \"LyrionPlay Signing\""'
	shim open 'echo "open $*" >> "$T/calls"'
	shim ps 'echo "zsh"'
	: > "$T/calls"
}

shim() {
	printf '#!/bin/sh\nT="%s"\n%s\n' "$T" "$2" > "$T/bin/$1"
	chmod +x "$T/bin/$1"
}

# every file (mode, flags, size, time) and folder (mode, flags) in the home; the reports are left out,
# and a folder's size and time, which a report or the write test's probe change
listing() {
	find "$H" -print 2>/dev/null | grep -v 'LyrionPlay-diagnostics-' | sort | while IFS= read -r path; do
		if [ -d "$path" ]; then
			printf '%s %s\n' "$(stat -f '%Sp %Sf' "$path")" "$path"
		else
			printf '%s %s\n' "$(stat -f '%Sp %Sf %z %m' "$path")" "$path"
		fi
	done
}

run_diagnose() {
	for tool in $TOOLS; do
		[ "$(PATH="$T/bin:$PATH" command -v $tool)" = "$T/bin/$tool" ] || { echo "a shim for $tool would be bypassed: refusing" >&2; exit 2; }
	done
	listing > "$T/before"
	HOME="$H" TMPDIR="$T/tmp" PATH="$T/bin:$PATH" LYRIONPLAY_APP="$T/app/LyrionPlay.app" LYRIONPLAY_NO_OPEN="${NO_OPEN:-1}" \
		LYRIONPLAY_DIAG_BY="${BY:-}" sh "$DIAGNOSE" > "$T/out" 2>&1
	status=$?
	listing > "$T/after"
	REPORT=$(tail -1 "$T/out")
	return $status
}

# the summary line that starts with $1
line() { grep "^$1" "$REPORT" 2>/dev/null | head -1; }
unchanged() { cmp -s "$T/before" "$T/after"; }
no_probe() { ! ls -a "$LA" 2>/dev/null | grep -q 'lyrionplay-diagnose'; }
# only reads were asked of launchd, and LMS only for its status
reads_only() {
	! grep -v -E '^launchctl (print|print-disabled) |^log show |^system_profiler SPAudioDataType$|^curl .*serverstatus' "$T/calls" | grep -q .
}
cleanup() {
	chflags -R nouchg "$T" 2>/dev/null
	chmod -R u+w "$T" 2>/dev/null
	rm -rf "$T"
}

# a writable folder: found writable, and nothing in the home changes but the report
sandbox
run_diagnose; status=$?
if [ $status -eq 0 ] && [ "$(line 'LaunchAgents:')" = "LaunchAgents:     writable" ] && no_probe && unchanged && reads_only &&
	[ "$REPORT" = "$(cd "$H/Library/Logs/LyrionPlay" && pwd)/$(basename "$REPORT")" ] && [ -s "$REPORT" ]; then
	ok "writable folder: reported, nothing left or changed, report path is the last line"
else
	bad "writable folder: reported, nothing left or changed, report path is the last line" "exit $status" "$(line 'LaunchAgents:')" "report: $REPORT" "$(diff "$T/before" "$T/after")" "$(cat "$T/calls")"
fi
cleanup

# the summary: the agent loaded, the app, LMS's players, a launch agent whose program is gone
sandbox
run_diagnose
if line 'launchd:' | grep -qF 'loaded: state running, pid 4242, runs 3, last exit code (never exited); launchctl says enabled' &&
	line 'app:' | grep -qF 'version 9.9.9, signed by LyrionPlay Signing' &&
	line 'LMS:' | grep -qF 'lms.test:9000 answered, LMS 9.2.0, 1 players: testMac (aa:bb:cc:dd:ee:ff, connected 1)' &&
	line 'launch agent:' | grep -qF 'which is MISSING' &&
	line 'settings.json:' | grep -qF 'parses' &&
	line 'status.json:' | grep -qF '1 switched on: testMac on Speakers, engine running true, LMS connected true, stop'; then
	ok "summary: launchd, app, LMS, a missing program, settings, status"
else
	bad "summary: launchd, app, LMS, a missing program, settings, status" "$(sed -n '/^SUMMARY/,/^$/p' "$REPORT")"
fi
cleanup

# a folder without write permission (a root-owned one looks like this to the user): Permission denied
sandbox
chmod 555 "$LA"
run_diagnose; status=$?
if [ $status -eq 0 ] && line 'LaunchAgents:' | grep -qF 'NOT WRITABLE: touch:' && line 'LaunchAgents:' | grep -qF 'Permission denied' &&
	line '  folder:' | grep -qF 'dr-xr-xr-x' && no_probe && unchanged; then
	ok "read-only folder: NOT WRITABLE, Permission denied, unchanged"
else
	bad "read-only folder: NOT WRITABLE, Permission denied, unchanged" "exit $status" "$(line 'LaunchAgents:')" "$(line '  folder:')" "$(diff "$T/before" "$T/after")"
fi
cleanup

# a locked folder (uchg): Operation not permitted, and the flag shown
sandbox
chflags uchg "$LA"
run_diagnose; status=$?
if [ $status -eq 0 ] && line 'LaunchAgents:' | grep -qF 'Operation not permitted' && line '  folder:' | grep -qF 'flags uchg' && no_probe && unchanged; then
	ok "locked folder: NOT WRITABLE, Operation not permitted, flags uchg, unchanged"
else
	bad "locked folder: NOT WRITABLE, Operation not permitted, flags uchg, unchanged" "exit $status" "$(line 'LaunchAgents:')" "$(line '  folder:')"
fi
cleanup

# no LaunchAgents folder: reported missing, and not created
sandbox
rm -rf "$LA"
run_diagnose; status=$?
if [ $status -eq 0 ] && [ "$(line 'LaunchAgents:')" = "LaunchAgents:     missing (the app creates it; ~/Library is writable)" ] && [ ! -e "$LA" ] && unchanged; then
	ok "missing folder: reported, not created"
else
	bad "missing folder: reported, not created" "exit $status" "$(line 'LaunchAgents:')" "$(ls -la "$H/Library")"
fi
cleanup

# not loaded, LMS not answering, settings that do not parse
sandbox
rm -f "$T/loaded" "$T/lms-reply"
printf '{"version":2,' > "$SUPPORT/settings.json"
run_diagnose
if [ "$(line 'launchd:')" = "launchd:          not loaded; launchctl says enabled" ] && line 'LMS:' | grep -qF 'lms.test:9000 did NOT answer' &&
	line 'settings.json:' | grep -qF 'does NOT parse'; then
	ok "not loaded, LMS silent, unparsable settings: each reported"
else
	bad "not loaded, LMS silent, unparsable settings: each reported" "$(line 'launchd:')" "$(line 'LMS:')" "$(line 'settings.json:')"
fi
cleanup

# the Logs folder cannot be written: the report goes to TMPDIR, and its path is still the last line
sandbox
chmod 555 "$H/Library/Logs/LyrionPlay"
run_diagnose; status=$?
# and the failed test write prints nothing of its own (/code-review 2026-12-12 (3), finding 2)
if [ $status -eq 0 ] && case "$REPORT" in "$T/tmp/LyrionPlay-diagnostics-"*.txt) true ;; *) false ;; esac && [ -s "$REPORT" ] \
	&& ! grep -q 'Permission denied' "$T/out"; then
	ok "unwritable Logs folder: report in TMPDIR"
else
	bad "unwritable Logs folder: report in TMPDIR" "exit $status" "report: $REPORT" "$(cat "$T/out")"
fi
cleanup

# run by the menu: says so, prints only the path, opens nothing; from Terminal it shows the report in Finder
sandbox
BY=menu NO_OPEN=0 run_diagnose
unset BY NO_OPEN # sh keeps a function call's prefix assignments
menu_lines=$(wc -l < "$T/out" | tr -d ' ')
menu_by=$(line 'run by:')
menu_open=$(grep -c '^open' "$T/calls")
cleanup
sandbox
NO_OPEN=0 run_diagnose
unset NO_OPEN
if [ "$menu_lines" = 1 ] && [ "$menu_by" = "run by:           the LyrionPlay menu (as the app)" ] && [ "$menu_open" = 0 ] &&
	grep -qF "open -R $REPORT" "$T/calls"; then
	ok "the menu's run: says so, one line out, no Finder; Terminal's run shows the report"
else
	bad "the menu's run: says so, one line out, no Finder; Terminal's run shows the report" "lines $menu_lines" "$menu_by" "menu opens $menu_open" "$(cat "$T/calls")"
fi
cleanup

# the app's own copy (the menu's Diagnostics runs Contents/Resources/diagnose.sh): it reports on that app,
# not on whatever is in /Applications
sandbox
mkdir -p "$T/app/LyrionPlay.app/Contents/Resources"
cp "$DIAGNOSE" "$T/app/LyrionPlay.app/Contents/Resources/diagnose.sh"
HOME="$H" TMPDIR="$T/tmp" PATH="$T/bin:$PATH" LYRIONPLAY_NO_OPEN=1 LYRIONPLAY_DIAG_BY=menu \
	sh "$T/app/LyrionPlay.app/Contents/Resources/diagnose.sh" > "$T/out" 2>&1
REPORT=$(tail -1 "$T/out")
if line 'app:' | grep -qF "app:              $T/app/LyrionPlay.app, version 9.9.9"; then
	ok "the app's own copy reports on that app"
else
	bad "the app's own copy reports on that app" "$(line 'app:')" "$(cat "$T/out")"
fi
cleanup

# it never asks for a password: no tool that needs administrator rights is called, from Terminal or the menu
sandbox
run_diagnose
BY=menu run_diagnose
unset BY
if ! grep -q -E "^(sfltool|sudo) " "$T/calls"; then
	ok "never asks for administrator rights (no sfltool, no sudo)"
else
	bad "never asks for administrator rights (no sfltool, no sudo)" "$(grep -E "^(sfltool|sudo) " "$T/calls")"
fi
cleanup

# a player switched on whose device is not connected (the agent lists it, engine not running, no device
# and no mode, "Not connected"): said as on, NOT running (/code-review 2026-12-09 finding 3)
sandbox
printf '{"updated":"2026-12-09T10:00:00Z","serverHost":"lms.test","serverWebPort":9000,"players":[{"name":"testMac","deviceName":"Speakers","engineRunning":true,"connected":true,"mode":"play"},{"name":"testMac DAC","engineRunning":false,"connected":false,"problem":"Not connected"}]}' > "$SUPPORT/status.json"
run_diagnose
if [ "$(line 'status.json:')" = "status.json:      updated 2026-12-09T10:00:00Z; 2 switched on: testMac on Speakers, engine running true, LMS connected true, play; testMac DAC on no device, engine running false, LMS connected false, problem: Not connected" ]; then
	ok "status: a player on but not connected is said as on, engine not running, with its problem"
else
	bad "status: a player on but not connected is said as on, engine not running, with its problem" "$(line 'status.json:')"
fi
cleanup

# no server in status.json: the address typed in Settings is asked as the agent asks it (the part before
# the first ":", on 9000), labelled only with where it came from; also with no status.json at all (the
# player never ran: nothing said about the player); with none typed, nothing is asked (/code-review
# 2026-12-09 finding 7, 2026-12-12 (2) finding 3)
sandbox
printf '{"updated":"2026-12-09T10:00:00Z","players":[]}' > "$SUPPORT/status.json"
printf '{"version":2,"server":"lms.typed:3483","players":{"follow":{"enabled":true}}}' > "$SUPPORT/settings.json"
run_diagnose
typed_lms=$(line 'LMS:'); typed_calls=$(grep '^curl' "$T/calls")
cleanup
sandbox
rm -f "$SUPPORT/status.json"
printf '{"version":2,"server":"lms.typed:3483","players":{"follow":{"enabled":true}}}' > "$SUPPORT/settings.json"
run_diagnose
nostatus_lms=$(line 'LMS:')
cleanup
sandbox
printf '{"updated":"2026-12-09T10:00:00Z","players":[]}' > "$SUPPORT/status.json"
printf '{"version":2,"server":"","players":{"follow":{"enabled":true}}}' > "$SUPPORT/settings.json"
run_diagnose
if printf '%s\n' "$typed_lms" | grep -qF 'LMS:              lms.typed:9000 (from settings.json) answered, LMS 9.2.0' &&
	[ "$nostatus_lms" = "LMS:              lms.typed:9000 (from settings.json) answered, LMS 9.2.0, 1 players: testMac (aa:bb:cc:dd:ee:ff, connected 1)" ] &&
	printf '%s\n' "$typed_calls" | grep -qF 'http://lms.typed:9000/jsonrpc.js' &&
	[ "$(line 'LMS:')" = "LMS:              no server known yet" ] && ! grep -q '^curl' "$T/calls"; then
	ok "no server found: the address in Settings is asked on the web port; none typed, none asked"
else
	bad "no server found: the address in Settings is asked on the web port; none typed, none asked" "$typed_lms" "$nostatus_lms" "$typed_calls" "$(line 'LMS:')" "$(cat "$T/calls")"
fi
cleanup

# LMS answers, but not with its status: its HTTP status is said (a 401: a password), not "did NOT answer"
sandbox
printf '401 Authorization Required' > "$T/lms-reply"
printf 401 > "$T/lms-code"
run_diagnose
if [ "$(line 'LMS:')" = "LMS:              lms.test:9000 answered HTTP 401, NOT LMS's status (401: LMS asks for a password)" ]; then
	ok "LMS answering 401: its status said"
else
	bad "LMS answering 401: its status said" "$(line 'LMS:')"
fi
cleanup

# the system log: LyrionPlay's own processes' lines too, not only lines naming it (the menu's own errors
# seldom do: 5 dropped in an hour on Simon's Mac, 2026-12-12) (/code-review 2026-12-09 finding 5)
sandbox
run_diagnose
if grep '^log show' "$T/calls" | grep -qF '(process IN {"LyrionPlay", "lyrionplay-agent", "squeezelite"} OR eventMessage CONTAINS[c] "lyrionplay") AND'; then
	ok "system log: LyrionPlay's processes asked for, not only lines naming it"
else
	bad "system log: LyrionPlay's processes asked for, not only lines naming it" "$(grep '^log' "$T/calls")"
fi
cleanup

echo "diagnose.sh: $((passed + failed)) tests, $passed passed, $failed failed"
[ $failed -eq 0 ] && echo "result: PASS" || echo "result: FAIL"
[ $failed -eq 0 ]
