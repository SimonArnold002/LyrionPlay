#!/bin/sh
# LyrionPlay diagnostics: what is needed to see why the player does not switch on or start, in one
# text file to send. It changes nothing on this Mac. Besides the report it writes one empty test file
# in ~/Library/LaunchAgents, renamed once and removed at once: the app saves its launch agent there
# (a new file, then a rename over the old one), so doing the same is the only true test.
#
#   sh diagnose.sh
#
# The menu's Diagnostics runs this same script as the app. A Mac can let Terminal write there and
# still refuse LyrionPlay (security software, a managed Mac), so the report says which one ran it.
#
# The report is ~/Library/Logs/LyrionPlay/LyrionPlay-diagnostics-<time>.txt; the last line this script
# prints is its path. It holds this Mac's user name, model and macOS version, LyrionPlay's settings,
# status and logs, the audio devices' names, the LMS server's address and its players, the names of
# the other launch agents in ~/Library/LaunchAgents and any security or management software.
#
# It never asks for a password: nothing in it needs administrator rights. `sfltool dumpbtm` (the Login
# Items record) asks for them, measured 2026-12-09, so it is not used: the system log section carries
# backgroundtaskmanagementd's lines about LyrionPlay instead.
#
# For testing: LYRIONPLAY_APP (the installed app to report on), LYRIONPLAY_DIAG_BY (who ran it: the
# menu passes "menu") and LYRIONPLAY_NO_OPEN=1 (do not show the report in Finder).
set -u

NAME=LyrionPlay
LABEL=com.crystalgipsy.lyrionplay.agent
CERT="LyrionPlay Signing"
DOMAIN="gui/$(id -u)"
ME=$(id -un)
LA="$HOME/Library/LaunchAgents"
PLIST="$LA/$LABEL.plist"
SUPPORT="$HOME/Library/Application Support/$NAME"
LOGS="$HOME/Library/Logs/$NAME"
STAMP=$(date -u +%Y%m%dT%H%M%SZ)

# the app this copy is in (the menu's Diagnostics runs the one in Contents/Resources), else the installed one
HERE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
if [ -n "${LYRIONPLAY_APP:-}" ]; then
	APP=$LYRIONPLAY_APP
elif case "$HERE" in *.app/Contents/Resources) true ;; *) false ;; esac; then
	APP=${HERE%/Contents/Resources}
elif [ -d "/Applications/$NAME.app" ]; then
	APP="/Applications/$NAME.app"
else
	APP="$HOME/Applications/$NAME.app"
fi

if [ "${LYRIONPLAY_DIAG_BY:-}" = menu ]; then
	BY="the LyrionPlay menu (as the app)"
else
	BY="$(ps -o comm= -p "$PPID" 2>/dev/null | sed 's|.*/||') in ${TERM_PROGRAM:-a terminal}"
fi

mkdir -p "$LOGS" 2>/dev/null
REPORT="$LOGS/$NAME-diagnostics-$STAMP.txt"
# grouped: a redirection that fails reports before a 2> on the same command applies
if ! { : > "$REPORT"; } 2>/dev/null; then
	REPORT="${TMPDIR:-/tmp}/$NAME-diagnostics-$STAMP.txt"
	: > "$REPORT" || { echo "cannot write the report" >&2; exit 1; }
fi
[ "${LYRIONPLAY_DIAG_BY:-}" = menu ] || echo "LyrionPlay diagnostics: this takes about 30 seconds"

out() { printf '%s\n' "$*" >> "$REPORT"; }
section() { printf '\n==== %s\n' "$*" >> "$REPORT"; }
# a command and everything it prints, with its exit status when it is not 0
run() {
	printf '$ %s\n' "$*" >> "$REPORT"
	"$@" >> "$REPORT" 2>&1
	status=$?
	[ $status -eq 0 ] || out "(exit $status)"
	return 0
}
# a file's last lines, or that it is missing
tail_of() {
	if [ -f "$2" ]; then
		printf -- '--- %s (last %s lines, modified %s)\n' "$2" "$1" "$(stat -f '%Sm' -t '%Y-%m-%d %H:%M:%S' "$2")" >> "$REPORT"
		tail -n "$1" "$2" >> "$REPORT" 2>&1
	else
		out "--- $2: missing"
	fi
}
json() { plutil -extract "$1" raw -o - "$2" 2>/dev/null; }
# owner, permissions, flags (uchg = locked) and ACL entries of a file or folder
describe() {
	[ -e "$1" ] || { echo "missing"; return; }
	owner=$(stat -f '%Su' "$1")
	line="owner $owner"
	[ "$owner" = "$ME" ] || line="$line (NOT you, $ME)"
	line="$line, $(stat -f '%Sp' "$1"), flags $(stat -f '%Sf' "$1")"
	acl=$(ls -led "$1" 2>/dev/null | sed -n '2,$p' | sed 's/^ *//' | tr '\n' ';' | sed 's/;$//')
	echo "$line, ACL ${acl:-none}"
}

