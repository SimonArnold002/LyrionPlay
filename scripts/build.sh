#!/bin/sh
# Builds LyrionPlay.app in the build folder (below): codec libraries (skipped when built) -> engine ->
# Swift agent and menu bar app -> icon -> bundle -> signature, then checks the result.
#   scripts/build.sh            build and check
#   scripts/build.sh --install  then install it with scripts/install.sh, exactly as a user
#                               installs a release
#   scripts/build.sh --release  then notarize it with Apple, and make dist/LyrionPlay-<version>.dmg,
#                               the download: the app and a link to Applications, signed and
#                               notarized itself; dist/LyrionPlay-<version>-codec-sources.zip, the
#                               codec libraries' source, which the GPL asks to go out with the app;
#                               and, for updates (Sparkle), dist/LyrionPlay-<version>-update.zip, the
#                               app alone, and dist/appcast.xml, which names it with its signature.
#                               All four are attached to the release. install.sh and uninstall.sh
#                               are for builds from source; the app carries diagnose.sh.
# Signing (DEVELOPER ID, NOTARIZED, SPARKLE in the repo ledger): with a "Developer ID Application"
# identity in the keychain the build is signed with it, and install.sh keeps that signature; without
# one it is signed ad-hoc (Apple Silicon runs nothing unsigned) and install.sh signs it with the
# user's own certificate. --release needs the Developer ID and a notarytool profile.
# Nothing about the developer is in this repo (DEVELOPER DETAILS STAY LOCAL): the identity is found in
# the keychain, and the notarytool profile's name is read from a file outside the repo,
# ~/.config/lyrionplay/release.conf (LYRIONPLAY_RELEASE_CONF picks another), one line:
#   NOTARY_PROFILE=<the name given to `xcrun notarytool store-credentials`>
# That file may also name the identity, SIGN_IDENTITY=<its SHA-1>, when the keychain holds more
# than one Developer ID Application identity. An update is signed with Sparkle's EdDSA key, which
# Sparkle's generate_keys keeps in the keychain under the account "lyrionplay"; its public half is
# Info.plist's SUPublicEDKey.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
NAME=LyrionPlay
VERSION=$(cat "$ROOT/VERSION") # the one place the version is set; the docs pages read it too
BUILD=$(date +%Y%m%d%H%M) # bumped every build
# What the build makes goes OUTSIDE the repo. In a repo inside iCloud Drive (Desktop & Documents), the
# File Provider stamps com.apple.FinderInfo on every new folder within seconds, and codesign refuses a
# bundle that carries it ("resource fork, Finder information, or similar detritus not allowed": the app
# bundle and the Swift test bundle, measured 2026-11-26). LYRIONPLAY_BUILD_DIR picks another folder;
# scripts/test.sh builds the Swift tests in the same one.
OUT="${LYRIONPLAY_BUILD_DIR:-$HOME/Library/Caches/LyrionPlay-build}"
export LYRIONPLAY_BUILD_DIR="$OUT"
SWIFT_BUILD="$OUT/swift"
APP="$OUT/$NAME.app"
BUNDLE_ID=com.crystalgipsy.lyrionplay
JOBS=$(sysctl -n hw.ncpu)
DEPS="$ROOT/deps/src"
MODE="${1:-}"
case "$MODE" in "" | --install | --release) ;; *) echo "usage: $0 [--install | --release]" >&2; exit 2 ;; esac

