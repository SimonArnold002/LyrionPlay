import Foundation
import Testing
@testable import PlayerCore

// DIAGNOSTICS FIRST (Simon 2026-12-09): what menu.log and agent.log say, and the menu's Diagnostics.
@Suite struct DiagnosticsTests {
	private func tempFolder() throws -> URL {
		let dir = FileManager.default.temporaryDirectory.appendingPathComponent("lyrionplay-diag-\(UUID())")
		try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
		return dir
	}

	/// the launch agent's own write (LaunchAgent.turnOn: an atomic write) into `folder`, and its error
	private func plistWriteError(into folder: URL) -> Error? {
		do {
			try Data("x".utf8).write(to: folder.appendingPathComponent("com.crystalgipsy.lyrionplay.agent.plist"), options: .atomic)
			return nil
		} catch {
			return error
		}
	}

	@Test func aReadOnlyFolderSaysPermissionDeniedWithItsCode() throws {
		let dir = try tempFolder()
		defer {
			try? FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: dir.path)
			try? FileManager.default.removeItem(at: dir)
		}
		try FileManager.default.setAttributes([.posixPermissions: 0o555], ofItemAtPath: dir.path)
		let error = try #require(plistWriteError(into: dir))
		let text = ErrorText.chain(error)
		#expect(text.contains("permission"))
		#expect(text.contains("NSCocoaErrorDomain 513"))
		#expect(text.contains("NSPOSIXErrorDomain 13 Permission denied"))
	}

	/// the message is the same as a read-only folder's; only the code tells a lock (or a block) apart
	@Test func aLockedFolderSaysOperationNotPermittedWithItsCode() throws {
		let dir = try tempFolder()
		defer {
			chflags(dir.path, 0)
			try? FileManager.default.removeItem(at: dir)
		}
		#expect(chflags(dir.path, UInt32(UF_IMMUTABLE)) == 0)
		let error = try #require(plistWriteError(into: dir))
		let text = ErrorText.chain(error)
		#expect(text.contains("permission"))
		#expect(text.contains("NSPOSIXErrorDomain 1 Operation not permitted"))
	}

	@Test func theChainFollowsUnderlyingErrors() {
		let posix = NSError(domain: NSPOSIXErrorDomain, code: 2)
		let error = NSError(domain: NSCocoaErrorDomain, code: 4, userInfo: [NSUnderlyingErrorKey: posix, NSLocalizedDescriptionKey: "gone"])
		#expect(ErrorText.chain(error) == "gone [NSCocoaErrorDomain 4; NSPOSIXErrorDomain 2 No such file or directory]")
	}

	@Test func menuLogAppendsLinesAndMakesItsFolder() throws {
		let dir = try tempFolder()
		defer { try? FileManager.default.removeItem(at: dir) }
		let url = dir.appendingPathComponent("Logs/menu.log")
		MenuLog.write("first", to: url)
		MenuLog.write("second", to: url)
		let lines = try String(contentsOf: url, encoding: .utf8).split(separator: "\n")
		try #require(lines.count == 2)
		#expect(lines[0].hasSuffix(" [\(getpid())] first"))
		#expect(lines[1].hasSuffix(" [\(getpid())] second"))
	}

	@Test func theSettingsLineNamesEveryPlayerOnAndOff() {
		var settings = Settings()
		settings.players[fiio.uid] = PlayerSettings(enabled: false, name: "Mac FiiO", exclusive: true, dop: false, volume: .software)
		settings.players[dragonfly.uid] = PlayerSettings(enabled: true, name: "Mac DragonFly", exclusive: true, dop: false, volume: .device)
		let names = [PlayerKey.follow: "simonsMac", fiio.uid: "Mac FiiO", dragonfly.uid: "Mac DragonFly"]
		#expect(settings.logSummary { names[$0]! }
			== "server found automatically; on: simonsMac (Follow the macOS output), Mac DragonFly; off: Mac FiiO")
		settings.server = "plex"
		settings.players[PlayerKey.follow] = PlayerSettings(enabled: false, name: "simonsMac", exclusive: false, dop: false, volume: .device)
		settings.players[dragonfly.uid]?.enabled = false
		#expect(settings.logSummary { names[$0]! }
			== "server 'plex'; on: none; off: simonsMac (Follow the macOS output), Mac DragonFly, Mac FiiO")
	}

	/// what the Settings window's close compares (/code-review 2026-12-09 finding 9): only what its line shows
	@Test func aCloseIsLoggedOnlyWhenAServerOrASwitchDiffers() {
		let saved = Settings()
		var draft = saved
		// a device's player never saved, switched on then off: an entry in the draft only, off in both
		var off = PlayerSettings.defaults(for: fiio)
		off.enabled = false
		draft.players[fiio.uid] = off
		#expect(draft != saved)
		#expect(draft.sameServerAndSwitches(as: saved))
		#expect(saved.sameServerAndSwitches(as: draft))
		// a change the line does not show (the idle time, a volume choice): not logged
		draft.idleSeconds = 0
		draft.players[PlayerKey.follow]?.volume = .software
		#expect(draft.sameServerAndSwitches(as: saved))
		// switched on, never saved: logged, either way round
		draft.players[fiio.uid]?.enabled = true
		#expect(!draft.sameServerAndSwitches(as: saved))
		#expect(!saved.sameServerAndSwitches(as: draft))
		// Follow switched off (saved: on by default, with no entry), and the server
		var follow = saved
		follow.players[PlayerKey.follow] = nil
		#expect(follow.sameServerAndSwitches(as: saved))
		var followOff = saved
		followOff.players[PlayerKey.follow]?.enabled = false
		#expect(!followOff.sameServerAndSwitches(as: follow))
		var server = saved
		server.server = "plex"
		#expect(!server.sameServerAndSwitches(as: saved))
	}

	@Test func theDeviceLineMarksTheMacOSOutput() {
		#expect(DeviceCaps.logList(devices) == "FiiO M11 Plus, MacBook Pro Speakers (macOS output)")
		#expect(DeviceCaps.logList([]) == "none")
	}

	/// a line when a device comes or goes, none when only the macOS output moves (an engine taking a
	/// device exclusively moves it away and back) (/code-review 2026-12-12 (3), finding 1)
	@Test func theDeviceLineOnlyWhenADeviceComesOrGoes() {
		#expect(DeviceCaps.logLine(devices, after: nil) == "FiiO M11 Plus, MacBook Pro Speakers (macOS output)")
		#expect(DeviceCaps.logLine(devices, after: devices) == nil)
		var moved = devices
		for i in moved.indices { moved[i].isDefault.toggle() }
		#expect(DeviceCaps.logLine(moved, after: devices) == nil)
		#expect(DeviceCaps.logLine(devices, after: moved) == nil)
		// unplugged, and plugged back in: each a line, with the output marked as it is then
		let speakers = devices.filter { $0.name == "MacBook Pro Speakers" }
		#expect(DeviceCaps.logLine(speakers, after: devices) == "MacBook Pro Speakers (macOS output)")
		#expect(DeviceCaps.logLine(moved, after: speakers) == "FiiO M11 Plus (macOS output), MacBook Pro Speakers")
		#expect(DeviceCaps.logLine([], after: speakers) == "none")
		// one DAC unplugged and another plugged in between two looks: as many devices, still a line
		var swapped = devices
		swapped[0].name = "AudioQuest DragonFly Black v1.5"
		#expect(DeviceCaps.logLine(swapped, after: devices) == "AudioQuest DragonFly Black v1.5, MacBook Pro Speakers (macOS output)")
		#expect(DeviceCaps.logLine([], after: []) == nil)
	}

	@Test func theReportIsTheLastLineWhenItExists() throws {
		let dir = try tempFolder()
		defer { try? FileManager.default.removeItem(at: dir) }
		let report = dir.appendingPathComponent("LyrionPlay-diagnostics-x.txt")
		try Data().write(to: report)
		#expect(Diagnostics.reportPath(fromOutput: "noise\n\(report.path)\n") == report)
		#expect(Diagnostics.reportPath(fromOutput: "\(report.path)\nnoise") == nil)
		#expect(Diagnostics.reportPath(fromOutput: dir.appendingPathComponent("missing.txt").path) == nil)
		#expect(Diagnostics.reportPath(fromOutput: "") == nil)
	}

	/// a stand-in script: what the menu passes it, and what it prints
	private func script(_ body: String, in dir: URL) throws -> URL {
		let url = dir.appendingPathComponent("diagnose.sh")
		try Data(body.utf8).write(to: url)
		return url
	}

	@Test func theRunTellsTheScriptTheMenuRanItAndTakesItsReport() throws {
		let dir = try tempFolder()
		defer { try? FileManager.default.removeItem(at: dir) }
		let report = dir.appendingPathComponent("report.txt")
		let url = try script("echo \"$LYRIONPLAY_DIAG_BY\" > '\(report.path)'\necho '\(report.path)'\n", in: dir)
		let (found, _) = Diagnostics.run(script: url)
		#expect(found == report)
		#expect(try String(contentsOf: report, encoding: .utf8) == "menu\n")
	}

	@Test func aFailedRunGivesNoReportAndSaysHowItEnded() throws {
		let dir = try tempFolder()
		defer { try? FileManager.default.removeItem(at: dir) }
		let report = dir.appendingPathComponent("report.txt")
		try Data().write(to: report)
		let url = try script("echo '\(report.path)'\nexit 3\n", in: dir)
		let (found, output) = Diagnostics.run(script: url)
		#expect(found == nil)
		#expect(output.hasSuffix("(exit 3)"))
	}

	/// A child the script started outlives it, still holding the script's output (`sleep` here, ignoring the
	/// stop; one that does not ignore it goes with the script, TERMINATE REACHES THE GROUP): the run still
	/// ends at its time. The child's PID is
	/// written down, and it is killed after.
	@Test func aRunPastItsTimeIsStoppedEvenWithAChildLeft() throws {
		let dir = try tempFolder()
		let pidFile = dir.appendingPathComponent("child.pid")
		defer {
			if let text = try? String(contentsOf: pidFile, encoding: .utf8), let pid = Int32(text.trimmingCharacters(in: .whitespacesAndNewlines)), pid > 0 {
				kill(pid, SIGKILL)
			}
			try? FileManager.default.removeItem(at: dir)
		}
		let url = try script("sh -c 'trap \"\" TERM; echo $$ > \"\(pidFile.path)\"; exec sleep 20'\necho done\n", in: dir)
		let started = Date()
		let (found, output) = Diagnostics.run(script: url, timeout: 1)
		#expect(found == nil)
		#expect(output.contains("stopped after 1 s"))
		#expect(Date().timeIntervalSince(started) < 10)
	}
}
