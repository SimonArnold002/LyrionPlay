# LyrionPlay

**A bit-perfect Lyrion Music Server player for Apple Silicon Macs, built on squeezelite.**

LyrionPlay plays music from your Lyrion Music Server (LMS) on your Mac. LMS sees it as an
ordinary squeezelite player. It lives in your menu bar, and its player runs in the background.

## Features

| Feature | What it gives you |
|---|---|
| **Bit-perfect on a DAC** | Exclusive (hog) mode, with the DAC switched to each track's sample rate. Samples reach the DAC unchanged at full volume. |
| **Told about your DAC** | LMS learns your DAC's highest sample rate and transcodes anything above it. Rates the DAC lacks below that are resampled in the player, only when needed. |
| **DSD** | Sent as DoP to DACs you switch DoP on for (macOS can't tell which accept it), and converted to PCM for the rest. |
| **LMS replay gain** | Applied by the player, exactly as LMS sends it. |
| **WAV and AIFF headers** | The player reads each WAV or AIFF stream's format from its header, so SqueezeDSP's PCM output plays on it. |
| **Volume, your choice per player** | *Device's own volume*: the LMS slider moves your Mac's volume or your DAC's hardware volume, and a change made on the Mac moves the LMS slider (the volume keys when the output is the Mac's built-in speakers or Follow the macOS output, with Exclusive mode off). *Software*, where the Mac can't set the device's volume: the player scales the samples. *Fixed*, on a DAC: LyrionPlay sets LMS's fixed output level for you; a DAC whose volume the Mac sets holds the level LMS had, and on any other you use the DAC's or amplifier's own volume. |
| **One player, or one per device** | Use *Follow the macOS output* as a single player that plays wherever your Mac's sound goes, or switch a DAC or other output on as a player of its own, or both. Each is its own player in LMS, with its own name, volume and settings. |
| **Now Playing** | The track of the player you choose (by default the one that last started playing) shows in Control Center and on the media keys, which play, pause, skip and seek on it in LMS. |
| **Menu bar app** | Switch LyrionPlay on and off, see what each player is doing (the server, the device and the rate it plays at, the DSD rate for DoP), and set each player's options. |
| **Signed and notarized** | Signed with a Developer ID and notarized by Apple, so macOS opens it like any other app. |
| **Updates itself** | A new version opens its update window and shows in the menu; LyrionPlay downloads it, checks its signature and installs it when you choose. |

## One player, or one per device

You choose how LyrionPlay appears in LMS, in Settings:

- **One player for everything.** Leave only *Follow the macOS output* on. It plays to whatever
  output your Mac is using (the built-in speakers, headphones, a USB DAC), and follows when you
  change the Mac's output. LMS sees one player.
- **A player for each device.** Switch a DAC, or any other output, on in Settings and it becomes a
  player of its own in LMS. It always plays to that device, with its own name, volume and options.
  Play different music on two outputs at once, or sync them in LMS.
- **Both.** *Follow the macOS output* carries on beside the device players. When the Mac's output is
  a device that has its own player on, *Follow the macOS output* plays to the Mac's built-in output
  instead, so two players never share one device.

LyrionPlay has one player for the Mac's own output, *Follow the macOS output*. Every other player is
an attached device, each with a name of its own. Giving two players the same name in LMS is not
supported.

## What it looks like

**The menu bar** shows each player that is on: its server, and the device with the rate it plays at. **In LMS** each is an ordinary player, shown in Material with an Apple icon.

<img src="docs/images/menu-bar.png" width="376" alt="The LyrionPlay menu bar panel with two players, each connected, showing its device and sample rate"> <img src="docs/images/material-players.png" width="298" alt="Material's player list with the two LyrionPlay players and their Apple icons">

**Settings** lists *Follow the macOS output* and every other output the Mac has. Switch a player on or off, and open its options with the cog. The server and the rest are set once for all players.