# The signing identity and notary profile, checked before anything is built: a release that would
# stop at its signature stops here, not after the build.
RELEASE_CONF="${LYRIONPLAY_RELEASE_CONF:-$HOME/.config/lyrionplay/release.conf}"
conf() { [ -f "$RELEASE_CONF" ] && sed -n "s/^$1=//p" "$RELEASE_CONF" | tail -1 || true; }
SIGN_ID=$(conf SIGN_IDENTITY)
if [ -z "$SIGN_ID" ]; then
	# the valid identities' SHA-1s; the hash, not the name, so nothing here prints whose it is
	DEV_IDS=$(security find-identity -v -p codesigning 2>/dev/null | awk '/"Developer ID Application: / { print $2 }')
	case $(printf '%s' "$DEV_IDS" | grep -c .) in
	0) SIGN_ID="" ;;
	1) SIGN_ID=$DEV_IDS ;;
	*) echo "the keychain holds more than one Developer ID Application identity: name one as SIGN_IDENTITY=<SHA-1> in $RELEASE_CONF" >&2; exit 1 ;;
	esac
fi
NOTARY_PROFILE=$(conf NOTARY_PROFILE)
if [ "$MODE" = --release ]; then
	[ -n "$SIGN_ID" ] || { echo "a release is signed with Developer ID: no Developer ID Application identity in the keychain" >&2; exit 1; }
	[ -n "$NOTARY_PROFILE" ] || { echo "a release is notarized: no NOTARY_PROFILE=<name> in $RELEASE_CONF" >&2; exit 1; }
	xcrun notarytool history --keychain-profile "$NOTARY_PROFILE" > /dev/null 2>&1 ||
		{ echo "notarytool cannot use the profile \"$NOTARY_PROFILE\" (xcrun notarytool history --keychain-profile \"$NOTARY_PROFILE\" says why)" >&2; exit 1; }
	# Every installed copy accepts only updates signed by the key whose public half it carries: an
	# update signed by any other would be refused by all of them.
	PUBLIC_KEY=$(/usr/libexec/PlistBuddy -c 'Print :SUPublicEDKey' "$ROOT/app/Resources/Info.plist")
	case "$PUBLIC_KEY" in "" | __*) echo "Info.plist has no SUPublicEDKey" >&2; exit 1 ;; esac
fi

echo "== codec libraries"
"$ROOT/deps/build-cmake.sh"
# Into a log, then its tail: piped into tail, the status was tail's, so a codec build that failed (an
# archive changed, a download or a compile failed) carried on and linked what an earlier build left
# in deps/out (/code-review 2026-10-12 (5), finding 1). Not `pipefail`: dash, which /bin/sh can be,
# lacks it.
mkdir -p "$OUT"
DEPS_LOG="$OUT/build-deps.log"
"$ROOT/deps/build-deps.sh" > "$DEPS_LOG" || {
	tail -15 "$DEPS_LOG"
	echo "FAIL: deps/build-deps.sh stopped (its output: $DEPS_LOG)" >&2
	exit 1
}
tail -15 "$DEPS_LOG"

# --release: the codec libraries' source goes out with the app (A RELEASE CARRIES ITS SOURCE in the
# repo ledger). Each archive build-deps.sh fetches, with the SHA-256 on the line after its fetch,
# read from it so a version change there cannot go stale here: "<sha256>  <archive>" lines.
codec_pins() {
	alac=$(sed -n 's/^ALAC_COMMIT=//p' "$ROOT/deps/build-deps.sh")
	awk '/^fetch /{ f = $2; next } f && /^\t[0-9a-f]{64}$/{ sub(/^\t/, ""); print $0 "  " f } { f = "" }' \
		"$ROOT/deps/build-deps.sh" | sed "s/\$ALAC_COMMIT/$alac/"
}
# stops unless the folder holds every archive build-deps.sh fetches, each matching its SHA-256.
# build-deps.sh checks an archive only when it builds that library, and skips one already built, so
# an archive changed since would otherwise ship as the source of a build it was not part of.
check_codec_sources() { # folder
	[ "$(grep -c '^fetch ' "$ROOT/deps/build-deps.sh")" -eq 9 ] && [ "$(echo "$PINS" | wc -l)" -eq 9 ] || {
		echo "build-deps.sh fetches other than the 9 codec archives, each with its SHA-256 on the next line:" $ARCHIVES >&2
		exit 1
	}
	for archive in $ARCHIVES; do
		[ -s "$1/$archive" ] || { echo "missing codec source: $1/$archive" >&2; exit 1; }
	done
	(cd "$1" && echo "$PINS" | shasum -a 256 -c -q -) || {
		echo "a codec source in $1 differs from the SHA-256 deps/build-deps.sh pins (above)" >&2
		exit 1
	}
}
if [ "$MODE" = --release ]; then
	# here, straight after the codec build (whose fetch brings the archives on a fresh checkout) and
	# before anything else is built or zipped: it used to run after the app's zip was made, so a
	# failure left that zip, naming a codec-sources zip never made (/code-review 2026-10-12 (5), finding 2)
	echo "== codec sources"
	PINS=$(codec_pins)
	ARCHIVES=$(echo "$PINS" | awk '{ print $2 }')
	check_codec_sources "$DEPS"
