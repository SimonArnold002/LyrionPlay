// The LyrionPlay menu bar app: switches the player (the launch agent) on and off, shows what
// each player is doing, and edits their settings. It reads status.json and writes settings.json. It is tied
// to the player: Quit stops the player, and the agent reopens the menu if it dies (AppDelegate).
//
// No @State anywhere: the Command Line Tools ship the Observation macros but not SwiftUI's macro
// plugin (SwiftUIMacros), which @State needs in the macOS 26 SDK. State lives in PlayerModel.
import AppKit
import PlayerCore
import SwiftUI

@main
struct LyrionPlayApp: App {
	@NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
	private let model: PlayerModel

	init() {
		// One menu at a time. A second copy (the agent and Finder opening it together, or a copy
		// in another folder) leaves at once, before any UI, and leaves the player alone.
		if !MenuPresence.claim() { exit(0) }
		model = PlayerModel.shared
	}

	var body: some Scene {
		MenuBarExtra {
			MenuView(model: model)
		} label: {
			Image(nsImage: model.isOn ? MenuBarIcon.on : MenuBarIcon.off)
				.renderingMode(.template)
		}
		.menuBarExtraStyle(.window)

		Window("LyrionPlay Settings", id: "settings") {
			SettingsView(model: model)
		}
		.windowResizability(.contentSize)
		// The open panel keeps the keyboard while another app is in front, so ⌘Q meant for that
		// app quit this one (2026-10-09, 22:48:51; see the ledger, A SHORTCUT QUIT THE MENU). Now that
		// quitting stops the player too, Quit in the panel is the only way out.
		.commands { CommandGroup(replacing: .appTermination) {} }
	}
}

/// The menu and the player are tied (Simon, 2026-10-09). Quitting the menu stops the player, and
/// opening the menu starts a player that is on. While the player runs, the agent reopens a menu
/// that crashed or was force-quit (MenuPresence).
final class AppDelegate: NSObject, NSApplicationDelegate {
	/// set by Quit, so the log can tell a chosen quit from any other request
	static var quitChosen = false

	/// kAEQuitReason, a parameter of the quit Apple event, and the values that mean the session
	/// is ending (AERegistry.h: kAEQuitAll, kAEReallyLogOut, kAELogOut, kAERestart, kAEShutDown,
	/// kAEShowRestartDialog, kAEShowShutdownDialog)
	private static let quitReasonKeyword: AEKeyword = 0x7768_793F // 'why?'
	private static let sessionEndReasons: Set<OSType> = [
		0x7175_6961, 0x726C_676F, 0x6C6F_676F, 0x7265_7374, 0x7368_7574, 0x7272_7374, 0x7273_646E,
	] // 'quia' 'rlgo' 'logo' 'rest' 'shut' 'rrst' 'rsdn'

	func applicationDidFinishLaunching(_ notification: Notification) {
		try? FileManager.default.removeItem(at: MenuPresence.sessionEnding)
		LaunchAgent.startIfOnAtLaunch(agent: Paths.executable("lyrionplay-agent")) { error in
			guard let error else { return }
			MenuLog.write("could not start the player: \(ErrorText.chain(error))")
			MainActor.assumeIsolated { PlayerModel.shared.lastError = error.localizedDescription }
		}
		Updates.shared.start()
	}

	func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }

	/// A session end (logout, restart, shutdown) is never refused, also while a Quit waits for the player or an
	/// Uninstall is under way.
	func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
		let appleEvent = NSAppleEventManager.shared().currentAppleEvent
		let reason = appleEvent?.paramDescriptor(forKeyword: Self.quitReasonKeyword)?.enumCodeValue
			?? appleEvent?.attributeDescriptor(forKeyword: Self.quitReasonKeyword)?.enumCodeValue
		if let reason, Self.sessionEndReasons.contains(reason) {
			// launchd stops the player with the session, and the plist starts both again at login.
			// The marker keeps the agent from reopening the menu in the meantime.
			try? Data().write(to: MenuPresence.sessionEnding)
			MenuLog.write("menu app quit: the session is ending (reason \(reason))")
			return .terminateNow
		}
		// a second Quit while the first waits for the player: the first one ends the app. Checked after the
		// session end, which is never refused (CODE-REVIEW 2026-12-13 (3) finding 4)
		if PlayerModel.shared.quitting { return .terminateCancel }
		// while Uninstall is under way only its own quit is taken: another would end the app before the player's plist
		// is gone and before the cleanup has started (CODE-REVIEW 2026-12-13 (5) finding 3)
		if PlayerModel.shared.uninstalling && !PlayerModel.shared.uninstallQuits { return .terminateCancel }
		if Self.quitChosen {
			MenuLog.write("menu app quit: Quit chosen; stopping the player")
		} else if Updates.shared.installing {
			// stopped before the copy is replaced, and started again by the new copy when it opens
			MenuLog.write("menu app quit: installing an update; stopping the player")
		} else {
			// anything other than Quit: logged with its cause, in case something unexpected sends one
			var cause = "no event"
			if let event = NSApp.currentEvent {
				cause = "event type \(event.type.rawValue)"
				if event.type == .keyDown {
					cause += ", key '\(event.charactersIgnoringModifiers ?? "")', modifiers \(event.modifierFlags.rawValue)"
				}
			}
			if let appleEvent { cause += ", Apple event \(appleEvent.eventID)" }
			MenuLog.write(PlayerModel.shared.uninstalling ? "menu app quit: uninstalling"
						  : "menu app quit, not from Quit: \(cause); stopping the player")
		}
		// The agent is stopped before this app exits, so it cannot reopen the menu, and after any On or Off still
		// under way, which would otherwise start it again behind the quit. AppKit's deferred quit: the menu stays
		// live while launchd stops the player, then the app exits (CODE-REVIEW 2026-12-13 (2) finding 8).
		PlayerModel.shared.quitting = true
		// The reply goes through the main RUN LOOP, not the main dispatch queue: while it waits, AppKit runs its loop
		// inside whatever called terminate, and a quit asked from a main-queue block (Uninstall's, after
		// LaunchAgent.switchOff) holds the main queue until it returns, so a reply queued there never ran and the app
		// never exited (live 2026-12-13). A run-loop block runs in that loop's modes whoever asked to quit.
		LaunchAgent.stopForQuit(deliver: .global(qos: .userInitiated)) {
			CFRunLoopPerformBlock(CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue) {
				MainActor.assumeIsolated { NSApp.reply(toApplicationShouldTerminate: true) }
			}
			CFRunLoopWakeUp(CFRunLoopGetMain())
		}
		return .terminateLater
	}
}