<img src="docs/images/settings.png" width="495" alt="The Settings window: the players, each with a switch and a cog, then the shared settings">

**A player's options:** exclusive mode, DoP, how the LMS volume slider works, and silence on a rate change. A DAC whose volume the Mac sets offers *Device's own volume* and *Fixed*.

<img src="docs/images/player-follow.png" width="400" alt="The options of Follow the macOS output"> <img src="docs/images/player-dac.png" width="400" alt="The options of a DAC player, with the LMS volume choices open">

## Requirements

- A Mac with Apple Silicon (M1 or later) running macOS 14 Sonoma or later.
- Lyrion Music Server on your network.

## Install

1. **Download** `LyrionPlay-<version>.dmg` and double-click it. A window opens with LyrionPlay and
   your Applications folder.
2. **Drag LyrionPlay onto Applications.** On an account that isn't an administrator, drag it into the
   Applications folder in your home folder instead (make one there if there is none): that needs no
   administrator's password.
3. **Open LyrionPlay** from Applications. macOS asks whether to open an app downloaded from the
   internet: click **Open**.
4. **Look for the icon:** LyrionPlay's play arrow and waveform appears in the menu bar. You can
   eject the disk image.

## First run

1. **Switch the player on:** click the menu bar icon and turn on the switch.
2. **Click Allow twice.** macOS asks whether LyrionPlay may find devices on your local network:
   once for the player and once for its audio engine. The player can't reach your server
   without both.
3. **Play something.** The player appears in LMS (in Material or any other LMS interface) under
   your Mac's name. Material shows it with an Apple icon.
4. **Choose your options:** click the icon, then **Settings…**. See the next section.

The menu shows each player that is on: whether it is connected to your server, its output device
with the rate it plays at (for DSD sent as DoP, the DSD rate, such as DSD64), a lock when it has the
device to itself, and the track playing.

Quitting from the menu stops the player as well. Both start again when you log in, or when you open
LyrionPlay from Applications. If the menu ever disappears while the player is running, it comes back
by itself within a few seconds.

## Settings

LyrionPlay has one player for each output, and each is its own player in LMS, with its own volume
and its own settings. Settings lists them:

- **Follow the macOS output** plays to whatever the Mac's sound output is. It is on to begin with,
  and it is the way to the Mac's own speakers and headphones.
- **Each other output** the Mac has (a USB DAC, HDMI, AirPlay, Bluetooth) has a player of its own,
  named after your Mac and the device (for example "MacBook Pro AudioQuest DragonFly Black v1.5"),
  off until you switch it on. Once you have switched it on or changed its settings, it keeps its row
  and its settings while it is unplugged; a device you never set up is listed only while it is
  plugged in.

Each row has a switch, to turn that player on or off, and a cog, which opens its settings. If the
Mac's sound output is a device whose own player is on, *Follow the macOS output* plays to the Mac's
built-in output instead, so two players never share a device.

Below the players are the settings they share: **Server** is left empty to find your server on the
network by itself; enter its name or IP address if it is on another network. Then the release time,
**Resampling quality**, used only when your device lacks a track's rate, and **Log detail**: Debug
writes more to the logs.

**Now Playing** chooses the player whose track macOS shows in Control Center, on the media keys and
in other Now Playing apps, which can then play, pause, skip, go back and seek on it in LMS:

- *Most recently started player* (the default): the player that last started playing. When it
  stops, another player that is still playing takes its place.
- *Follow the macOS output*, or another player by name: only that player, while it plays or is
  paused. A player you remove falls back to the default.
- *Off*: LyrionPlay shows nothing there.

A paused track stays, shown as paused. When the player stops, is switched off or disconnects from
LMS, the track goes. Back works as LMS's own Back button: within the first 5 seconds of a track it
goes to the one before, later it starts the track again. A radio stream shows the station and the
song LMS reports, without a length or seeking. LyrionPlay gets all this from your server itself, so
the server must be reachable from the Mac; if the connection drops for more than 5 seconds, the
track goes until it is back.