fi

echo "== engine"
make -C "$ROOT/engine" -f Makefile.coreaudio -j"$JOBS" >/dev/null

echo "== agent and app"
swift build --package-path "$ROOT/app" --scratch-path "$SWIFT_BUILD" -c release --arch arm64
BIN=$(swift build --package-path "$ROOT/app" --scratch-path "$SWIFT_BUILD" -c release --arch arm64 --show-bin-path)

echo "== regression suite"
# stops the build on any failure (it used to print swift test's result and carry on)
sh "$ROOT/scripts/test.sh"

echo "== icon"
# one source, app/Resources/LyrionPlay.svg: the menu bar draws it, and the app icon is rendered from it
mkdir -p "$OUT/tools"
MAKE_ICON="$OUT/tools/make-icon"
if [ ! -x "$MAKE_ICON" ] || [ "$ROOT/tools/icon/make-icon.swift" -nt "$MAKE_ICON" ]; then
	# swiftc's own status: through `| grep … || true`, a failed compile went on with an older make-icon
	swiftc -O "$ROOT/tools/icon/make-icon.swift" -o "$MAKE_ICON" > "$MAKE_ICON.log" 2>&1 || {
		cat "$MAKE_ICON.log" >&2
		rm -f "$MAKE_ICON" # so the next build compiles it again
		echo "FAIL: make-icon did not compile" >&2
		exit 1
	}
	grep -v 'search path' "$MAKE_ICON.log" || true
fi
"$MAKE_ICON" "$ROOT/app/Resources/$NAME.svg" "$OUT/AppIcon.iconset"

echo "== bundle $VERSION ($BUILD)"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
sed -e "s/__VERSION__/$VERSION/" -e "s/__BUILD__/$BUILD/" "$ROOT/app/Resources/Info.plist" > "$APP/Contents/Info.plist"
cp "$BIN/App" "$APP/Contents/MacOS/$NAME"
# Sparkle, the menu app's updater. LyrionPlay is not sandboxed, so Sparkle's XPC services are not used
# (its docs, "Removing XPC Services"): left out, as is everything a build does not run.
SPARKLE="$APP/Contents/Frameworks/Sparkle.framework"
mkdir -p "$APP/Contents/Frameworks"
ditto "$BIN/Sparkle.framework" "$SPARKLE"
rm -rf "$SPARKLE/Versions/B/XPCServices" "$SPARKLE/XPCServices" "$SPARKLE/Versions/B/PrivateHeaders" \
	"$SPARKLE/PrivateHeaders" "$SPARKLE/Versions/B/Headers" "$SPARKLE/Headers" "$SPARKLE/Versions/B/Modules" "$SPARKLE/Modules"
