# Support checklist: reading a diagnostics report

For whoever answers a LyrionPlay user. Nothing is changed on a user's Mac until their report shows the
cause; then send the one fix this checklist gives for it.

## Getting the report

- **From the build with Diagnostics on:** the user clicks **Diagnostics** in the LyrionPlay menu. It takes about
  30 seconds, then Finder shows the report. This run is the app's own, so it tests what the app may do.
- **When the menu does not open:** the user runs, in Terminal, the copy inside the app:
  `sh /Applications/LyrionPlay.app/Contents/Resources/diagnose.sh` (a copy kept elsewhere: its folder in place of
  `/Applications`). **LyrionPlay 0.5.4 and earlier** have
  none: send them `scripts/diagnose.sh` and they run `sh ~/Downloads/diagnose.sh` (wherever they saved it).
  It takes about 30 seconds, shows the report in Finder, and prints its path.
- **Both runs** help when the launch agent cannot be saved: Terminal writing where the app may not points to
  security software or the Mac's management, not the folder.
- **The logs** from the same build: `menu.log` has each On/Off/Quit, Save, Remove and Diagnostics, every error
  the menu showed with its codes (`NSPOSIXErrorDomain 13 Permission denied` = the folder's permissions,
  `NSPOSIXErrorDomain 1 Operation not permitted` = a lock or a block), and a Settings window closed with
  a switch or the server changed and not saved. `agent.log` has each settings read, each audio device that comes or goes (the macOS output marked), and the players
  that are on but waiting for their device. The report carries both.
- **The report:** `~/Library/Logs/LyrionPlay/LyrionPlay-diagnostics-<time>.txt`. It holds the Mac's user
  name, model and macOS version, LyrionPlay's settings, status and logs, the audio devices' names, the LMS
  server's address and its players, the names of the other launch agents, and any security or
  management software. Tell the user that before they send it.
- **What it changes:** nothing. Its one write is an empty test file in `~/Library/LaunchAgents`, renamed
  and removed at once.

## The SUMMARY, line by line

Read the top block first. `run by` says whether Terminal or the LyrionPlay menu ran it: the app is what
saves the launch agent, and a Mac can let Terminal write there while refusing the app.

### `LaunchAgents:` (On fails with "You don't have permission to save the file …")