**Save** keeps your changes, **Save and Close** keeps them and closes the window, and **Revert** goes
back to what is saved. If a save fails, the window says why and keeps your changes on screen.

### A player's settings (the cog)

**Name** is the player's name in LMS; it starts as your Mac's name, or your Mac's name followed by
the device's. To rename a player, use its player settings in LMS (or Material); LyrionPlay shows the
new name. A player moved to another LMS server keeps its name there.

**Remove This Player…** (a device's player, not *Follow the macOS output*) removes it for good: its
settings, its identity and logs, and its player in LMS. Use it for a device you no longer have, or to
start a device afresh: if it is still connected it is listed again as a new player, switched off, and
switching it on makes a new LMS player. If LMS can't be reached, or still shows the player, LyrionPlay
says so; forget it in LMS's player settings.

**Exclusive mode** is on by default for external DACs (USB, Thunderbolt and the like), and off for
the Mac's own outputs. While playing, LyrionPlay:
- takes the DAC for itself, so other apps can't play through it;
- sets the DAC to each track's sample rate;
- sends the samples unchanged.

It lets go of the DAC 30 seconds after you stop. You can change that time in the shared settings. At
0 it reads *never*: LyrionPlay then keeps the DAC for as long as the player is on, even while stopped.

**DAC accepts DSD over PCM (DoP).** Turn this on only if your DAC supports DoP; macOS cannot detect
it.
- With it off, DSD is converted to PCM, so it still plays.
- With *Software* volume, DSD sent as DoP always plays at full level: the LMS slider doesn't change
  it. Use the DAC's own volume.
- DoP needs a PCM rate of a sixteenth of the DSD rate: DSD64 needs 176.4 kHz and DSD128 needs
  352.8 kHz. DSD faster than your DAC's top PCM rate allows is converted to PCM.

**LMS volume.**
Each player offers only the choices its device can take: *Device's own volume* when the Mac can
set its volume, *Software* when it can't, and *Fixed* only on a DAC, not on the Mac's own
outputs (built-in speakers and headphones, Bluetooth, AirPlay, HDMI). *Follow the macOS output*
offers *Fixed* only while it plays to a DAC whose volume the Mac can't set; on any other output it
uses the one choice that output has.

- *Device's own volume*: the LMS volume slider and your Mac's volume follow each other. Move the
  LMS slider and your Mac's volume (built-in speakers, headphones) or the DAC's hardware volume
  moves with it. Use your Mac's volume keys, or mute, and the LMS slider follows a moment later. The
  volume keys only work when the output is the Mac's built-in speakers or **Follow the macOS
  output**, with Exclusive mode off: in exclusive mode macOS moves its own sound output to another
  device, so the keys change that one. The LMS slider still sets the device.
  - The LMS slider moves in whole steps, so it shows the step nearest the level you set on the Mac.
    Your level stays as you set it: a track or album change, a pause and resume, or a restart of the
    player doesn't move it.
  - If the player is muted in LMS, moving your Mac's volume unmutes it at the level you set. The Mac's
    mute key on its own unmutes it at the volume LMS kept.
  - Some Bluetooth headphones tell macOS the wrong volume in decibels. LyrionPlay reads their
    volume level another way, so the Mac's slider still moves the LMS slider.
  - A device that can't go as quiet as LMS shows its quietest setting as a higher LMS volume, for
    example 23 for headphones whose quietest is -40 dB. Below that, the LMS slider leaves the
    device at its quietest.
- *Software*, on a device whose volume the Mac can't set: LyrionPlay scales the samples instead.
- *Fixed*: LMS sends the music at full level, for an amplifier, and LyrionPlay ignores the
  LMS volume slider for this player. LyrionPlay sets the player's **Output level is fixed at 100%**
  in LMS for you, and turns LMS's volume control back on if you choose one of the other two.
  - On a DAC with its own knob, or no volume the Mac can set, you set the volume on the DAC or your
    amplifier.
  - On a DAC whose volume the Mac sets (one with no knob), set the player's volume in LMS first,
    then choose Fixed: the page reads that volume from LMS and shows it, for example *holds LMS
    volume 17 (-48.8 dB)*. The DAC stays at that level, playing or paused, and after it is unplugged
    and plugged back in. To change it, choose *Device's own volume*, set the volume in LMS, then
    Fixed again. LMS shows the player fixed at 100 meanwhile.
  - Coming from *Software*, this is louder.

  LMS's own Volume Control setting for the player follows the choice here: change it in LMS or
  Material, and LyrionPlay puts it back within a few seconds.

**Silence on a rate change.** Some DACs mute for a moment after switching rate. If the start of a
track gets clipped, add a little silence here.

### For bit-perfect playback

- **Use your DAC's or amplifier's own volume control.** In LyrionPlay's Settings, open the DAC's
  player (its cog) and set **LMS volume** to **Fixed**.
- **Replay gain** is set in LMS, under the player's settings → Audio. LyrionPlay applies it, but it
  changes the level, so tracks played with replay gain are not bit-perfect.

## Updating

LyrionPlay checks for a new version once a day. When one is out, its update window opens, and the
menu shows it beside its own version: **<version> available** opens the window again. Click
**Install Update**: LyrionPlay downloads it and checks that it is signed by its developer. Then click
**Install and Relaunch**: it installs and opens again, and the player stops for a few seconds. If
you quit LyrionPlay instead, the update installs as it quits. **Check for Updates**, in the same
place, checks straight away.

macOS won't ask for any permission again.

You can also download the new disk image: quit LyrionPlay from its menu, drag the new one into the
same Applications folder, replacing the old one, and open it.

**From a version before 0.6.0:** those versions can't update themselves. Download the 0.6.0 disk
image, quit LyrionPlay from its menu, and drag the new one into the same Applications folder as the old
one (the one in your home folder, if that is where it is), replacing it.
Because those versions were signed with your own certificate, macOS asks once more whether
LyrionPlay may find devices on your local network: click **Allow** both times. Your **LyrionPlay
Signing** certificate is no longer used; you can delete it in Keychain Access.

## Uninstalling

In **Settings…**, click **Uninstall LyrionPlay…**, then **Uninstall**. LyrionPlay goes to the Trash,
and its player, background service, settings and logs are removed.

A **LyrionPlay Signing** certificate made by a version before 0.6.0 is kept: you can delete it in
Keychain Access.

Two things it can't remove:
- **LMS keeps listing the player** until it forgets it.
- **System Settings → Privacy & Security → Local Network may still list** *LyrionPlay* and
  `lyrionplay-agent`. The entries do nothing once the app is gone.

## If something goes wrong

- **The player doesn't appear in LMS.**
  - Check System Settings → Privacy & Security → Local Network: *LyrionPlay* and
    `lyrionplay-agent` must both be switched on.
  - If your server is on a different network, enter its address in Settings → Server.
- **Nothing plays on a DAC another app is using** (Audirvana, Roon or similar, in exclusive mode).
  The player's engine log says "device is held exclusively by another process". LyrionPlay keeps trying, and
  plays within about 5 seconds of the other app letting go.
- **The menu's status lags behind LMS.** LyrionPlay asks the server about the players every 5
  seconds, and `agent.log` says when the server is slow: "LMS check of … took N s" means it took
  over 2 seconds to answer, and "back under 2 s" follows when it recovers. "did not answer" or
  "no server found" means the server could not be reached: check that it is running, and the
  address in Settings → Server.
- **The menu bar icon has gone.** Open LyrionPlay from Applications.
- **Logs:** click the icon, then **Logs**. They are in `~/Library/Logs/LyrionPlay`:
  - `agent.log` is the background player;
  - `engine-follow.log` is the audio engine of *Follow the macOS output*, and `engine-<device>.log`
    each other player's;
  - `menu.log` is the menu app.

## How it works

| part | what it does |
|---|---|
| `engine/` | squeezelite with a native CoreAudio output added (`output_coreaudio.c`): exclusive mode, per-track rate and format switching, DoP, the device's volume in both directions, and a report of what it plays for the menu. |
| `app/Sources/Agent` | A background launch agent. It reads the devices' abilities from the engine, runs one engine for each player that is on and keeps it running, passes volume changes made on the Mac to LMS, and keeps LMS's fixed-volume setting in step with each device's choice. |
| `app/Sources/App` | The menu bar app: On/Off, status, settings, and macOS Now Playing. |
| `scripts/` | `build.sh` builds the app and the release. `test.sh` is the regression suite. |

## Building from source

You need Apple's Command Line Tools (`xcode-select --install`). Nothing else is installed
system-wide.

```
scripts/build.sh            # build and check
scripts/build.sh --release  # notarize, then make the release files in dist/ (needs a Developer ID)
scripts/test.sh             # the regression suite on its own
```

The build is signed with your own Developer ID if your keychain has one, and ad hoc otherwise.
Signing it for your Mac and installing it are up to you.

Every build runs the regression suite (`scripts/test.sh`) and stops if a test fails. It needs no
DAC, server or keychain: the CoreAudio output is tested against a fake audio system.

The first build downloads pinned, checksummed sources and compiles them for Apple Silicon:
CMake, and the codec libraries (FLAC, Ogg, Vorbis, Opus, mpg123, FAAD2, soxr, ALAC). This takes a
while.

## Credits

**LyrionPlay's audio engine is [squeezelite](https://github.com/ralph-irving/squeezelite).**
- **Adrian Smith** wrote it (2012–2015).
- **Ralph Irving** has maintained and developed it since 2015, with many contributors.
- Squeezelite does everything that makes this a real LMS player: the slimproto protocol,
  decoding, gapless playback, sync groups, resampling, DSD and DoP.
- LyrionPlay adds a macOS output to it. Every change to squeezelite's own files is listed in
  [engine/UPSTREAM.md](engine/UPSTREAM.md).
- Thank you, Adrian and Ralph.

Squeezelite in turn contains:
- **dsd2pcm** by Sebastian Gesemann;
- the **Daphile** project's DSD patch.

Also used:

- **Codec libraries:** FLAC, Ogg and Vorbis (Xiph.Org), Opus and opusfile, mpg123, FAAD2,
  soxr, and Apple Lossless (ALAC).
- **[Sparkle](https://sparkle-project.org)** installs updates.
- **The Music Player Daemon's** macOS output was a reference for CoreAudio's exclusive mode and
  format selection.
- **The icon** joins the play arrow from Google's
  [Material Symbols](https://fonts.google.com/icons) (Apache 2.0) to the Lyrion waveform from
  [LMS-Material](https://github.com/CDrummond/lms-material) by Craig Drummond (MIT).
- **[Lyrion Music Server](https://lyrion.org)** and its community.

Full notices ship inside the app, in `LyrionPlay.app/Contents/Resources/NOTICES.txt`, with the full text of each licence in the `licences` folder beside it.

LyrionPlay is not affiliated with the Lyrion Music Server project.

## Licence

- **The engine (`engine/`):** squeezelite's licence ([engine/LICENSE.txt](engine/LICENSE.txt)), the
  [GNU General Public License v3](app/Resources/licences/GPL-3.0.txt). The codec libraries linked
  into it keep their own licences (NOTICES.txt). Each release has its source under its tag
  `v<version>`, and the codecs' source as `LyrionPlay-<version>-codec-sources.zip` on its release page.
- **Everything else** (the menu bar app, the agent, the scripts and tools): the
  [MIT licence](LICENSE).
