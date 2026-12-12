#!/bin/sh
# (c) 2026 CrystalGipsy, for LyrionPlay. GNU General Public License v3 or later, as the engine it tests.
#
# Planted bugs for A PAUSE LEAVES THE DEVICE ALONE (output_coreaudio.c: take_level, set_volume, ca_lms_strm,
# _device_level, _soft_for_lms, adopt_device_level, _ca_open; slimproto.c's process_strm): each mutant
# is put into a COPY of the source in a new temporary folder (removed at the end; the working tree is
# never touched), its suite is built against it with the Makefile's own compile line and run, and the
# mutant must make a test FAIL. Output mutants: every output test but the long play matrix (`-matrix`:
# the pause tests, their matrix and all the volume tests from before). Slimproto mutants: the engine
# name suite. An unchanged copy of each must PASS first.
# Prints one line per mutant and the tests that caught it; exits 0 only if every mutant was caught.
#   sh scripts/tests/mutants_pause_volume.sh [part of a mutant's name: those alone]
set -u
ONLY=${1:-}
ROOT=$(cd "$(dirname "$0")/../.." && pwd -P)
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
cd "$ROOT/engine" || exit 1

# the Makefile's compile line for a suite, with the source replaced: line <suite> <define>
line() {
	make -n -B -f Makefile.coreaudio "$1" | tr '\n\t' '  ' | sed 's/\\//g' | sed "s|-o $1 |$2 -I. -Itests -o $WORK/suite |"
}
OUTPUT=$(line tests/test_output_coreaudio "-DOCA_SOURCE='\"$WORK/oca.c\"'")
NAME=$(line tests/test_slimproto_name "-DNAME_SOURCE='\"$WORK/slimproto.c\"'")
case "$OUTPUT$NAME" in
	*"-o $WORK/suite "*"-o $WORK/suite "*) ;;
	*) echo "the Makefile's compile lines were not understood: $OUTPUT $NAME"; exit 1 ;;
esac

# run <name>: build and run the suite $WHICH; sets $out, returns 0 if every test passed, 1 on a failure,
# 2 if it did not build
WHICH=output
run() {
	build=$OUTPUT; [ "$WHICH" = name ] && build=$NAME
	if ! sh -c "$build" > "$WORK/build.log" 2>&1; then
		echo "NO RESULT (build failed): $1"; grep -m3 'error:' "$WORK/build.log"; return 2
	fi
	if [ "$WHICH" = name ]; then out=$("$WORK/suite" 2>&1) && return 0
	else out=$("$WORK/suite" -matrix 2>&1) && return 0
	fi
	return 1
}

caught=0 total=0
# mutant <name> <old text> <new text>: one exact replacement in the suite's source, which must apply once
mutant() {
	case "$1" in *"$ONLY"*) ;; *) return ;; esac
	total=$((total + 1))
	src=oca.c; from=output_coreaudio.c
	[ "$WHICH" = name ] && { src=slimproto.c; from=slimproto.c; }
	cp "$from" "$WORK/$src"
	if ! python3 -I -c 'import sys; p, a, b = sys.argv[1:]; s = open(p, encoding="utf-8").read(); assert s.count(a) == 1, "anchor"; open(p, "w", encoding="utf-8").write(s.replace(a, b))' "$WORK/$src" "$2" "$3"; then
		echo "MUTANT NOT APPLIED: $1"; return
	fi
	run "$1"
	case $? in
		0) echo "SURVIVED: $1" ;;
		1) caught=$((caught + 1)); echo "caught:   $1"; printf '%s\n' "$out" | grep -E '^FAILED|^✘' | sort -u | sed 's/^/            /' ;;
	esac
}
control() {
	WHICH=$1
	src=oca.c; from=output_coreaudio.c
	[ "$WHICH" = name ] && { src=slimproto.c; from=slimproto.c; }
	cp "$from" "$WORK/$src"
	run "control"
	case $? in
		0) ;;
		*) echo "control: the unchanged $from does not pass"; printf '%s\n' "$out" | grep -E '^FAILED|^✘'; exit 1 ;;
	esac
}

control output
# --- the put-back at a pause or a stop
mutant "a pause or a stop puts nothing back (the device left muted)" \
	'	if (on && !ca.lms_idle && clock_gettime_nsec_np' '	if (false && on && !ca.lms_idle && clock_gettime_nsec_np'
mutant "a stop while paused puts the old level back over a volume set in the pause" \
	'	if (on && !ca.lms_idle && clock_gettime_nsec_np' '	if (on && clock_gettime_nsec_np'
mutant "a stop long after a fade or a level change puts the old level back" \
	'clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - ca.level_at < LMS_STEADY_NS &&' 'ca.level_at &&'
mutant "the level put back is not put on the device" \
	'	if (dev == kAudioObjectUnknown) dev = find_device(output.device);
	if (dev != kAudioObjectUnknown) apply_latest(dev);
}

static void take_level' '	(void)dev;
}