cp "$BIN/Agent" "$APP/Contents/MacOS/lyrionplay-agent"
cp "$ROOT/engine/squeezelite" "$APP/Contents/MacOS/squeezelite"
iconutil -c icns "$OUT/AppIcon.iconset" -o "$APP/Contents/Resources/AppIcon.icns"
cp "$ROOT/app/Resources/$NAME.svg" "$APP/Contents/Resources/"
# the menu's Diagnostics runs this copy, as the app (DIAGNOSTICS FIRST); the release zip carries it too
cp "$ROOT/scripts/diagnose.sh" "$APP/Contents/Resources/diagnose.sh"
# NOTICES.txt names this version's source tag and codec-sources zip
sed "s/<version>/$VERSION/g" "$ROOT/app/Resources/NOTICES.txt" > "$APP/Contents/Resources/NOTICES.txt"
# the full licence text of everything in the app (NOTICES.txt lists them): BSD, MIT and Apache ask a
# binary release to carry it. The codecs' texts come from their sources, which deps/build-deps.sh keeps
# in deps/src; the GPLv3 text squeezelite's names and the icon's two are kept in app/Resources/licences.
LICENCES="$APP/Contents/Resources/licences"
mkdir -p "$LICENCES"
licence() { # name source...: the sources, in order, as one text; a missing or empty one stops the build
	name=$1
	shift
	for src in "$@"; do
		[ -s "$src" ] || { echo "missing licence text: $src" >&2; exit 1; }
	done
	cat "$@" > "$LICENCES/$name"
}
licence LyrionPlay.txt "$ROOT/LICENSE"
licence squeezelite.txt "$ROOT/engine/LICENSE.txt"
licence GPL-3.0.txt "$ROOT/app/Resources/licences/GPL-3.0.txt"
licence dsd2pcm.txt "$ROOT/engine/dsd2pcm/LICENSE.txt"
licence FLAC.txt "$DEPS/flac/COPYING.Xiph"
licence libogg.txt "$DEPS/ogg/COPYING"
licence libvorbis.txt "$DEPS/vorbis/COPYING"
licence Opus.txt "$DEPS/opus/COPYING"
licence opusfile.txt "$DEPS/opusfile/COPYING"
licence mpg123.txt "$DEPS/mpg123/COPYING"
licence FAAD2.txt "$DEPS/faad2/COPYING"
licence soxr.txt "$DEPS/soxr/LICENCE" "$DEPS/soxr/COPYING.LGPL" # its notice, then the LGPL it names
licence ALAC.txt "$DEPS/alac/LICENSE"
licence MaterialSymbols.txt "$ROOT/app/Resources/licences/MaterialSymbols.txt"
licence LMS-Material.txt "$ROOT/app/Resources/licences/LMS-Material.txt"
licence Sparkle.txt "$SWIFT_BUILD/artifacts/sparkle/Sparkle/LICENSE"

# A release's signature carries Apple's secure timestamp, which notarization requires (it needs the
# network); any other build's does not, so it builds offline.
if [ -n "$SIGN_ID" ]; then
	echo "== sign with Developer ID"
	SIGN="-s $SIGN_ID"
	if [ "$MODE" = --release ]; then STAMP=--timestamp; else STAMP=--timestamp=none; fi
else
	echo "== sign ad-hoc (no Developer ID Application identity in the keychain)"
	SIGN="-s -"
	STAMP=--timestamp=none
fi
# A menu app without a Developer ID signature loads Sparkle.framework only with library validation off:
# the hardened runtime takes every ad-hoc or self-signed signature for a team of its own, and dyld refused
# the framework ("different Team IDs"), so the app could not launch (CODE-REVIEW 2026-12-13 finding 1).
# install.sh writes the same entitlement for the copies it signs. A Developer ID build carries none.
MENU_ENTITLEMENTS="$OUT/menu-own-signature.entitlements"
cat > "$MENU_ENTITLEMENTS" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>com.apple.security.cs.disable-library-validation</key><true/></dict></plist>
PLIST
# inside-out: nested code first, then the bundle (which signs the menu app). Sparkle's helpers are
# re-signed one by one, as its docs say, never with --deep.
for part in Versions/B/Autoupdate Versions/B/Updater.app ""; do
	codesign --force --options runtime $STAMP $SIGN "$SPARKLE${part:+/$part}"