# The write test. The name starts with a dot and has no .plist: launchd and Login Items ignore it.
write_test() {
	if [ ! -d "$LA" ]; then
		if [ -e "$LA" ]; then echo "NOT A FOLDER"; return; fi
		if [ -w "$HOME/Library" ]; then echo "missing (the app creates it; ~/Library is writable)"; else echo "missing, and ~/Library is NOT writable"; fi
		return
	fi
	probe="$LA/.lyrionplay-diagnose-$$"
	if err=$(touch "$probe" 2>&1) && err=$(mv "$probe" "$probe.renamed" 2>&1); then
		rm -f "$probe.renamed"
		echo "writable"
	else
		rm -f "$probe" "$probe.renamed" 2>/dev/null
		echo "NOT WRITABLE: $err"
	fi
}

# --- gathered first, summed up at the top of the report
WRITE=$(write_test)
LA_FACTS=$(describe "$LA")
if [ -f "$PLIST" ]; then
	PROGRAM=$(plutil -extract Program raw -o - "$PLIST" 2>/dev/null)
	if [ -z "$PROGRAM" ]; then
		PLIST_FACTS="present but unreadable ($(describe "$PLIST"))"
	elif [ -x "$PROGRAM" ]; then
		PLIST_FACTS="present, runs $PROGRAM"
	else
		PLIST_FACTS="present, runs $PROGRAM, which is MISSING"
	fi
else
	PLIST_FACTS="missing (the player is switched off, or could not be switched on)"
fi
AGENT=$(launchctl print "$DOMAIN/$LABEL" 2>&1)
if [ $? -eq 0 ]; then
	# the job's own lines are indented by one tab; deeper ones belong to its parts
	tab=$(printf '\t')
	AGENT_FACTS=$(printf '%s\n' "$AGENT" | sed -E -n "s/^${tab}(state|pid|runs|last exit code|last exit reason) = /\\1 /p" | tr '\n' ',' | sed 's/,$//;s/,/, /g')
	AGENT_FACTS="loaded: ${AGENT_FACTS:-no state}"
else
	AGENT_FACTS="not loaded"
fi
DISABLED=$(launchctl print-disabled "$DOMAIN" 2>/dev/null | grep -F "\"$LABEL\"" | sed 's/.*=> *//')
if [ -d "$APP" ]; then
	VERSION=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist" 2>/dev/null)
	SIGNER=$(codesign -dv --verbose=2 "$APP" 2>&1 | sed -n 's/^Authority=//p' | head -1)
	if codesign --verify --deep --strict "$APP" > /dev/null 2>&1; then VERIFY="valid"; else VERIFY="INVALID"; fi
	if xattr -p com.apple.quarantine "$APP" > /dev/null 2>&1; then QUARANTINE="QUARANTINED"; else QUARANTINE="not quarantined"; fi
	APP_FACTS="$APP, version ${VERSION:-unknown}, signed by ${SIGNER:-nobody} ($VERIFY), $QUARANTINE"
else
	APP_FACTS="NOT FOUND in /Applications or ~/Applications"
fi
# the user's own certificate signs only a copy without a Developer ID signature (install.sh keeps that one)
case "${SIGNER:-}" in
"Developer ID Application: "*) CERT_FACTS="not used: the app has a Developer ID signature" ;;
*) if security find-identity -p codesigning 2>/dev/null | grep -qF "\"$CERT\""; then CERT_FACTS="in the keychain"; else CERT_FACTS="NOT in the keychain"; fi ;;
esac
if id -Gn | tr ' ' '\n' | grep -qx admin; then ACCOUNT="administrator"; else ACCOUNT="standard (not an administrator)"; fi
MDM=$(profiles status -type enrollment 2>&1 | tr '\n' ';' | sed 's/;$//;s/;/, /g')
EXTENSIONS=$(systemextensionsctl list 2>&1 | grep -c '\[activated enabled\]')