/// Fixed with no level to hold yet: LMS's volume being read, or why there is none. Each read is its
/// own, so an answer is taken only while its read is still the one shown (PlayerModel.chooseVolume);
/// the caption was the state until /code-review 2026-10-15 (7) finding 7.
enum HeldNote: Equatable {
	case reading(UUID)
	case note(String)

	var text: String {
		switch self {
		case .reading: "Reading the volume LMS has for this player…"
		case .note(let text): text
		}
	}
}

@MainActor @Observable
final class PlayerModel {
	static let shared = PlayerModel()

	var isOn = LaunchAgent.isOn
	/// an On or Off under way (LaunchAgent.switchOn / switchOff, off the main thread): the switch is disabled
	/// until it is done (CODE-REVIEW 2026-12-13 finding 2)
	var switching = false
	/// a Quit waits for the player to stop: the switch is disabled, as an On or Off then would run after the stop
	/// and be cut short by the app's exit (CODE-REVIEW 2026-12-13 (3) finding 3)
	var quitting = false
	/// Uninstall LyrionPlay… asked (the confirmation) and under way
	var confirmUninstall = false
	var uninstalling = false
	/// set by Uninstall just before it quits: the one quit taken while uninstalling
	var uninstallQuits = false
	var uninstallError: String?
	/// an On or Off, a Quit or an Uninstall under way: the switch and Uninstall wait (setOn, uninstall)
	var busy: Bool { switching || quitting || uninstalling }
	var status: AgentStatus?
	/// what settings.json holds, as the Settings window opened on it (reload)
	var settings = PlayerCore.Settings()
	/// the settings window edits this copy; Save writes it
	var draft = PlayerCore.Settings()
	/// settings.json is there but does not decode: the window shows the defaults and says so
	var settingsUnreadable = false
	var devices: [DeviceCaps] = []
	var lastError: String?
	/// a failed save, shown in the Settings window itself (Simon, 2026-10-12); lastError still carries
	/// it to the menu panel
	var saveError: String?
	/// the player whose settings page (the cog) is open
	var editingPlayer: String?
	/// Fixed on a device with a volume control: what reading LMS's volume gave, while there is no level
	/// to hold (reading, or why not), by player
	var heldNote: [String: HeldNote] = [:]
	/// the player whose Remove is being confirmed, the one being removed, and what removing found
	var confirmRemove: String?
	var removing: String?
	var removeNote: String?
	/// Diagnostics is running (runDiagnostics)
	var diagnosing = false
	/// each player's name as LMS has it (its name file), read at every refresh while the Settings
	/// window is open: a file is nothing the window can observe, so read in the view a rename in LMS
	/// never showed until it was reopened (live 2026-10-15, 0.4.8: "but not in the app")
	var lmsNames: [String: String] = [:]
	/// the Settings window is open: only it shows lmsNames and the probed devices
	/// (/code-review 2026-10-15 (3), findings 3 and 8)
	var settingsOpen = false
	@ObservationIgnored private var timer: Timer?
	/// macOS Now Playing, from the menu app's own LMS subscription
	@ObservationIgnored private let nowPlaying = NowPlayingPublisher()
	/// while no agent reports the devices (the player off), a device plugged in or out is probed here
	@ObservationIgnored private var deviceWatcher: AudioDeviceWatcher?
	@ObservationIgnored private var probePending = false

	init() {
		reload()
		refresh()
		timer = Timer.scheduledTimer(withTimeInterval: 1.5, repeats: true) { [weak self] _ in
			MainActor.assumeIsolated { self?.refresh() }
		}
		deviceWatcher = AudioDeviceWatcher { [weak self] in
			MainActor.assumeIsolated { self?.devicesChanged() }
		}
	}

	/// The devices from a running agent (it probes them); else the window's own probe. A status.json
	/// left by an agent that stopped is not read for them: it lists the devices of that moment.
	func refresh() {
		if !switching { isOn = LaunchAgent.isOn }
		status = AgentStatus.load()
		if agentReportsDevices, let status, !status.devices.isEmpty { devices = status.devices }
		// the saved settings, at the server the agent last used, only while the player is on: off, no
		// engine runs, so nothing can show, and the subscription stops and frees the slot. While on, a
		// moment with no server in status.json (a failed check, an agent start) keeps the subscription
		nowPlaying.update(on: isOn, server: lastServer, settings: settings)
		guard settingsOpen else { return }
		let keys = Set(draft.players.keys).union(devices.map(\.uid)).union([PlayerKey.follow])
		var names: [String: String] = [:]
		for key in keys { names[key] = PlayerIdentity.name(at: Paths.playerName(key)) }
		if names != lmsNames { lmsNames = names }
	}