done
for exe in squeezelite lyrionplay-agent; do
	codesign --force --options runtime $STAMP $SIGN -i "$BUNDLE_ID.$exe" "$APP/Contents/MacOS/$exe"
done
if [ -n "$SIGN_ID" ]; then
	codesign --force --options runtime $STAMP $SIGN "$APP"
else
	codesign --force --options runtime $STAMP $SIGN --entitlements "$MENU_ENTITLEMENTS" "$APP"
fi

# the entitlement keys a signature carries, one per line (--xml: codesign's default text form has no <key>,
# so the count before 2026-12-13 was always 0)
entitlement_keys() { codesign -d --entitlements - --xml "$1" 2>/dev/null | grep -o '<key>[^<]*</key>' | sed 's/<[^>]*>//g' || true; }

echo "== checks"
codesign --verify --strict --deep -vv "$APP"
# Sparkle's parts: signed as the app is, hardened, no entitlements
for part in "$SPARKLE/Versions/B/Autoupdate" "$SPARKLE/Versions/B/Updater.app" "$SPARKLE"; do
	flags=$(codesign -dv "$part" 2>&1 | sed -n 's/.*flags=\([^ ]*\).*/\1/p')
	ents=$(entitlement_keys "$part")
	case "$flags" in *runtime*) ;; *) echo "FAIL: $part lacks the hardened runtime" >&2; exit 1 ;; esac
	[ -z "$ents" ] || { echo "FAIL: $part has entitlements: $ents" >&2; exit 1; }
	if [ -n "$SIGN_ID" ]; then
		codesign -dv --verbose=2 "$part" 2>&1 | grep -q '^Authority=Developer ID Application: ' ||
			{ echo "FAIL: $part is not signed with Developer ID" >&2; exit 1; }
	fi
done
[ ! -e "$SPARKLE/Versions/B/XPCServices" ] || { echo "FAIL: Sparkle's XPC services are in the bundle" >&2; exit 1; }
for exe in $NAME lyrionplay-agent squeezelite; do
	f="$APP/Contents/MacOS/$exe"
	flags=$(codesign -dv "$f" 2>&1 | sed -n 's/.*flags=\([^ ]*\).*/\1/p')
	ents=$(entitlement_keys "$f")
	# only the menu app, and only without a Developer ID: library validation off, for Sparkle
	want=""
	[ "$exe" = "$NAME" ] && [ -z "$SIGN_ID" ] && want=com.apple.security.cs.disable-library-validation
	libs=$(otool -L "$f" | tail -n +2 | awk '{print $1}' | grep -v -E '^(/usr/lib/|/System/Library/)' || true)
	# the menu app, and only it, links Sparkle from the bundle
	[ "$exe" = "$NAME" ] && libs=$(printf '%s\n' "$libs" | grep -v -x '@rpath/Sparkle.framework/Versions/B/Sparkle' || true)
	printf '%-16s %-6s flags %-26s entitlements %s  non-system libraries: %s\n' "$exe" "$(lipo -archs "$f")" "$flags" "${ents:-none}" "${libs:-none}"
	[ "$(lipo -archs "$f")" = arm64 ] || { echo "FAIL: $exe is not arm64-only" >&2; exit 1; }
	case "$flags" in *runtime*) ;; *) echo "FAIL: $exe lacks the hardened runtime" >&2; exit 1 ;; esac
	[ "$ents" = "$want" ] || { echo "FAIL: $exe has entitlements '${ents:-none}', expected '${want:-none}'" >&2; exit 1; }
	[ -z "$libs" ] || { echo "FAIL: $exe links a non-system library" >&2; exit 1; }
	if [ -n "$SIGN_ID" ]; then
		codesign -dv --verbose=2 "$f" 2>&1 | grep -q '^Authority=Developer ID Application: ' ||
			{ echo "FAIL: $exe is not signed with Developer ID" >&2; exit 1; }
		if [ "$STAMP" = --timestamp ]; then
			codesign -dv --verbose=2 "$f" 2>&1 | grep -q '^Timestamp=' || { echo "FAIL: $exe has no secure timestamp" >&2; exit 1; }
		fi
	fi