SETTINGS="$SUPPORT/settings.json"
if [ ! -f "$SETTINGS" ]; then
	SETTINGS_FACTS="missing"
elif plutil -p "$SETTINGS" > /dev/null 2>&1; then # -lint takes no JSON; -p parses it
	SETTINGS_FACTS="parses, modified $(stat -f '%Sm' -t '%Y-%m-%d %H:%M:%S' "$SETTINGS")"
else
	SETTINGS_FACTS="does NOT parse, modified $(stat -f '%Sm' -t '%Y-%m-%d %H:%M:%S' "$SETTINGS")"
fi

STATUS="$SUPPORT/status.json"
if [ -f "$STATUS" ]; then
	updated=$(json updated "$STATUS")
	count=$(json players "$STATUS")
	players=""
	i=0
	# every player switched on, its engine running or not (a device not connected, an identity problem)
	while [ "$i" -lt "${count:-0}" ]; do
		device=$(json players.$i.deviceName "$STATUS")
		mode=$(json players.$i.mode "$STATUS")
		why=$(json players.$i.problem "$STATUS")
		players="$players${players:+; }$(json players.$i.name "$STATUS") on ${device:-no device}, engine running $(json players.$i.engineRunning "$STATUS"), LMS connected $(json players.$i.connected "$STATUS")${mode:+, $mode}${why:+, problem: $why}"
		i=$((i + 1))
	done
	problem=$(json problem "$STATUS")
	STATUS_FACTS="updated ${updated:-never}; ${count:-0} switched on${players:+: $players}${problem:+; problem: $problem}"
	HOST=$(json serverHost "$STATUS")
	PORT=$(json serverWebPort "$STATUS")
else
	STATUS_FACTS="missing (the player has never run)"
	HOST=""
	PORT=""
fi
# status.json names no server (the agent has not run, not checked yet, or its check failed: agent.log's
# "LMS:" line says which): the address typed in Settings, taken as the agent takes it (refreshLMS: the
# part before the first ":", the player port) and asked on 9000, the agent's port when its search gets no reply
LMS_FROM=""
if [ -z "$HOST" ]; then
	typed=$(json server "$SETTINGS")
	HOST=${typed%%:*}
	[ -n "$HOST" ] && LMS_FROM=" (from settings.json)"
fi
LMS_JSON=$(mktemp "${TMPDIR:-/tmp}/lyrionplay-lms.XXXXXX")
if [ -n "$HOST" ]; then
	# the HTTP status: 000 when nothing answered
	code=$(curl -s -m 4 -w '%{http_code}' -H 'Content-Type: application/json' \
		-d '{"id":1,"method":"slim.request","params":["",["serverstatus","0","100"]]}' \
		-o "$LMS_JSON" "http://$HOST:${PORT:-9000}/jsonrpc.js" 2>/dev/null)
	if [ -n "$(json result.version "$LMS_JSON")" ]; then
		count=$(json result.players_loop "$LMS_JSON")
		players=""
		i=0
		while [ "$i" -lt "${count:-0}" ]; do
			players="$players${players:+; }$(json result.players_loop.$i.name "$LMS_JSON") ($(json result.players_loop.$i.playerid "$LMS_JSON"), connected $(json result.players_loop.$i.connected "$LMS_JSON"))"
			i=$((i + 1))
		done
		LMS_FACTS="$HOST:${PORT:-9000}$LMS_FROM answered, LMS $(json result.version "$LMS_JSON"), ${count:-0} players: $players"
	elif [ -n "$code" ] && [ "$code" != 000 ]; then
		LMS_FACTS="$HOST:${PORT:-9000}$LMS_FROM answered HTTP $code, NOT LMS's status"
		[ "$code" = 401 ] && LMS_FACTS="$LMS_FACTS (401: LMS asks for a password)"
	else
		LMS_FACTS="$HOST:${PORT:-9000}$LMS_FROM did NOT answer"
	fi
else
	LMS_FACTS="no server known yet"
fi