	/// With the player off nothing else probed: a device plugged in while the Settings window was open
	/// never showed until it was opened again (live 2026-10-15: the DragonFly, removed and plugged
	/// back in). Notifications come in bursts, so one probe a second after the first, as the agent does.
	/// Only for the open window, and off the main thread: the probe runs the engine and waits for it,
	/// which froze the menu at every output change (/code-review 2026-10-15 (3), finding 3).
	private func devicesChanged() {
		guard settingsOpen, !agentReportsDevices, !probePending else { return }
		probePending = true
		let engine = Paths.executable("squeezelite")
		DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
			Task.detached {
				let probed = DeviceCaps.probe(engine: engine)
				await MainActor.run {
					guard let self else { return }
					self.probePending = false
					if !self.agentReportsDevices, !probed.isEmpty { self.devices = probed }
				}
			}
		}
	}

	/// A running agent probes the devices and lists them in status.json. Not while the player is off:
	/// status.json stays fresh for up to 10 s after Off, and a device plugged in meanwhile was never
	/// probed (/code-review 2026-10-15 (3), finding 2).
	private var agentReportsDevices: Bool { isOn && agentAlive }

	/// the device *Follow the macOS output* holds exclusively, which it stays on (Settings.followDevice)
	var heldFollowDevice: String? {
		guard agentAlive, let player = status?.player(PlayerKey.follow), player.exclusive else { return nil }
		return player.deviceUID
	}

	/// the Settings list: *Follow the macOS output*, then every device but the Mac's built-in outputs
	var rows: [PlayerRow] {
		PlayerList.rows(settings: draft, devices: devices, holding: heldFollowDevice)
	}

	/// the agent writes status every 2 s; older than 10 s means it is not running
	var agentAlive: Bool {
		guard let status else { return false }
		return Date().timeIntervalSince(status.updated) < 10
	}

	func setOn(_ on: Bool) {
		// a copy running from a temporary path is refused by LaunchAgent.turnOn, which says so
		guard !busy else { return }
		do {
			try Paths.createDirectories()
		} catch {
			switched(on, failure: error)
			return
		}
		switching = true
		isOn = on
		if on {
			LaunchAgent.switchOn(agent: Paths.executable("lyrionplay-agent")) { error in
				MainActor.assumeIsolated { self.switched(on, failure: error) }
			}
		} else {
			LaunchAgent.switchOff {
				MainActor.assumeIsolated { self.switched(on, failure: nil) }
			}
		}
	}

	/// Why Uninstall cannot start now, or nil. Sparkle installs an update that is open or left to install once the app
	/// quits, and would put LyrionPlay back (CODE-REVIEW 2026-12-13 (4) finding 6, (5) finding 2); a development run,
	/// a translocated copy or the disk image's copy cannot uninstall itself ((4) 7, (5) 1). Asked when the button is
	/// clicked, before the confirmation, and again when Uninstall is confirmed.
	private func uninstallRefusal() -> String? {
		Updates.shared.pending ? "Install or skip the update first." : Uninstall.refusal(bundle: Paths.appBundle)
	}

	/// a refusal is logged and shown in an alert: a line under the button could sit below the window's visible part,
	/// and the click then seemed to do nothing (live 2026-12-13). Shown on the next turn of the main queue, after the
	/// confirmation has closed: one alert at a time
	private func refuseUninstall(_ reason: String) {
		MenuLog.write("uninstall refused: \(reason)")
		DispatchQueue.main.async { MainActor.assumeIsolated { self.uninstallError = reason } }
	}

	/// "Uninstall LyrionPlay…": the confirmation, or at once the reason it cannot run
	func askToUninstall() {
		if let reason = uninstallRefusal() { refuseUninstall(reason) } else { confirmUninstall = true }
	}

	/// Uninstall LyrionPlay…: this copy to the Trash first (if that fails, nothing has changed and the alert says why),
	/// then any other copy, then the player stopped and its plist removed (LaunchAgent.switchOff, after any On or Off
	/// asked before), then the shell that removes the rest once this app has exited (Uninstall), then the quit.
	func uninstall() {
		guard !busy else {
			MenuLog.write("uninstall not started: " + (uninstalling ? "already under way" : switching ? "the player is switching" : "quitting"))
			return
		}
		if let reason = uninstallRefusal() {
			refuseUninstall(reason)
			return
		}
		uninstalling = true
		uninstallError = nil
		let home = FileManager.default.homeDirectoryForCurrentUser
		let others = Uninstall.otherCopies(running: Paths.appBundle,
										   folders: [URL(fileURLWithPath: "/Applications"), home.appendingPathComponent("Applications")])
		MenuLog.write("uninstalling LyrionPlay from \(Paths.appBundle.path)" + (others.isEmpty ? "" : ", and \(others.map(\.path).joined(separator: ", "))"))
		NSWorkspace.shared.recycle([Paths.appBundle]) { _, error in
			DispatchQueue.main.async {
				MainActor.assumeIsolated {
					if let error {
						self.uninstalling = false
						self.uninstallError = "Could not move LyrionPlay to the Trash: \(error.localizedDescription)"
						MenuLog.write("could not uninstall: \(ErrorText.chain(error))")
						return
					}
					self.recycleOthers(others)
				}
			}
		}
	}

	/// the other copies, only once this one is in the Trash, so a failed Uninstall leaves every copy where it was
	/// (CODE-REVIEW 2026-12-13 (5) finding 1); one that cannot be moved is logged, not a reason to stop
	private func recycleOthers(_ others: [URL]) {
		guard !others.isEmpty else { stopAndRemove(); return }
		NSWorkspace.shared.recycle(others) { _, error in
			if let error { MenuLog.write("could not move another copy to the Trash: \(ErrorText.chain(error))") }
			DispatchQueue.main.async { MainActor.assumeIsolated { self.stopAndRemove() } }
		}
	}

	private func stopAndRemove() {
		LaunchAgent.switchOff {
			MainActor.assumeIsolated { self.removeDataAndQuit() }
		}
	}

	private func removeDataAndQuit() {
		let home = FileManager.default.homeDirectoryForCurrentUser
		if let args = Uninstall.cleanup(pid: getpid(), home: home, paths: Uninstall.dataPaths(home: home),
										domain: Paths.bundleID) {
			let shell = Process()
			shell.executableURL = URL(fileURLWithPath: "/bin/sh")
			shell.arguments = args
			do { try shell.run() } catch { MenuLog.write("could not start the uninstall's cleanup: \(ErrorText.chain(error))") }
		}
		uninstallQuits = true
		NSApp.terminate(nil)
	}

	private func switched(_ on: Bool, failure: Error?) {
		switching = false
		if let failure {
			lastError = failure.localizedDescription
			MenuLog.write("could not switch the player \(on ? "on" : "off"): \(ErrorText.chain(failure))")
		} else {
			lastError = nil
			MenuLog.write("switched the player \(on ? "on" : "off")")
		}
		refresh()
	}

	/// a player's name for the logs, as the agent logs it: LMS's (its name file), else the one offered
	func logName(_ key: String, in settings: PlayerCore.Settings) -> String {
		PlayerIdentity.name(at: Paths.playerName(key))
			?? PlayerSettings.defaultName(settings.player(key, device: devices.first { $0.uid == key }).name)
	}

	/// Diagnostics in the menu: the app's copy of diagnose.sh, run as the app; the report shown in
	/// Finder (DIAGNOSTICS FIRST). It takes about 30 s; the button is off meanwhile.
	func runDiagnostics() {
		guard !diagnosing else { return }
		diagnosing = true
		MenuLog.write("diagnostics: started")
		let script = Diagnostics.script
		Task.detached {
			let (report, output) = Diagnostics.run(script: script)
			await MainActor.run {
				self.diagnosing = false
				if let report {
					MenuLog.write("diagnostics: \(report.path)")
					// an earlier run's failure is over
					if self.lastError?.hasPrefix("Diagnostics did not finish") == true { self.lastError = nil }
					NSWorkspace.shared.activateFileViewerSelecting([report])
				} else {
					// the whole output in the log; the menu shows its last line: "(exit 127)", "(ended by signal 15, …)"
					let lines = output.split(whereSeparator: \.isNewline)
					MenuLog.write("diagnostics failed: \(lines.suffix(5).joined(separator: " | "))")
					self.lastError = "Diagnostics did not finish \(lines.last.map(String.init) ?? "")"
				}
			}
		}
	}

	/// what is saved now, for the window to edit (the volume warning compares with it; Revert goes back
	/// to it). A file that does not decode shows the defaults, and Save keeps it as
	/// settings-unreadable.json (Settings.save)
	func reload() {
		let stored = PlayerCore.Settings.read()
		if case .current(let read) = stored { settings = read } else { settings = PlayerCore.Settings() }
		if case .unreadable = stored { settingsUnreadable = true } else { settingsUnreadable = false }
		draft = settings
		heldNote = [:]
	}

	/// A player's name as LMS has it (its name file), shown and never edited here (LMS OWNS THE
	/// PLAYER NAME); until LMS has named it, the name it offers LMS (`-n`: settings.json's through
	/// `defaultName`, so a name saved before 0.5.1 shows as offered). Never put in the draft: saved,
	/// it would change the engine's -n and restart it.
	func lmsName(_ row: PlayerRow) -> String {
		lmsNames[row.key] ?? PlayerSettings.defaultName(draft.player(row.key, device: row.device).name)
	}

	func loadDevices() {
		let probed = DeviceCaps.probe(engine: Paths.executable("squeezelite"))
		if !probed.isEmpty { devices = probed }
	}

	/// The LMS volume picker. Fixed on a device with a volume control holds the volume LMS has saved
	/// for the player now (FIXED HOLDS THE LMS VOLUME): read here, and shown before the save. The level
	/// is read again only when Fixed is chosen again; another mode drops it.
	func chooseVolume(_ mode: VolumeMode, for row: PlayerRow) {
		var player = draft.player(row.key, device: row.device)
		player.volume = mode
		player.heldVolume = nil
		draft.players[row.key] = player
		heldNote[row.key] = nil
		guard mode == .fixed, let device = row.device, device.volume != nil else { return }
		guard let server = statusServer else {
			heldNote[row.key] = .note("LyrionPlay is not connected to LMS, so the volume to hold is not known: Fixed is not saved.")
			return
		}
		guard let mac = PlayerIdentity.mac(at: Paths.mac(row.key)) else {
			heldNote[row.key] = .note("LMS does not know this player yet: switch it on, let it connect, set its volume in LMS, then choose Fixed.")
			return
		}
		let key = row.key, read = HeldNote.reading(UUID())
		heldNote[key] = read
		Task {
			let volume = await LMSClient(server: server).volume(player: mac)
			// chosen again, another mode, Revert or a reload meanwhile: this answer is not wanted (each
			// read is its own, so one started by choosing Fixed again does not take an earlier one's)
			guard heldNote[key] == read, draft.players[key]?.volume == .fixed else { return }
			switch HeldVolume.from(lmsVolume: volume) {
			case .held(let level):
				draft.players[key]?.heldVolume = level
				heldNote[key] = nil
			case .refused(let reason):
				heldNote[key] = .note(reason)
			}
		}
	}

	private var statusServer: LMSServer? { agentAlive ? lastServer : nil }

	/// the server the agent last used, from status.json, also while the player is off
	private var lastServer: LMSServer? {
		guard let status, let host = status.serverHost, let port = status.serverWebPort else { return nil }
		return LMSServer(host: host, webPort: port, name: status.serverName)
	}

	/// Removes a device's player for good, so the device can be added fresh (Simon, 2026-10-15: "if I no
	/// longer owned one of the devices its stuck forever"): its settings, its identity (MAC, name file)
	/// and logs, and its player in LMS. Not part of Save: it acts at once and keeps the window's other
	/// edits. In order, because a running engine would reconnect: the settings first (the agent stops
	/// the engine at its next tick), then wait until the agent no longer lists the player, then the
	/// files, then LMS (`LMSClient.forget`, which waits for LMS to see it disconnected).
	func removePlayer(_ row: PlayerRow) async {
		guard !row.isFollow, removing == nil else { return }
		let key = row.key, name = lmsName(row)
		removing = key
		defer { removing = nil }
		editingPlayer = nil
		removeNote = nil
		MenuLog.write("removing \(name) (\(key))")
		// every way out sets removeNote, which says how it ended
		defer { MenuLog.write("remove: \(removeNote ?? "ended")") }
		switch PlayerCore.Settings.read() {
		case .current(let stored):
			do {
				try stored.removing(key).save()
			} catch {
				removeNote = "Could not remove \(name): \(error.localizedDescription)"
				MenuLog.write("could not save the settings for the remove: \(ErrorText.chain(error))")
				return
			}
		case .unreadable:
			removeNote = "Could not remove \(name): settings.json cannot be read."
			return
		case .older, .missing:
			break
		}
		settings = settings.removing(key)
		draft = draft.removing(key)
		heldNote[key] = nil
		let mac = PlayerIdentity.mac(at: Paths.mac(key)), server = lastServer
		for _ in 0..<20 {
			refresh()
			if !agentAlive || status?.player(key) == nil { break }
			try? await Task.sleep(for: .milliseconds(500))
		}
		if agentAlive, status?.player(key) != nil {
			removeNote = "\(name) did not stop, so its identity and LMS's player were kept: try Remove again."
			return
		}
		for url in Paths.files(of: key) { try? FileManager.default.removeItem(at: url) }
		lmsNames[key] = nil
		// never started: LMS never knew it
		guard let mac else {
			removeNote = "Removed \(name)."
			return
		}
		guard let server else {
			removeNote = "Removed \(name) from LyrionPlay. LMS's server is not known: forget the player in LMS."
			return
		}
		switch await LMSClient(server: server).forget(player: mac) {
		case .forgotten, .notListed:
			removeNote = "Removed \(name) from LyrionPlay and LMS."
		case .stillConnected:
			removeNote = "Removed \(name) from LyrionPlay. LMS still shows it connected: forget the player in LMS."
		case .noAnswer:
			removeNote = "Removed \(name) from LyrionPlay. LMS did not answer: forget the player in LMS."
		}
	}

	/// false when the file could not be written, or Fixed has no level to hold (lastError says why)
	@discardableResult
	func save(_ draft: PlayerCore.Settings) -> Bool {
		// a saved volume choice a device does not offer is read as one it does (Settings.player);
		// write that, for the players shown here, but Follow's as saved (Settings.forSaving)
		var draft = draft
		for row in rows where draft.players[row.key] != nil {
			draft.players[row.key] = draft.forSaving(row.key, device: row.device)
		}
		for row in rows {
			guard let device = row.device, device.volume != nil, draft.players[row.key] != nil else { continue }
			let player = draft.player(row.key, device: device)
			guard player.volume == .fixed, player.heldVolume == nil else { continue }
			lastError = "\(lmsName(row)): Fixed has no level to hold. \(heldNote[row.key]?.text ?? "Choose Fixed again.")"
			saveError = lastError
			MenuLog.write("settings not saved: \(lastError ?? "")")
			return false
		}
		do {
			try Paths.createDirectories()
			try draft.save()
			settings = draft
			self.draft = draft
			settingsUnreadable = false
			// only a failed save's message: a switch-on error stays, as at Revert (/code-review
			// 2026-10-12 (6), finding 1)
			clearSaveError()
			MenuLog.write("settings saved: \(draft.logSummary { logName($0, in: draft) })")
			return true
		} catch {
			lastError = "Could not save the settings: \(error.localizedDescription)"
			saveError = lastError
			MenuLog.write("could not save the settings: \(ErrorText.chain(error))")
			return false
		}
	}

	/// The Settings window closed with edits not saved: its switches change only the draft, and a switch
	/// shown on but never saved runs nothing (MENU SHOWED NO PLAYER). Both, for the log, when what the
	/// line shows differs: the server, or a player on or off.
	func settingsClosed() {
		settingsOpen = false
		guard !draft.sameServerAndSwitches(as: settings) else { return }
		MenuLog.write("Settings closed without saving: \(draft.logSummary { logName($0, in: draft) })"
			+ " (saved: \(settings.logSummary { logName($0, in: settings) }))")
	}

	/// back to what is saved, and a failed save's message with it, in the window and in the menu
	/// panel; a switch-on error in lastError stays (/code-review 2026-10-12 (2), finding 4)
	func revert() {
		draft = settings
		heldNote = [:]
		clearSaveError()
	}

	func clearSaveError() {
		if saveError != nil, lastError == saveError { lastError = nil }
		saveError = nil
	}
}