done
echo "built: $APP"

if [ "$MODE" = --release ]; then
	# Apple checks the app and issues a ticket, which is stapled to it so Gatekeeper accepts it offline.
	# Before any zip is made: a release that stops here leaves none.
	echo "== notarize (Apple: usually a few minutes)"
	NOTARIZE="$OUT/notarize"
	rm -rf "$NOTARIZE"
	mkdir -p "$NOTARIZE"
	# $1 sent to Apple and waited for; anything but Accepted stops the release, with Apple's log beside it.
	# The app goes as a zip of it, the disk image as itself.
	notarize() {
		xcrun notarytool submit "$1" --keychain-profile "$NOTARY_PROFILE" --wait \
			--output-format plist > "$NOTARIZE/submit.plist" || true
		SUBMISSION=$(/usr/libexec/PlistBuddy -c 'Print :id' "$NOTARIZE/submit.plist" 2>/dev/null || true)
		STATUS=$(/usr/libexec/PlistBuddy -c 'Print :status' "$NOTARIZE/submit.plist" 2>/dev/null || true)
		echo "submission ${SUBMISSION:-none} ($(basename "$1")): ${STATUS:-no answer}"
		if [ "$STATUS" != Accepted ]; then
			[ -n "$SUBMISSION" ] && xcrun notarytool log "$SUBMISSION" --keychain-profile "$NOTARY_PROFILE" "$NOTARIZE/log.json" > /dev/null 2>&1 &&
				echo "Apple's log: $NOTARIZE/log.json" >&2
			echo "FAIL: notarization of $(basename "$1") was not accepted" >&2
			exit 1
		fi
	}
	ditto -c -k --norsrc --noextattr --keepParent "$APP" "$NOTARIZE/$NAME.zip"
	notarize "$NOTARIZE/$NAME.zip"
	xcrun stapler staple "$APP" > /dev/null || { echo "FAIL: the ticket could not be stapled" >&2; exit 1; }
	xcrun stapler validate "$APP" > /dev/null || { echo "FAIL: the stapled ticket does not validate" >&2; exit 1; }
	codesign --verify --strict "$APP" || { echo "FAIL: the signature does not verify after stapling" >&2; exit 1; }
	# what a downloaded copy meets: Gatekeeper's own verdict
	spctl --assess --type execute -vv "$APP" 2>&1 | grep -q 'source=Notarized Developer ID' ||
		{ spctl --assess --type execute -vv "$APP" >&2; echo "FAIL: Gatekeeper does not accept it as notarized" >&2; exit 1; }
	echo "notarized, stapled, Gatekeeper: accepted (Notarized Developer ID)"
fi

case "$MODE" in
--install)
	sh "$ROOT/scripts/install.sh" "$APP"
	;;