| report shows | cause | fix to send |
|---|---|---|
| `NOT WRITABLE: … Permission denied` and `folder: owner root (NOT you, …)` | another app's installer created the folder as root | `sudo chown "$USER" ~/Library/LaunchAgents`, then switch LyrionPlay on again. Needs an administrator: if `account:` says standard, the Mac's administrator runs `sudo chown <user> /Users/<user>/Library/LaunchAgents` |
| `NOT WRITABLE: … Permission denied`, owner is the user, no `w` in the owner's permissions (`dr-x…`) | the folder was made read-only | `chmod u+w ~/Library/LaunchAgents` |
| `NOT WRITABLE: … Permission denied`, owner is the user, `ACL` lists a `deny` | an access rule on the folder | `chmod -N ~/Library/LaunchAgents` (removes the folder's access rules; it has none by default) |
| `NOT WRITABLE: … Operation not permitted` and `flags uchg` | the folder is locked | `chflags nouchg ~/Library/LaunchAgents` |
| `NOT WRITABLE: … Operation not permitted`, no flags | security software or the Mac's management blocks the write | see `management:` and `system extensions:`; the user allows LyrionPlay there, or asks whoever manages the Mac |
| `writable` from Terminal, but the app still fails | something blocks only the app | as the row above; the menu's run (diag build) confirms it |
| `missing (the app creates it; …)` | normal on a new account | none |
| `missing, and ~/Library is NOT writable` | the home folder itself is broken | the `folders` section; a fix needs an administrator |

Measured in the test suite: a read-only folder gives `Permission denied`, a locked one `Operation not
permitted`. **Seen in the field (2026-12-09): the root-owned row**, `drwxr-xr-x root staff` dated months before
LyrionPlay was installed. The user is in `staff`, but the group has no write. Never fix it with group or world
write (`chmod 775`, `777`): every account on a Mac is in `staff`, so any of them could then add a launch agent that
runs as this user. If a user did that, send: `sudo chown "$USER" ~/Library/LaunchAgents` then
`chmod 755 ~/Library/LaunchAgents`. The access-rule and blocked-by-software rows are what macOS returns for those
cases; no user's report has shown one yet.

### The rest

| report shows | cause | fix to send |
|---|---|---|
| `launch agent: … which is MISSING` | the app was moved or deleted after the player was switched on | reinstall from the disk image |
| `launchd: not loaded` with the launch agent present | the player was stopped (Quit), or macOS refused to start it | the `system log` section: `backgroundtaskmanagementd` lines about LyrionPlay, or `menu.log`'s On error with `launchctl bootstrap failed`, point to System Settings > General > Login Items & Extensions > Allow in the Background: LyrionPlay on. If `launchctl says disabled`: `launchctl enable gui/$(id -u)/com.crystalgipsy.lyrionplay.agent` |
| `app: … INVALID`, signed by anyone but `LyrionPlay Signing` or a `Developer ID Application`, or `QUARANTINED` without a Developer ID signature | a copy not installed from the disk image or with `install.sh`, or altered since | reinstall from the disk image |
| `app: …` signed by a `Developer ID Application` that verifies, `QUARANTINED` | dragged from the disk image: macOS accepts a notarized copy with the flag | nothing: normal |
| `certificate: … NOT in the keychain` (an app without a Developer ID signature) | the signing certificate was deleted | 0.5.x: install 0.6.0 from the disk image (it needs no certificate); a build from source: `scripts/install.sh` makes a new one |
| `settings.json: does NOT parse` | the file is damaged | Save in Settings replaces it and keeps the old one as `settings-unreadable.json` |
| `status.json: updated` well before the report's time while `launchd` says running | the agent is stuck | the `logs` section (`agent.log`) |
| `status.json: … 0 switched on` with a player switched on in Settings | the switch was not saved (the Settings window's switches change nothing until Save) | the user presses Save; `settings.json` shows what was saved (`"enabled"`) |
| `status.json: … engine running false, LMS connected false, problem: Not connected` (or `No output device`) | the player is on, but its device is not plugged in (Follow: no output at all) | plug the device in: the player starts by itself |
| `LMS: … did NOT answer` | network, or the server address in Settings | the address in Settings, or empty to find it automatically |
| `LMS: no server known yet` | nothing typed in Settings, and the player has not reached a server: `agent.log`'s `LMS:` line says `no server found` (its search got no reply) or `<name> (<host>:<port>) did not answer` (found, but its web request failed) | type the server's address in Settings → Server |
| `LMS: … (from settings.json) answered` while `agent.log`'s `LMS:` line says `did not answer` for the same address | this run reached the server and the player's agent did not. The agent has its own Local Network approval, separate from the app's (`lyrionplay agent`) | unverified until a user's report shows it: System Settings → Privacy & Security → Local Network, `lyrionplay agent` on |
| `LMS: … answered HTTP 401, NOT LMS's status (401: LMS asks for a password)` | LMS's password protection is on (Settings → Advanced → Security). LyrionPlay sends no password, so the agent gets the same 401 and `agent.log` says `did not answer` | unverified until a user's report shows it: LyrionPlay cannot read LMS while protection is on |
| `LMS:` lists the user's player twice, or under a MAC address the `status.json` section doesn't show | the player was removed and added again (a new MAC address) | forget the old one in LMS |

Unverified until a user's report shows it: what the system log and `menu.log` say for a player switched off
in Login Items. The report has no Login Items line: reading that record (`sfltool dumpbtm`) asks for an
administrator's password (measured 2026-12-09), and the diagnostics never do.

## Normal lines, not a fault

- `LyrionPlay … [com.apple.FrontBoard:SceneClient] … No matching scene to invalidate` and `[com.apple.BaseBoard:Common]
  [BSBlockSentinel:FBSWorkspaceScenesClient] failed!`: macOS's own lines about the menu bar icon (seen on Simon's
  Mac, 2026-12-12, with the player working).

- `tccd … kTCCServiceMicrophone requires entitlement com.apple.security.device.audio-input but it is missing` for
  lyrionplay-agent: macOS checks the microphone at each device probe and refuses without asking. LyrionPlay needs no
  input.
- `nehelper … Local network allowed by preference … but received prompt` right after an install: macOS re-checks the
  new copy; the approval stands. If `agent.log` says `LMS: no server found` just after it, have the user type the
  server's address in Settings > Server.