struct MenuView: View {
	@Bindable var model: PlayerModel
	@Environment(\.openWindow) private var openWindow

	var body: some View {
		VStack(alignment: .leading, spacing: 10) {
			HStack {
				Text("LyrionPlay").font(.headline)
				Spacer()
				Toggle("Player", isOn: Binding(get: { model.isOn }, set: { model.setOn($0) }))
					.toggleStyle(.switch)
					.labelsHidden()
					.disabled(model.busy)
			}
			if !model.isOn {
				Text("The player is off.").foregroundStyle(.secondary)
			} else if !model.agentAlive {
				Text("Starting…").foregroundStyle(.secondary)
			} else if let status = model.status {
				if let problem = status.problem {
					Label(problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange).font(.callout)
				}
				if status.players.isEmpty {
					Text("No player is on: switch one on in Settings.").foregroundStyle(.secondary)
				}
				// one block per player that is on (Simon, 2026-10-12)
				ForEach(status.players, id: \.key) { player in
					VStack(alignment: .leading, spacing: 6) {
						Text(player.name).font(.callout.bold())
						StatusRows(player: player, serverName: status.serverName)
					}
				}
			}
			if let error = model.lastError {
				// whole, on as many lines as it takes: the panel's width cut it to one line ending in "…"
				Text(error).font(.caption).foregroundStyle(.red)
					.fixedSize(horizontal: false, vertical: true)
			}
			Divider()
			HStack {
				Button("Settings…") {
					openWindow(id: "settings")
					NSApp.activate(ignoringOtherApps: true)
				}
				Button("Logs") { NSWorkspace.shared.open(Paths.logs) }
				Button("Diagnostics") { model.runDiagnostics() }
					.disabled(model.diagnosing)
				Spacer()
				Button("Quit") {
					AppDelegate.quitChosen = true
					NSApp.terminate(nil)
				}
				.disabled(model.uninstalling)
			}
			Text("Quit stops the player too. Both start again at login, or when you open LyrionPlay.")
				.font(.caption2)
				.foregroundStyle(.secondary)
			HStack(spacing: 4) {
				Text("Version \(AppVersion.version)")
					.help("Build \(AppVersion.build)")
					.foregroundStyle(.secondary)
				Text("·").foregroundStyle(.secondary).accessibilityHidden(true)
				// Sparkle's window: the newer version with Install, Skip and Remind Me Later, or "up to date"
				Button(Updates.shared.available.map { "\($0) available" } ?? "Check for Updates") {
					Updates.shared.check()
				}
				.buttonStyle(.link)
			}
			.font(.caption2)
		}
		.padding(14)
		.frame(width: 330)
	}
}

