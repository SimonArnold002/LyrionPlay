# Changelog

## 0.6.0 — 2026-12-13

LyrionPlay is signed with a Developer ID, notarized by Apple, and updates itself.

### New

- **Signed and notarized.** macOS opens LyrionPlay like any other app: no certificate of your own.
  Coming from an earlier version, macOS asks once more for Local Network access.
- **A disk image to install from.** Open it and drag LyrionPlay onto Applications: no Terminal.
- **Uninstall from Settings.** **Uninstall LyrionPlay…** moves the app to the Trash and removes its
  player, settings and logs.
- **Updates from the menu.** LyrionPlay checks once a day; a new version opens its update window and
  shows beside its own version. **Install Update** downloads it and checks its signature, and **Install
  and Relaunch** installs it. **Check for Updates** checks straight away.
- **Diagnostics.** The menu's Diagnostics makes one report to send when the player won't switch on
  or start. The app carries `diagnose.sh`, which makes the same report from Terminal.

### Fixes

- **A pause no longer leaves the Mac or the DAC muted.** LMS fades the volume down before a pause;
  with *Device's own volume* that fade could stay on the device.
- **Off and straight back On** no longer fails with "launchctl bootstrap failed: 5".
- **Moving between networks** (a VPN on or off): the player finds the server at its new address by
  itself.
- **The player stops at once** when switched off, even while it can't reach the server.

## 0.5.4 — 2026-11-26

LyrionPlay tells you when a new version is out.

### New

- **Update notice.** The menu shows when a newer LyrionPlay is out, beside its own version, as a
  link to the download page. It asks GitHub once a day; nothing is downloaded or installed for you.

## 0.5.3 — 2026-11-23

WAV and AIFF with their headers, so SqueezeDSP's PCM output plays on LyrionPlay, and player names
LMS can always send back.

### Improvements

- **WAV and AIFF headers.** Every player tells LMS it reads WAV and AIFF with their headers, so
  SqueezeDSP can send it its PCM output (a WAV at the rate it upsampled to), and the player takes
  each stream's format from its header.

### Fixes

- **Player names with ’ (#1).** A new player's default name, made from the Mac's name, uses ' for
  macOS's curly apostrophe and plain Latin letters for any letter LMS can't send back: before, LMS
  failed at every connect to such a player. A player already named with ’ keeps its name: rename it
  in LMS.
- **Accented names.** A name with accented letters (é, ü) set in LMS is stored whole: "Café" was
  cut to "Caf".
- **AIFC files** in little-endian byte order (`sowt`) no longer play byte-swapped.
- **Now Playing** in Settings shows a player LMS hasn't named yet by its default name.

## 0.4.15 — 2026-11-22

### New

- **Now Playing.** The track of one LyrionPlay player shows in Control Center, on the media keys
  and in other Now Playing apps, which can play, pause, skip, go back and seek on it in LMS. Choose
  the player in Settings: the one that most recently started playing (the default), one player by
  name, or Off. Contributed by themmm (#3).

### Docs

- INSTALL.md names the Local Network entries macOS lists: *LyrionPlay* and `lyrionplay-agent`.

## 0.4.14 — 2026-10-16

The first release of LyrionPlay: a bit-perfect Lyrion Music Server player for Apple Silicon Macs,
built on squeezelite, with a menu bar app.

### Features

- **Bit-perfect on a DAC.** Exclusive (hog) mode, with the DAC switched to each track's sample
  rate. Samples reach the DAC unchanged at full volume.
- **One player, or one per device.** *Follow the macOS output* is one LMS player that plays
  wherever your Mac's sound goes. Any DAC or other output can also be switched on as a player of
  its own, with its own name, volume and settings, or both.
- **Your DAC's rates.** LMS learns the DAC's highest sample rate and transcodes anything above it;
  rates the DAC lacks below that are resampled in the player, only when needed.
- **DSD.** Sent as DoP to DACs you switch DoP on for, in exclusive or shared mode, and converted to
  PCM for the rest. The menu shows the DSD rate while DoP plays.
- **Volume, per player.** *Device's own volume*: the LMS slider moves the Mac's or the DAC's own
  volume, and a change on the Mac moves the LMS slider; the level stays where you put it through
  track and album changes, pause and resume. *Software* where the Mac can't set the device's
  volume. *Fixed* on a DAC: LyrionPlay sets LMS's fixed output level, and a DAC whose volume the
  Mac sets holds the level LMS had.
- **LMS replay gain**, applied by the player exactly as LMS sends it.
- **LMS owns the player name.** Rename a player in LMS and LyrionPlay follows; a player LMS has
  never seen offers its default name ("<Mac's name> <device's name>").
- **Remove a player** from its options: it leaves LyrionPlay and LMS, so a device can be added
  fresh.
- **Menu bar app.** Switch LyrionPlay on and off, see each player's server, device and sample
  rate, and set each player's options. In Material each player shows with an Apple icon.
- **Signed by you.** `install.sh` signs your copy with a certificate made on your own Mac, so no
  Apple developer account is involved, and updates keep your Local Network approval.
- **Licences.** The codec libraries' source for each release is attached to its release page as
  `LyrionPlay-<version>-codec-sources.zip`; every licence text ships in the app.