--release)
	# Everything is made in $STAGE, outside the repo, and only moved into dist/ once every check has passed:
	# in iCloud Drive the File Provider stamped com.apple.FinderInfo on folders of an app copied into dist/
	# within 15 s, and `codesign --verify --strict` then refused it (measured 2026-12-13); hdiutil keeps that
	# metadata in the image (CODE-REVIEW 2026-12-13 (4) finding 3). A release that stops anywhere leaves none of
	# this version's files in dist/ (finding 8). The codec sources first, the disk image last.
	STAGE="$OUT/release"
	rm -rf "$STAGE"
	mkdir -p "$STAGE" "$ROOT/dist"
	rm -rf "$ROOT/dist/$NAME-$VERSION" "$ROOT/dist/$NAME-$VERSION.zip" "$ROOT/dist/$NAME-$VERSION.dmg" \
		"$ROOT/dist/$NAME-$VERSION-codec-sources" "$ROOT/dist/$NAME-$VERSION-codec-sources.zip" \
		"$ROOT/dist/$NAME-$VERSION-update.zip" "$ROOT/dist/appcast.xml"
	DIST="$STAGE/$NAME-$VERSION"
	DMG="$STAGE/$NAME-$VERSION.dmg"
	SOURCES="$STAGE/$NAME-$VERSION-codec-sources"
	# The engine links these codec libraries statically, so their source is part
	# of the engine's Corresponding Source (GPLv3 section 6): FAAD2 is GPL, mpg123 and soxr LGPL.
	# Attach this zip to the GitHub release with the app's, so it stays available whatever happens to
	# the upstream sites. The copies are checked again: what ships is what was pinned.
	mkdir -p "$SOURCES"
	for archive in $ARCHIVES; do
		cp "$DEPS/$archive" "$SOURCES/"
	done
	check_codec_sources "$SOURCES"
	cp "$ROOT/deps/build-deps.sh" "$SOURCES/"
	cat > "$SOURCES/README.txt" <<SOURCES_README
The source code of the codec libraries linked into LyrionPlay $VERSION's audio engine, exactly as
built: each archive as downloaded, and build-deps.sh, which names where each came from, its SHA-256,
and how it was built. The engine's own source, and the rest of LyrionPlay's, is the tag v$VERSION at
https://github.com/SimonArnold002/LyrionPlay
SOURCES_README
	ditto -c -k --norsrc --noextattr --keepParent "$SOURCES" "$SOURCES.zip"
	# The update Sparkle downloads: the notarized app alone, signed with the EdDSA key. sign_update
	# reads the key from the keychain; the signature it gives is checked with the public half the
	# installed copies carry before anything is written that names it.
	UPDATE="$STAGE/$NAME-$VERSION-update.zip"
	APPCAST="$STAGE/appcast.xml"
	ditto -c -k --norsrc --noextattr --keepParent "$APP" "$UPDATE"
	SPARKLE_BIN="$SWIFT_BUILD/artifacts/sparkle/Sparkle/bin"
	SIGNATURE=$("$SPARKLE_BIN/sign_update" --account lyrionplay -p "$UPDATE") ||
		{ echo "FAIL: sign_update could not sign the update" >&2; exit 1; }
	"$SPARKLE_BIN/sign_update" --account lyrionplay --verify "$UPDATE" "$SIGNATURE" > /dev/null 2>&1 ||
		{ echo "FAIL: the update's signature does not verify" >&2; exit 1; }
	[ "$("$SPARKLE_BIN/generate_keys" --account lyrionplay -p 2>/dev/null)" = "$PUBLIC_KEY" ] ||
		{ echo "FAIL: the keychain's Sparkle key is not the one Info.plist's SUPublicEDKey names" >&2; exit 1; }
	LENGTH=$(stat -f %z "$UPDATE")
	RELEASE_URL="https://github.com/SimonArnold002/LyrionPlay/releases"
	cat > "$APPCAST" <<APPCAST
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
	<channel>
		<title>LyrionPlay</title>
		<item>
			<title>LyrionPlay $VERSION</title>
			<pubDate>$(LC_ALL=C date -u '+%a, %d %b %Y %H:%M:%S +0000')</pubDate>
			<sparkle:version>$BUILD</sparkle:version>
			<sparkle:shortVersionString>$VERSION</sparkle:shortVersionString>
			<sparkle:minimumSystemVersion>14.0</sparkle:minimumSystemVersion>
			<link>$RELEASE_URL/tag/v$VERSION</link>
			<enclosure url="$RELEASE_URL/download/v$VERSION/$NAME-$VERSION-update.zip" length="$LENGTH" type="application/octet-stream" sparkle:edSignature="$SIGNATURE"/>
		</item>
	</channel>