struct StatusRows: View {
	let player: PlayerStatus
	let serverName: String?

	var body: some View {
		VStack(alignment: .leading, spacing: 6) {
			if let line = player.serverLine(serverName: serverName) {
				Label(line, systemImage: player.connected ? "checkmark.circle.fill" : "circle.dashed")
			}
			if let device = player.deviceName {
				Label(outputLine(device), systemImage: player.exclusive ? "lock.fill" : "speaker.wave.2")
			}
			if let track = player.nowPlaying, let mode = player.mode, mode != "stop" {
				Label(track, systemImage: mode == "play" ? "play.fill" : "pause.fill")
					.lineLimit(2)
			}
			if let problem = player.problem {
				Label(problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
			}
		}
		.font(.callout)
	}

	private func outputLine(_ device: String) -> String {
		var parts = [device]
		if let dsd = player.dsdRate {
			// DoP: the device runs at the DSD rate / 16 in a 32-bit word, so show the DSD
			parts.append(DeviceCaps.dsd(dsd))
			parts.append("DoP")
		} else {
			if let rate = player.currentRate { parts.append(DeviceCaps.kHz(rate)) }
			if let format = player.currentFormat { parts.append(format) }
		}
		if player.exclusive { parts.append("exclusive") }
		return parts.joined(separator: " · ")
	}
}

/// The Settings window: the players, each with its switch and its cog, then what they share
/// (Simon, 2026-10-12).
struct SettingsView: View {
	@Bindable var model: PlayerModel
	@Environment(\.dismissWindow) private var dismissWindow

