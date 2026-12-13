import Foundation

/// On/Off for the player: a classic per-user launch agent. SMAppService cannot be used with this
/// app's self-signed identity: it pins the agent to its first build, and every rebuild then dies
/// with "Launch Constraint Violation" (repo ledger, SMAPPSERVICE PINS THE FIRST BUILD).
public enum LaunchAgent {
	/// The plist being present is what starts the agent at login.
	public static var isOn: Bool { FileManager.default.fileExists(atPath: Paths.launchAgentPlist.path) }

	public static func plist(agent: URL) -> [String: Any] {
		[
			"Label": Paths.agentLabel,
			"Program": agent.path,
			"RunAtLoad": true,
			// restart after a crash, but not after a clean exit (Off sends SIGTERM)
			"KeepAlive": ["SuccessfulExit": false],
			// never throttled like a background job: it feeds an audio device
			"ProcessType": "Interactive",
			"AssociatedBundleIdentifiers": [Paths.bundleID],
		]
	}

	// MARK: what the menu app calls

	/// Every change to the agent goes through here, one at a time in the order asked, and never on the main thread:
	/// each waits until launchd has the old agent gone (`stop`, up to `stopTimeout`), and that wait on the main thread
	/// froze the menu (CODE-REVIEW 2026-12-13 finding 2, again in (2) for Quit). The blocking calls below are internal,
	/// so the app cannot call them on its main thread. `done` runs on `deliver`, the main queue in the app.
	static let queue = DispatchQueue(label: "com.crystalgipsy.lyrionplay.launch-agent")

	/// On: the agent at `agent` is started; the error is launchctl's or the plist's
	public static func switchOn(agent: URL, deliver: DispatchQueue = .main, done: @escaping (Error?) -> Void) {
		serially(deliver: deliver, done: done) { () -> Error? in
			do { try turnOn(agent: agent); return nil } catch { return error }
		}
	}

	/// Off: the agent is stopped and no longer starts at login
	public static func switchOff(deliver: DispatchQueue = .main, done: @escaping () -> Void) {
		serially(deliver: deliver, done: { _ in done() }) { turnOff() }
	}

	/// Quit: the agent is stopped, after any On or Off asked before it; login starts it again
	public static func stopForQuit(deliver: DispatchQueue = .main, done: @escaping () -> Void) {
		serially(deliver: deliver, done: { _ in done() }) { stop() }
	}

	/// the menu app opening: a player that is on but was stopped by Quit starts again
	public static func startIfOnAtLaunch(agent: URL, deliver: DispatchQueue = .main, done: @escaping (Error?) -> Void) {
		serially(deliver: deliver, done: done) { () -> Error? in
			do { try startIfOn(agent: agent); return nil } catch { return error }
		}
	}

	/// `work` on `queue`, after everything asked before it; its result to `done` on `deliver`
	static func serially<T>(deliver: DispatchQueue, done: @escaping (T) -> Void, _ work: @escaping () -> T) {
		queue.async {
			let result = work()
			deliver.async { done(result) }
		}
	}

	// MARK: the blocking calls, run only on `queue`

	/// A copy opened where it was downloaded or unzipped runs from a temporary, read-only path (App Translocation)
	/// that is gone after a restart: an agent recorded there would never start again, and `isLoaded` would keep the
	/// installed copy from rewriting it. Notarized, such a copy opens with one click. Refused here, before anything is
	/// written, for On and for the start at launch alike (CODE-REVIEW 2026-12-13 (3) finding 2).
	/// The same for a copy run straight from the disk image (a read-only volume, gone once it is ejected), which a
	/// download without the quarantine flag runs from without App Translocation.
	/// A mounted compressed disk image reports read-only, mounted by Finder or read-only (measured 2026-12-13).
	static func refusal(agent: URL) -> String? {
		refusal(path: agent.path,
				onReadOnlyVolume: (try? agent.resourceValues(forKeys: [.volumeIsReadOnlyKey]))?.volumeIsReadOnly == true)
	}

	static func refusal(path: String, onReadOnlyVolume: Bool) -> String? {
		path.contains("/AppTranslocation/") || onReadOnlyVolume
			? "Drag LyrionPlay into Applications and open it from there." : nil
	}

	@discardableResult
	static func turnOn(agent: URL) throws -> String {
		if let refusal = refusal(agent: agent) {
			throw NSError(domain: "LaunchAgent", code: 1,
						  userInfo: [NSLocalizedDescriptionKey: refusal, NSFilePathErrorKey: agent.path])
		}
		let url = Paths.launchAgentPlist
		try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
		let data = try PropertyListSerialization.data(fromPropertyList: plist(agent: agent), format: .xml, options: 0)
		try data.write(to: url, options: .atomic)
		stop()
		let (status, output) = launchctl(["bootstrap", domain, url.path])
		if status != 0 {
			throw NSError(domain: "LaunchAgent", code: Int(status),
						  userInfo: [NSLocalizedDescriptionKey: "launchctl bootstrap failed: \(output)"])
		}
		return output
	}

	static func turnOff() {
		stop()
		try? FileManager.default.removeItem(at: Paths.launchAgentPlist)
	}

	/// Quit in the menu: stops the player now and keeps the plist, so login starts it again. On, Off and Quit all
	/// stop it here, and it returns once launchd has the agent gone: `bootout` returns while the agent is still
	/// stopping its engines, and a bootstrap meanwhile failed ("5: Input/output error"), and `isLoaded` still said
	/// yes, so an app opened then did not start it (ON WHILE THE OLD AGENT IS STILL STOPPING). Usually no wait; the
	/// agent gives an engine 3 s before it kills it.
	static func stop() {
		_ = launchctl(["bootout", "\(domain)/\(Paths.agentLabel)"])
		waitUntil(timeout: stopTimeout) { !isLoaded }
	}

	/// how long `stop` waits for launchd to have the agent gone; past it, the next step goes ahead and says
	/// what launchd says
	static let stopTimeout: TimeInterval = 10

	/// `done` checked every `step` until it holds (true) or `timeout` has passed (false)
	@discardableResult
	static func waitUntil(timeout: TimeInterval, step: TimeInterval = 0.1, _ done: () -> Bool) -> Bool {
		let end = Date().addingTimeInterval(timeout)
		while !done() {
			if Date() >= end { return false }
			Thread.sleep(forTimeInterval: step)
		}
		return true
	}

	/// opening the menu app starts a player that is on but was stopped by Quit
	static func startIfOn(agent: URL) throws {
		guard isOn, !isLoaded else { return }
		try turnOn(agent: agent)
	}

	public static var isLoaded: Bool { launchctl(["print", "\(domain)/\(Paths.agentLabel)"]).0 == 0 }

	static var domain: String { "gui/\(getuid())" }

	static func launchctl(_ args: [String]) -> (Int32, String) {
		let process = Process()
		process.executableURL = URL(fileURLWithPath: "/bin/launchctl")
		process.arguments = args
		let pipe = Pipe()
		process.standardOutput = pipe
		process.standardError = pipe
		do {
			try process.run()
		} catch {
			return (-1, error.localizedDescription)
		}
		let data = pipe.fileHandleForReading.readDataToEndOfFile()
		process.waitUntilExit()
		return (process.terminationStatus, String(decoding: data, as: UTF8.self))
	}
}