</rss>
APPCAST
	xmllint --noout "$APPCAST" || { echo "FAIL: appcast.xml does not parse" >&2; exit 1; }
	python3 "$ROOT/tools/make_readme_html.py" >/dev/null # the pages, with this version's badge
	# The download: a disk image holding the notarized app and a link to Applications, one dragged onto the
	# other (Simon 2026-12-13: "a .img that triggers mac install like most apps", the plain window). The image
	# is signed and notarized itself and its ticket stapled, so Gatekeeper accepts it offline too.
	echo "== disk image"
	mkdir -p "$DIST"
	ditto "$APP" "$DIST/$NAME.app"
	ln -s /Applications "$DIST/Applications"
	hdiutil create -quiet -volname "$NAME $VERSION" -srcfolder "$DIST" -fs HFS+ -format ULFO -ov "$DMG" ||
		{ echo "FAIL: hdiutil could not make the disk image" >&2; exit 1; }
	rm -rf "$DIST"
	codesign --force --timestamp -s "$SIGN_ID" "$DMG" || { echo "FAIL: the disk image could not be signed" >&2; exit 1; }
	notarize "$DMG"
	xcrun stapler staple "$DMG" > /dev/null || { echo "FAIL: the disk image's ticket could not be stapled" >&2; exit 1; }
	xcrun stapler validate "$DMG" > /dev/null || { echo "FAIL: the disk image's stapled ticket does not validate" >&2; exit 1; }
	spctl --assess --type open --context context:primary-signature -vv "$DMG" 2>&1 | grep -q 'source=Notarized Developer ID' ||
		{ spctl --assess --type open --context context:primary-signature -vv "$DMG" >&2; echo "FAIL: Gatekeeper does not accept the disk image as notarized" >&2; exit 1; }
	# what is inside is what was built: the app, stapled, its signature intact under the strict check (Finder
	# metadata on a bundle fails it: the iCloud damage above), and the link
	MOUNT=$(mktemp -d)
	hdiutil attach -quiet -nobrowse -readonly -mountpoint "$MOUNT" "$DMG" || { echo "FAIL: the disk image does not mount" >&2; exit 1; }
	INSIDE=$(ls -A "$MOUNT" | tr '\n' ' ')
	LINK=$(readlink "$MOUNT/Applications" || true)
	STAPLED=$(xcrun stapler validate "$MOUNT/$NAME.app" > /dev/null 2>&1 && echo yes || echo no)
	STRICT=$(codesign --verify --strict --deep "$MOUNT/$NAME.app" > /dev/null 2>&1 && echo yes || echo no)
	hdiutil detach -quiet "$MOUNT" && rmdir "$MOUNT"
	[ "$INSIDE" = "Applications $NAME.app " ] && [ "$LINK" = /Applications ] && [ "$STAPLED" = yes ] && [ "$STRICT" = yes ] ||
		{ echo "FAIL: the disk image holds '$INSIDE', Applications -> '$LINK', app stapled: $STAPLED, strict signature: $STRICT" >&2; exit 1; }
	echo "disk image: $NAME.app (stapled, strict signature intact) and Applications, notarized, stapled, Gatekeeper: accepted"
	# every check passed: the four files into dist/
	mv "$DMG" "$SOURCES.zip" "$UPDATE" "$APPCAST" "$ROOT/dist/"
	rm -rf "$STAGE"
	echo "release: $ROOT/dist/$NAME-$VERSION.dmg ($(du -h "$ROOT/dist/$NAME-$VERSION.dmg" | cut -f1))"
	echo "release: $ROOT/dist/$NAME-$VERSION-codec-sources.zip, attach it to the release too"
	echo "release: $ROOT/dist/$NAME-$VERSION-update.zip and $ROOT/dist/appcast.xml, attach both to the release too (updates read the newest release's appcast.xml)"
	;;
esac