	/// a chosen player no longer saved reads as the default it falls back to (NowPlayingChoice.effective)
	private var nowPlayingChoice: Binding<NowPlayingChoice> {
		Binding(get: { model.draft.nowPlaying.effective(in: model.draft) },
				set: { model.draft.nowPlaying = $0 })
	}

	var body: some View {
		Form {
			Section("Players") {
				ForEach(model.rows) { row in
					PlayerRowView(model: model, row: row)
				}
				Text("Each player is its own player in LMS, with its own volume and settings.")
					.font(.caption).foregroundStyle(.secondary)
			}
			Section("Shared") {
				TextField("Server", text: $model.draft.server, prompt: Text("Find automatically"))
				// 0 passes no -C (EngineArguments): the engine opens the device at start and keeps it
				Stepper(model.draft.idleSeconds == 0 ? "Release the device: never"
							: "Release the device after \(model.draft.idleSeconds) s stopped",
						value: $model.draft.idleSeconds, in: 0...600, step: 5)
				Picker("Resampling quality", selection: $model.draft.resampleQuality) {
					Text("Very high").tag("v")
					Text("High").tag("h")
					Text("Medium").tag("m")
				}
				Picker("Log detail", selection: $model.draft.logLevel) {
					Text("Normal").tag("info")
					Text("Debug").tag("debug")
				}
				Picker("Now Playing", selection: nowPlayingChoice) {
					Text("Off").tag(NowPlayingChoice.off)
					Text("Most recently started player").tag(NowPlayingChoice.mostRecent)
					ForEach(NowPlaying.playerKeys(in: model.draft), id: \.self) { key in
						// LMS's name, else the one offered (`defaultName`), as `lmsName` shows it (/code-review 2026-11-23, 4)
						Text(key == PlayerKey.follow ? "Follow the macOS output"
							 : model.lmsNames[key] ?? model.draft.players[key].map { PlayerSettings.defaultName($0.name) } ?? key)
							.tag(NowPlayingChoice.player(key))
					}
				}
			}
			Section {
				Button("Uninstall LyrionPlay…", role: .destructive) { model.askToUninstall() }
					.disabled(model.busy || Updates.shared.pending)
			}
			if model.settingsUnreadable {
				Text("settings.json could not be read, so these are the defaults. Save replaces it; the old file is kept as settings-unreadable.json.")
					.font(.caption).foregroundStyle(.orange)
			}
			if model.removing != nil {
				Text("Removing the player…").font(.caption).foregroundStyle(.secondary)
			} else if let note = model.removeNote {
				Text(note).font(.caption).foregroundStyle(.secondary)
			}
			if let error = model.saveError {
				Text(error).font(.caption).foregroundStyle(.red)
			}
			HStack {
				Spacer()
				Button("Revert") { model.revert() }
				Button("Save") { model.save(model.draft) }
					.keyboardShortcut(.defaultAction)
				// closes only when the save worked, so a failed one keeps the edits on screen
				Button("Save and Close") {
					if model.save(model.draft) { dismissWindow(id: "settings") }
				}
			}
		}
		.formStyle(.grouped)
		.frame(width: 500)
		.confirmationDialog("Uninstall LyrionPlay?", isPresented: $model.confirmUninstall, titleVisibility: .visible) {
			Button("Uninstall", role: .destructive) { model.uninstall() }
		} message: {
			Text("LyrionPlay goes to the Trash, and its player, settings and logs are removed.")
		}
		.alert(model.uninstallError ?? "", isPresented: Binding(get: { model.uninstallError != nil },
																set: { if !$0 { model.uninstallError = nil } })) {
			Button("OK") {}
		}
		.sheet(item: Binding(get: { model.rows.first { $0.key == model.editingPlayer } },
							 set: { model.editingPlayer = $0?.key })) { row in
			PlayerSettingsView(model: model, row: row)
		}
		.onAppear {
			model.clearSaveError() // from an earlier opening
			model.removeNote = nil
			model.settingsOpen = true
			model.loadDevices()
			model.reload()
			model.refresh()
		}
		.onDisappear { model.settingsClosed() }
	}
}

/// One player in the list: its name and device, its switch, and its cog.
struct PlayerRowView: View {
	@Bindable var model: PlayerModel
	let row: PlayerRow