# --- the report
out "LyrionPlay diagnostics, $STAMP"
out "run by:           $BY"
out "Mac:              $(sysctl -n hw.model 2>/dev/null), $(sysctl -n machdep.cpu.brand_string 2>/dev/null), macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
out "account:          $ME, $ACCOUNT"
out ""
out "SUMMARY"
out "LaunchAgents:     $WRITE"
out "  folder:         $LA_FACTS"
out "launch agent:     $PLIST_FACTS"
out "launchd:          $AGENT_FACTS${DISABLED:+; launchctl says $DISABLED}"
out "app:              $APP_FACTS"
out "certificate:      \"$CERT\" $CERT_FACTS"
out "settings.json:    $SETTINGS_FACTS"
out "status.json:      $STATUS_FACTS"
out "LMS:              $LMS_FACTS"
out "management:       $MDM"
out "system extensions: $EXTENSIONS active"

section "folders"
for path in "$HOME" "$HOME/Library" "$LA" "$PLIST" "$SUPPORT" "$LOGS"; do
	out "$path: $(describe "$path")"
done
run ls -laeO@ "$LA"
run ls -laeO@R "$SUPPORT"

section "launch agent"
[ -f "$PLIST" ] && run plutil -p "$PLIST"
out "$AGENT"
out "launchctl print-disabled: ${DISABLED:-not listed}"

section "app"
run ls -lde@ "/Applications/$NAME.app" "$HOME/Applications/$NAME.app"
[ -d "$APP" ] && run codesign -dv --verbose=2 "$APP"
[ -d "$APP" ] && run codesign --verify --deep --strict --verbose=2 "$APP"
[ -d "$APP" ] && run xattr -l "$APP"
out "running:"
ps -axo pid=,user=,etime=,command= 2>/dev/null | grep -E 'LyrionPlay|lyrionplay-agent|squeezelite' | grep -v -E 'grep|diagnose\.sh' >> "$REPORT"

section "settings.json"
if [ -f "$SETTINGS" ]; then cat "$SETTINGS" >> "$REPORT"; else out "missing"; fi

section "status.json"
if [ -f "$STATUS" ]; then cat "$STATUS" >> "$REPORT"; else out "missing"; fi

section "LMS serverstatus"
if [ -s "$LMS_JSON" ]; then plutil -p "$LMS_JSON" >> "$REPORT" 2>&1 || cat "$LMS_JSON" >> "$REPORT"; else out "no answer"; fi
rm -f "$LMS_JSON"

section "audio devices"
run system_profiler SPAudioDataType

section "security and management"
run systemextensionsctl list
run profiles status -type enrollment

section "logs"
tail_of 200 "$LOGS/menu.log"
tail_of 400 "$LOGS/agent.log"
for log in "$LOGS"/engine-*.log; do
	[ -f "$log" ] && tail_of 80 "$log"
done

section "crash reports (newest 10)"
ls -t "$HOME/Library/Logs/DiagnosticReports" 2>/dev/null | grep -i -E 'lyrionplay|squeezelite' | head -10 | while read -r crash; do
	file="$HOME/Library/Logs/DiagnosticReports/$crash"
	out "--- $crash ($(stat -f '%Sm' -t '%Y-%m-%d %H:%M:%S' "$file"))"
	grep -E '"(exception|termination|type|signal|codes|indicator|namespace|reasons)"' "$file" 2>/dev/null | head -12 >> "$REPORT"
done

# LyrionPlay's own processes, and other processes' lines naming it (the menu's errors seldom name it)
section "system log, last hour (LyrionPlay's processes and lines naming it: errors, refusals, privacy checks, background items; not the kernel's allowed reads)"
log show --last 1h --style compact --predicate '(process IN {"LyrionPlay", "lyrionplay-agent", "squeezelite"} OR eventMessage CONTAINS[c] "lyrionplay") AND NOT (process == "kernel" AND eventMessage CONTAINS " allow ") AND (messageType == 16 OR messageType == 17 OR process == "kernel" OR process == "sandboxd" OR process == "tccd" OR process == "backgroundtaskmanagementd")' 2>&1 | tail -n 200 >> "$REPORT"

if [ "${LYRIONPLAY_DIAG_BY:-}" != menu ] && [ "${LYRIONPLAY_NO_OPEN:-0}" != 1 ]; then
	open -R "$REPORT" 2>/dev/null
fi
echo "$REPORT"
