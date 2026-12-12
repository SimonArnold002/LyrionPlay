import Foundation

// What the logs record for a user's report, and the menu's Diagnostics (DIAGNOSTICS FIRST, Simon
// 2026-12-09: "a diag build to gather as much info to help"). One copy of each line's format, used by
// the menu (menu.log) and the agent (agent.log).

/// menu.log: one line each, as the agent writes agent.log (the time, the menu's PID, the text).
public enum MenuLog {
	public static func write(_ text: String, to url: URL = Paths.menuLog) {
		let line = "\(ISO8601DateFormatter().string(from: Date())) [\(getpid())] \(text)\n"
		try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
		if let handle = try? FileHandle(forWritingTo: url) {
			handle.seekToEndOfFile()
			handle.write(Data(line.utf8))
			try? handle.close()
		} else {
			try? Data(line.utf8).write(to: url)
		}
	}
}

public enum ErrorText {
	/// The message, then each error's domain and code down its chain of underlying errors, with the
	/// system's words for a POSIX code. The message alone does not tell them apart: "You don't have
	/// permission to save the file" is a folder's permissions (POSIX 13, EACCES) or a lock, privacy
	/// rule or security software (POSIX 1, EPERM).
	public static func chain(_ error: Error) -> String {
		var codes: [String] = []
		var current: NSError? = error as NSError
		while let next = current, codes.count < 5 {
			var code = "\(next.domain) \(next.code)"
			if next.domain == NSPOSIXErrorDomain { code += " \(String(cString: strerror(Int32(next.code))))" }
			codes.append(code)
			current = next.userInfo[NSUnderlyingErrorKey] as? NSError
		}
		return "\((error as NSError).localizedDescription) [\(codes.joined(separator: "; "))]"
	}
}

extension Settings {
	/// One line for the logs: the server, then each saved player on and off, *Follow the macOS output*
	/// first (each Save in menu.log, each read in agent.log). `name`: a player's name as the caller
	/// shows it.
	public func logSummary(name: (String) -> String) -> String {
		let keys = [PlayerKey.follow] + players.keys.filter { $0 != PlayerKey.follow }.sorted()
		func label(_ key: String) -> String {
			key == PlayerKey.follow ? "\(name(key)) (Follow the macOS output)" : name(key)
		}
		let on = keys.filter { isOn($0) }.map(label)
		let off = keys.filter { !isOn($0) }.map(label)
		let server = self.server.isEmpty ? "found automatically" : "'\(self.server)'"
		return "server \(server); on: \(on.isEmpty ? "none" : on.joined(separator: ", "));"
			+ " off: \(off.isEmpty ? "none" : off.joined(separator: ", "))"
	}

	/// The same server, and every player on or off alike: what the Settings window's close compares, for
	/// a switch shown on but never saved (MENU SHOWED NO PLAYER). A player switched on and back off is
	/// off in both, even where it is saved in only one (/code-review 2026-12-09 finding 9).
	public func sameServerAndSwitches(as other: Settings) -> Bool {
		// a player in neither (Follow with no entry) reads alike in both
		let keys = Set(players.keys).union(other.players.keys)
		return server == other.server && keys.allSatisfy { isOn($0) == other.isOn($0) }
	}
}

extension DeviceCaps {
	/// The devices for the log, in the engine's order, the macOS output marked.
	public static func logList(_ devices: [DeviceCaps]) -> String {
		devices.isEmpty ? "none" : devices.map { $0.isDefault ? "\($0.name) (macOS output)" : $0.name }.joined(separator: ", ")
	}

	/// The device line when a device came or went since `logged` (nil: none logged yet), else nil. The
	/// macOS output moving alone is no line: it moves away and back each time an engine takes and lets go
	/// of a device exclusively (§A3), and a move that changes a player is logged as its engine restarting,
	/// stopping or waiting (/code-review 2026-12-12 (3), finding 1).
	public static func logLine(_ devices: [DeviceCaps], after logged: [DeviceCaps]?) -> String? {
		if let logged, logged.map(\.name) == devices.map(\.name) { return nil }
		return logList(devices)
	}
}

/// The menu's Diagnostics: runs the app's copy of scripts/diagnose.sh, the script a user can also run
/// from Terminal. Run by the menu, its child processes are the app's, so the write test in
/// ~/Library/LaunchAgents tests the app's own rights.
public enum Diagnostics {
	public static var script: URL { Paths.appBundle.appendingPathComponent("Contents/Resources/diagnose.sh") }

	/// The script prints the report's path as its last line.
	public static func reportPath(fromOutput output: String) -> URL? {
		guard let last = output.split(whereSeparator: \.isNewline).last.map(String.init),
			  last.hasPrefix("/"), FileManager.default.fileExists(atPath: last) else { return nil }
		return URL(fileURLWithPath: last)
	}

	/// Runs the script, telling it the menu ran it (`LYRIONPLAY_DIAG_BY=menu`: no Finder, the path as its
	/// only output). Past `timeout` it is stopped: `terminate()` signals the shell, which leads its own
	/// process group, and its children go with it (measured, TERMINATE REACHES THE GROUP); only a child
	/// that ignores the signal outlives it. Blocking: call it off the
	/// main thread. `report` is nil unless it finished and printed the path of a report that exists.
	public static func run(script: URL, timeout: TimeInterval = 120) -> (report: URL?, output: String) {
		let process = Process()
		process.executableURL = URL(fileURLWithPath: "/bin/sh")
		process.arguments = [script.path]
		var environment = ProcessInfo.processInfo.environment
		environment["LYRIONPLAY_DIAG_BY"] = "menu"
		process.environment = environment
		// a file, never a pipe: a pipe is read until every process holding it has gone, and a child that
		// ignores the stop outlives the script still holding it (measured: 20.1 s past the limit with a
		// pipe, 1.05 s with a file)
		let outputFile = FileManager.default.temporaryDirectory.appendingPathComponent("lyrionplay-diagnose-\(UUID()).out")
		defer { try? FileManager.default.removeItem(at: outputFile) }
		guard FileManager.default.createFile(atPath: outputFile.path, contents: nil),
			  let handle = try? FileHandle(forWritingTo: outputFile) else {
			return (nil, "cannot create \(outputFile.path)")
		}
		process.standardOutput = handle
		process.standardError = handle
		do {
			try process.run()
		} catch {
			try? handle.close()
			return (nil, ErrorText.chain(error))
		}
		let deadline = Date().addingTimeInterval(timeout)
		let stop = DispatchWorkItem { if process.isRunning { process.terminate() } }
		DispatchQueue.global().asyncAfter(deadline: .now() + timeout, execute: stop)
		process.waitUntilExit()
		stop.cancel()
		try? handle.close()
		let output = String(decoding: (try? Data(contentsOf: outputFile)) ?? Data(), as: UTF8.self)
		guard process.terminationReason == .exit, process.terminationStatus == 0 else {
			let ended = process.terminationReason == .exit
				? "exit \(process.terminationStatus)"
				: "ended by signal \(process.terminationStatus)\(Date() >= deadline ? ", stopped after \(Int(timeout)) s" : "")"
			return (nil, output + "\n(\(ended))")
		}
		return (reportPath(fromOutput: output), output)
	}
}