static void take_level'
mutant "the level put back is heard in the pause (the samples at full scale)" \
	'		_device_level(ca.top_left, ca.top_right);
		_soft_for_lms();' '		_device_level(ca.top_left, ca.top_right);'
mutant "the level put back is the last step of LMS's fade" \
	'		if (now - ca.level_at >= LMS_STEADY_NS) {' '		if (true) {'
mutant "a volume set just before a pause taken for the fade's first step" \
	'		if (same && now - ca.change_at < LMS_TWICE_NS) {' '		if (false) {'
mutant "a volume set just before a pause taken for the fade's first step by a device slow to take it" \
	'	if (ca.change_at >= ca.lms_at) ca.change_at = now;' '	'
mutant "a synced player's short pause taken for LMS's" \
	'	if (cmd == '"'p'"' && interval) return;' '	if (false) return;'
# --- while paused or stopped
mutant "LMS's 0 in a pause mutes the device" \
	'(ca.lms_idle && !g && (d || !ca.volume_known))' 'false'
mutant "a start in a pause mutes the device (its level not taken)" \
	'(ca.lms_idle && !g && (d || !ca.volume_known))' '(ca.lms_idle && !g && d)'
mutant "the steps of a fade after a stop go on the device" \
	'		if (ca.lms_fading_in || ca.fade_tail || ' '		if (ca.lms_fading_in || '
mutant "the steps of a fade after a stop end only with the next play" \
	'	if (twice || now - ca.lms_at >= LMS_STEADY_NS || louder(left, right) > was + LMS_CURVE_DIP(was)) ca.fade_tail = false;' \
	'	(void)was;'
mutant "an engine started in a pause plays loud (the samples at full scale)" \
	'		ca.level_unsure = unsure;
		_soft_for_lms();' '		ca.level_unsure = unsure;'
mutant "a resume after an engine start in a pause stays in the samples at another level" \
	'!ca.level_unsure && ca.fade_prev' 'ca.fade_prev'
# --- a resume
mutant "a resume's fade goes on the device" \
	'		ca.lms_fading_in = cmd == '"'u'"' && on' '		ca.lms_fading_in = false && cmd == '"'u'"' && on'
mutant "a resume after the idle release starts loud" \
	'			output.gainL = ca.soft_left;
			output.gainR = ca.soft_right;
			apply' '			output.gainL = output.gainR = FIXED_ONE;
			apply'
mutant "a volume moved in a resume's fade stays in the samples" \
	'		if (ca.lms_fading_in && (g >= d || twice || !g || g + LMS_CURVE_DIP(ca.fade_prev) < ca.fade_prev)) ca.lms_fading_in = false;' \
	'		if (ca.lms_fading_in && (g >= d || !g)) ca.lms_fading_in = false;'
mutant "a lower level in a resume's fade, sent once, stays in the samples" \
	'|| g + LMS_CURVE_DIP(ca.fade_prev) < ca.fade_prev)) ca.lms_fading_in' ')) ca.lms_fading_in'
mutant "LMS at 0 at a resume does not mute the device" \
	'twice || !g || g + LMS_CURVE_DIP' 'twice || g + LMS_CURVE_DIP'
mutant "LMS's dip at -30 dB taken for a volume moved" \
	'#define LMS_CURVE_DIP(g) ((g) / 50)' '#define LMS_CURVE_DIP(g) 0'
mutant "LMS's level a little over the device's is put on it" \
	'		if (ca.lms_fading_in && g > d && g - d <= LMS_CURVE_DIP(d)) {' '		if (false) {'
mutant "a volume moved in a resume's fade is heard at the device's old level" \
	'		if (!raise) output.gainL = output.gainR = FIXED_ONE;' '		output.gainL = output.gainR = FIXED_ONE;'
mutant "the samples stay turned down after a volume moved in a resume's fade" \
	'	apply_latest(dev);
	if (raise) samples_full();' '	apply_latest(dev);'
mutant "the Mac's mute in a pause, then a resume, stays muted" \
	'		unmute = ca.kept_off && atomic_load(&vrec.muted) == 1;' '		unmute = false;'
mutant "the samples never carry LMS's level" \
	'	ca.soft_left = ca.soft_right = !d || g >= d ? FIXED_ONE' '	ca.soft_left = ca.soft_right = true ? FIXED_ONE'

control name
# --- LMS's commands reach it (slimproto.c)
mutant "LMS's stop does not reach the output" "	buf_flush(streambuf);
#if COREAUDIO
		ca_lms_strm('q', 0);" "	buf_flush(streambuf);
#if COREAUDIO
		(void)0;"
mutant "LMS's pause does not reach the output" "			ca_lms_strm('p', interval);" "			(void)interval;"
mutant "a synced player's pause is told as LMS's" "			ca_lms_strm('p', interval);" "			ca_lms_strm('p', 0);"
mutant "LMS's resume does not reach the output" "			ca_lms_strm('u', 0);" "			(void)0;"
mutant "LMS's stream does not reach the output" "			ca_lms_strm('s', 0);" "			(void)0;"

echo
echo "$caught of $total caught"
[ "$caught" -eq "$total" ]