	var body: some View {
		let player = model.draft.player(row.key, device: row.device)
		HStack {
			VStack(alignment: .leading, spacing: 2) {
				Text(row.isFollow ? "Follow the macOS output" : model.lmsName(row))
				Text(subtitle(player)).font(.caption).foregroundStyle(.secondary)
			}
			Spacer()
			Toggle("On", isOn: Binding(
				get: { model.draft.isOn(row.key) },
				set: { on in
					var player = model.draft.forSaving(row.key, device: row.device)
					player.enabled = on
					model.draft.players[row.key] = player
				}))
				.toggleStyle(.switch)
				.labelsHidden()
			Button {
				model.editingPlayer = row.key
			} label: {
				Image(systemName: "gearshape")
			}
			.buttonStyle(.borderless)
			.help("Settings for this player")
		}
	}

	private func subtitle(_ player: PlayerSettings) -> String {
		guard let device = row.device else { return row.isFollow ? "No output device" : "Not connected" }
		return row.isFollow ? "\(model.lmsName(row)), now on \(device.name) (\(device.rateSummary))" : device.rateSummary
	}
}

/// A player's settings, behind its cog: today's per-device settings, for this player.
struct PlayerSettingsView: View {
	@Bindable var model: PlayerModel
	let row: PlayerRow

	var body: some View {
		Form {
			Section(row.isFollow ? "Follow the macOS output" : (row.device?.name ?? model.lmsName(row))) {
				// renamed in LMS only (LMS OWNS THE PLAYER NAME, Simon 2026-10-15)
				LabeledContent("Name", value: model.lmsName(row))
				Text("Rename this player in LMS, in its player settings.")
					.font(.caption).foregroundStyle(.secondary)
				if let device = row.device {
					Toggle("Exclusive mode", isOn: setting(\.exclusive))
					// macOS moves its own output away from a device held exclusively, so the keys move that one
					// (HOG MOVES THE DEFAULT OUTPUT; THE MAC'S VOLUME AND EXCLUSIVE MODE, Simon 2026-10-14)
					Text((model.draft.idleSeconds == 0
						  ? "Other apps cannot use \(device.name) while the player is on: it is never released (Shared)."
						  : "Other apps cannot use \(device.name) while the player is playing.")
						 + " Meanwhile macOS sends its own sound to another output, so the Mac's volume keys don't change \(device.name).")
						.font(.caption).foregroundStyle(.secondary)
					Toggle("DAC accepts DSD over PCM (DoP)", isOn: setting(\.dop))
					Text(dopCaption(device))
						.font(.caption).foregroundStyle(.secondary)
					// only what the device offers (VolumeMode.offered): no device volume without a control,
					// no Fixed on the Mac's own outputs or for *Follow the macOS output*
					Picker("LMS volume", selection: Binding(
						get: { model.draft.player(row.key, device: device).volume },
						set: { model.chooseVolume($0, for: row) })) {
						ForEach(VolumeMode.offered(by: device, follow: row.isFollow), id: \.self) { mode in
							switch mode {
							case .device: Text("Device's own volume").tag(mode)
							case .software: Text("Software (scales the samples)").tag(mode)
							case .fixed: Text("Fixed").tag(mode)
							}
						}
					}
					// the player's "Output level fixed at 100%" in LMS follows this (FixedVolumeSync)
					Text(volumeCaption(device))
						.font(.caption).foregroundStyle(.secondary)
					Stepper("Silence on a rate change: \(model.draft.player(row.key, device: device).rateSwitchDelayMs) ms",
							value: setting(\.rateSwitchDelayMs), in: 0...2000, step: 100)
				} else {
					Text(row.isFollow ? "There is no macOS output to follow." : "Connect it to change its settings.")
						.font(.caption).foregroundStyle(.secondary)
				}
			}
			if !row.isFollow {
				Section {
					Button("Remove This Player…", role: .destructive) { model.confirmRemove = row.key }
						.disabled(model.removing != nil)
					Text("Forgets this player's settings and its player in LMS, so the device can be added fresh. A device still connected is listed again as a new player, switched off.")
						.font(.caption).foregroundStyle(.secondary)
				}
			}
			HStack {
				Spacer()
				Button("Done") { model.editingPlayer = nil }
					.keyboardShortcut(.defaultAction)
			}
		}
		.formStyle(.grouped)
		.frame(width: 460)
		.confirmationDialog("Remove \(model.lmsName(row))?",
							isPresented: Binding(get: { model.confirmRemove == row.key },
												 set: { if !$0 { model.confirmRemove = nil } }),
							titleVisibility: .visible) {
			Button("Remove", role: .destructive) {
				model.confirmRemove = nil
				Task { await model.removePlayer(row) }
			}
		} message: {
			Text("Its settings, its identity and its player in LMS are removed. This cannot be undone.")
		}
	}

