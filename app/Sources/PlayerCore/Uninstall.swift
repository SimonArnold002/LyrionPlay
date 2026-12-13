import Foundation

/// "Uninstall LyrionPlay…" in Settings (Simon 2026-12-13: "uninstall lyrionplay button", in place of uninstall.sh
/// for users of the disk image). The menu app moves itself to the Trash and stops the player (LaunchAgent.switchOff:
/// the agent and its plist); this is the rest, the same list as uninstall.sh.
/// It is removed by a shell the app leaves behind, once the app has quit, so nothing the app writes while quitting
/// (its preferences, a window's frame) comes back. Like uninstall.sh it leaves LMS's player list and an old
/// "LyrionPlay Signing" certificate alone.
public enum Uninstall {
	/// LyrionPlay's files under `home`'s Library. The launch agent's plist is in it too: LaunchAgent.switchOff has
	/// removed it already, and this catches one written again meanwhile (CODE-REVIEW 2026-12-13 (4) finding 1).
	public static func dataPaths(home: URL) -> [URL] {
		let library = home.appendingPathComponent("Library")
		let id = Paths.bundleID
		return [
			"Application Support/LyrionPlay",
			"Logs/LyrionPlay",
			"Caches/\(id)",
			"HTTPStorages/\(id)",
			"HTTPStorages/\(id).binarycookies",
			"Preferences/\(id).plist",
			"Saved Application State/\(id).savedState",
			"LaunchAgents/\(Paths.agentLabel).plist",
		].map { library.appendingPathComponent($0) }
	}

	/// Why this copy cannot uninstall itself, or nil for an installed one. A run outside an app bundle would move its
	/// build folder to the Trash (CODE-REVIEW 2026-12-13 (4) finding 7). A copy that cannot move itself, translocated
	/// or run from the disk image (On's own test, LaunchAgent.refusal), would fail only after the installed copy had
	/// gone to the Trash (CODE-REVIEW 2026-12-13 (5) finding 1).
	public static func refusal(bundle: URL) -> String? {
		refusal(bundle: bundle,
				onReadOnlyVolume: (try? bundle.resourceValues(forKeys: [.volumeIsReadOnlyKey]))?.volumeIsReadOnly == true)
	}

	static func refusal(bundle: URL, onReadOnlyVolume: Bool) -> String? {
		bundle.pathExtension != "app" || LaunchAgent.refusal(path: bundle.path, onReadOnlyVolume: onReadOnlyVolume) != nil
			? "Uninstall works only from the installed LyrionPlay." : nil
	}

	/// Why Uninstall waits for an update, or nil (Updates.uninstallWait): one left to install when the app quits, one
	/// found (its window, its download, Ready to Install), or a check under way with nothing found yet (also Sparkle's
	/// "up to date" window, if its session is still open while it shows: not measured). Said as it is: "Install or skip
	/// the update first." was shown with no update at all (CODE-REVIEW 2026-12-13 (6) finding 3).
	public static func updateRefusal(installsAtQuit: Bool, sessionInProgress: Bool, updateFound: Bool) -> String? {
		if installsAtQuit { return "An update is waiting to install." }
		guard sessionInProgress else { return nil }
		return updateFound ? "An update is under way." : "An update check is under way."
	}

	/// The other copies of LyrionPlay to move to the Trash with the running one: a LyrionPlay.app in `folders` (the
	/// main and the home Applications folder) that is not `running` and is LyrionPlay by its bundle identifier.
	/// uninstall.sh removed both places; a 0.5.x copy install.sh put in ~/Applications stays there when 0.6.0 is
	/// dragged into /Applications (CODE-REVIEW 2026-12-13 (4) finding 4).
	public static func otherCopies(running: URL, folders: [URL]) -> [URL] {
		let here = running.standardizedFileURL.resolvingSymlinksInPath().path
		return folders.map { $0.appendingPathComponent("LyrionPlay.app") }.filter { copy in
			copy.standardizedFileURL.resolvingSymlinksInPath().path != here
				// its Info.plist read as it is now (Bundle(url:) keeps what it read of a path before)
				&& (NSDictionary(contentsOf: copy.appendingPathComponent("Contents/Info.plist"))?["CFBundleIdentifier"]
					as? String) == Paths.bundleID
		}
	}

	/// The shell, as `/bin/sh` and its arguments: it waits until `pid` (the menu app) has exited, deletes the
	/// preferences `domain` (so cfprefsd lets go of it), then removes `paths`. nil unless every path is inside
	/// `home`'s Library: nothing else is ever handed to `rm -rf`.
	public static func cleanup(pid: Int32, home: URL, paths: [URL], domain: String) -> [String]? {
		let library = home.appendingPathComponent("Library").standardizedFileURL.path + "/"
		guard !paths.isEmpty, !domain.isEmpty,
			  paths.allSatisfy({ $0.standardizedFileURL.path.hasPrefix(library) }) else { return nil }
		let script = #"while kill -0 "$0" 2>/dev/null; do sleep 0.2; done; defaults delete "$1" 2>/dev/null; shift; rm -rf -- "$@""#
		return ["-c", script, String(pid), domain] + paths.map { $0.standardizedFileURL.path }
	}
}