	/// Under the DoP switch. DoP plays at full scale whatever LMS's level (upstream output.c: the gain
	/// is FIXED_ONE for any output that is not PCM), so where LMS's volume scales the samples (software)
	/// the slider does nothing to DSD sent as DoP (Simon, 2026-10-14: "you can still control the volume
	/// but it doesnt do anything at all"). The device's own volume and Fixed are not affected.
	private func dopCaption(_ device: DeviceCaps) -> String {
		let player = model.draft.player(row.key, device: device)
		let caption = "Off: DSD is converted to PCM in the player, so it still plays."
		guard player.dop, player.volume.scalesSamples else { return caption }
		return caption + " DSD sent as DoP always plays at full level: the LMS slider doesn't change it. Use the DAC's own volume."
	}

	/// Under "LMS volume". The Mac's volume keys change only the macOS output's level, in every mode
	/// (LyrionPlay never sees a key), so where they work is said for any device with a volume control;
	/// not under Fixed, where it would confuse (Simon, 2026-10-12). Fixed warns that it is louder only
	/// when the saved mode scales the samples (software volume, VolumeMode.scalesSamples): from the
	/// device's own volume it holds the level LMS had.
	private func volumeCaption(_ device: DeviceCaps) -> String {
		// exclusive mode moves the macOS output to another device, so the keys move that one (HOG MOVES
		// THE DEFAULT OUTPUT; Simon, 2026-10-14)
		let keys = " The Mac's volume keys work only when the output is the Mac's built-in speakers or Follow the macOS output, with Exclusive mode off."
		let player = model.draft.player(row.key, device: device)
		switch player.volume {
		case .device: // offered only with a volume control (VolumeMode.offered)
			// "fixed" is never said here: nothing is fixed in these modes (Simon, 2026-10-12)
			return "The LMS volume slider sets \(device.name)'s own volume." + keys
		case .software: // offered only without a volume control (VolumeMode.offered), so no keys note
			return "The LMS volume slider scales the samples; \(device.name)'s own volume stays where it is."
		case .fixed:
			break
		}
		var caption: String
		if device.volume == nil {
			caption = "LMS sends full level; set the volume on \(device.name) or your amplifier."
		} else if let held = player.heldVolume {
			caption = "LMS sends full level; \(device.name) holds LMS volume \(held) (\(String(format: "%.1f", HeldVolume.dB(held))) dB). To change it, choose Device's own volume, set the volume in LMS, then Fixed again."
		} else {
			caption = model.heldNote[row.key]?.text ?? "Choose Fixed again to read the volume LMS has for this player."
		}
		if model.settings.player(row.key, device: device).volume.scalesSamples {
			caption += " From software volume this is louder."
		}
		return caption
	}

	private func setting<T>(_ key: WritableKeyPath<PlayerSettings, T>) -> Binding<T> {
		Binding(
			get: { model.draft.player(row.key, device: row.device)[keyPath: key] },
			set: { value in
				var player = model.draft.forSaving(row.key, device: row.device)
				player[keyPath: key] = value
				model.draft.players[row.key] = player
			})
	}
}

/// The menu bar icon: LyrionPlay.svg (Material's play arrow leading into Lyrion's waveform) as a
/// template image, so macOS colours it for a light or dark menu bar. Dimmed while the player is off.
enum MenuBarIcon {
	static let on = make(alpha: 1)
	static let off = make(alpha: 0.4)

	private static func make(alpha: CGFloat) -> NSImage {
		guard let url = Bundle.main.url(forResource: "LyrionPlay", withExtension: "svg"),
			  let glyph = NSImage(contentsOf: url), glyph.size.height > 0 else {
			return NSImage(systemSymbolName: "play.fill", accessibilityDescription: "LyrionPlay") ?? NSImage()
		}
		let height: CGFloat = 16
		let size = NSSize(width: height * glyph.size.width / glyph.size.height, height: height)
		let image = NSImage(size: size, flipped: false) { rect in
			glyph.draw(in: rect, from: .zero, operation: .sourceOver, fraction: alpha)
			return true
		}
		image.isTemplate = true
		image.accessibilityDescription = "LyrionPlay"
		return image
	}
}
