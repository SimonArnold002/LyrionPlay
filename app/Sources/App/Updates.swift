import AppKit
import Observation
import PlayerCore
import Sparkle

/// Updates (DEVELOPER ID, NOTARIZED, SPARKLE in the repo ledger): Sparkle checks the appcast once a day
/// (Info.plist SUFeedURL, SUEnableAutomaticChecks) and installs an update only when the user says so.
/// Installing quits the menu, which stops the player first (AppDelegate.applicationShouldTerminate);
/// the new copy starts it again when it opens.
@MainActor @Observable
final class Updates: NSObject, SPUUpdaterDelegate, SPUStandardUserDriverDelegate {
	static let shared = Updates()

	/// the newer version Sparkle found, while there is one: the menu's line
	private(set) var available: String?
	/// an update Sparkle will install when the app quits: its Ready to Install window dismissed (SPUUpdaterDelegate:
	/// Dismiss at stage Installing "is still set to install on application termination"; automatic installs, the only
	/// other way, are off). Uninstall waits for it (CODE-REVIEW 2026-12-13 (4) finding 6). `sessionInProgress` does not
	/// show this (SPUUpdater.h: not while "the installation has been deferred").
	private(set) var installsAtQuit = false
	/// why Uninstall waits for an update, or nil: Sparkle would install one when the app quits, one left to install at
	/// quit (installsAtQuit), or one open or a check under way (`sessionInProgress`, true while "an update is being
	/// shown"; Ready to Install installs "if the application terminates on its own", SPUUserDriver.h; CODE-REVIEW
	/// 2026-12-13 (5) finding 2), said as it is (Uninstall.updateRefusal, (6) finding 3). Sparkle does not say
	/// `sessionInProgress` can be observed: read when the Settings window draws, and again when Uninstall is chosen.
	var uninstallWait: String? {
		Uninstall.updateRefusal(installsAtQuit: installsAtQuit, sessionInProgress: controller?.updater.sessionInProgress == true,
								updateFound: available != nil)
	}
	var pending: Bool { uninstallWait != nil }
	/// set when Sparkle quits the menu to install, so the quit is logged as that
	@ObservationIgnored private(set) var installing = false
	@ObservationIgnored private var controller: SPUStandardUpdaterController?
	/// an outage: when the hourly try after a scheduled check the network failed was armed (UpdateRetry)
	@ObservationIgnored private var retryArmed: Date?
	/// fires when the try is due if the Mac stays awake; the wake check covers a Mac that sleeps
	@ObservationIgnored private var retryTimer: Timer?

	func start() {
		guard controller == nil else { return }
		// The menu app keeps no cookies. Sparkle's requests use URLSession's default session and so the app's cookie
		// store, where GitHub set its year-long `_octo` visitor ID, sent with every later check; an update check sends
		// nothing that tells one Mac from another (§A2 UPDATE NOTICE: no cookies; CODE-REVIEW 2026-12-13 (3) finding
		// 1). Refusing them stops both storing and sending (measured 2026-12-13); LMS sets none (measured).
		HTTPCookieStorage.shared.cookieAcceptPolicy = .never
		HTTPCookieStorage.shared.removeCookies(since: .distantPast)
		_ = NSWorkspace.shared.notificationCenter.addObserver(forName: NSWorkspace.didWakeNotification, object: nil,
														  queue: .main) { [weak self] _ in
			MainActor.assumeIsolated { self?.retryIfDue() }
		}
		controller = SPUStandardUpdaterController(startingUpdater: true, updaterDelegate: self, userDriverDelegate: self)
		// Sparkle's requests (the appcast, the update) carry a fixed language, not the user's own list, as the
		// update notice's did (§A2 UPDATE NOTICE; CODE-REVIEW 2026-12-13 finding 3)
		controller?.updater.httpHeaders = ["Accept-Language": "en"]
	}

	/// the menu's "Check for Updates" and "… available": Sparkle's own window, in front
	func check() {
		NSApp.activate(ignoringOtherApps: true)
		controller?.checkForUpdates(nil)
	}

	// MARK: SPUUpdaterDelegate
	// Each is pinned to Sparkle's Objective-C selector: an optional protocol method whose Swift name does not match
	// compiles, and Sparkle never calls it.

	@objc(updater:didFindValidUpdate:)
	nonisolated func updater(_ updater: SPUUpdater, didFindValidUpdate item: SUAppcastItem) {
		MainActor.assumeIsolated { available = item.displayVersionString }
	}

	@objc(updaterDidNotFindUpdate:)
	nonisolated func updaterDidNotFindUpdate(_ updater: SPUUpdater) {
		MainActor.assumeIsolated { available = nil }
	}

	/// a skipped version leaves the menu at once; Sparkle offers it again only when the user checks
	/// (CODE-REVIEW 2026-12-13 finding 6)
	@objc(updater:userDidMakeChoice:forUpdate:state:)
	nonisolated func updater(_ updater: SPUUpdater, userDidMake choice: SPUUserUpdateChoice, forUpdate item: SUAppcastItem,
							 state: SPUUserUpdateState) {
		let deferred = choice == .dismiss && state.stage == .installing
		MainActor.assumeIsolated {
			if deferred { installsAtQuit = true }
			// Skip at stage Installing "cancels the current update that has begun installing" (SPUUserDriver.h):
			// nothing is left to install at quit (CODE-REVIEW 2026-12-13 (5) finding 4)
			if choice == .skip {
				available = nil
				installsAtQuit = false
			}
		}
	}

	@objc(updater:willInstallUpdate:)
	nonisolated func updater(_ updater: SPUUpdater, willInstallUpdate item: SUAppcastItem) {
		MainActor.assumeIsolated {
			installing = true
			MenuLog.write("installing LyrionPlay \(item.displayVersionString) (build \(item.versionString))")
		}
	}

	@objc(updaterWillRelaunchApplication:)
	nonisolated func updaterWillRelaunchApplication(_ updater: SPUUpdater) {
		MainActor.assumeIsolated { installing = true }
	}

	/// every check's end. Only a scheduled check counts (Sparkle's daily one, or the retry): the network failed, so
	/// it is tried again in an hour, logged once per outage; or it got an answer (an update, none, even a 404), which
	/// ends the outage. A check the user started shows Sparkle's own result, and may have been cancelled: it leaves
	/// the retries as they are (CODE-REVIEW 2026-12-13 (3) finding 7).
	@objc(updater:didFinishUpdateCycleForUpdateCheck:error:)
	nonisolated func updater(_ updater: SPUUpdater, didFinishUpdateCycleFor updateCheck: SPUUpdateCheck, error: Error?) {
		MainActor.assumeIsolated { finished(updateCheck, error: error) }
	}

	private func finished(_ check: SPUUpdateCheck, error: Error?) {
		guard check == .updatesInBackground else { return }
		guard UpdateRetry.isNetworkFailure(error) else {
			if retryArmed != nil { MenuLog.write("update check answered again") }
			retryArmed = nil
			retryTimer?.invalidate()
			retryTimer = nil
			return
		}
		if retryArmed == nil, let error {
			MenuLog.write("update check failed: \(ErrorText.chain(error)); checking again every hour until it answers")
		}
		retryArmed = Date()
		scheduleRetryTimer()
	}

	/// the timer for the rest of the hour by the clock (a Timer counts only the time the Mac is awake)
	private func scheduleRetryTimer() {
		retryTimer?.invalidate()
		guard let armed = retryArmed else { retryTimer = nil; return }
		let left = max(1, armed.addingTimeInterval(UpdateRetry.interval).timeIntervalSinceNow)
		retryTimer = Timer.scheduledTimer(withTimeInterval: left, repeats: false) { [weak self] _ in
			MainActor.assumeIsolated { self?.retryIfDue() }
		}
	}

	/// at the timer and at every wake: the try, once an hour has passed by the clock; otherwise the timer is set
	/// again for what is left. The outage stays open (retryArmed) until a check ends (finished).
	private func retryIfDue() {
		guard let armed = retryArmed else { return }
		guard UpdateRetry.isDue(armedAt: armed, now: Date()) else { scheduleRetryTimer(); return }
		// armed again first: Sparkle ignores the call while its own window is open, and then no check ends
		retryArmed = Date()
		scheduleRetryTimer()
		controller?.updater.checkForUpdatesInBackground()
	}

	// MARK: SPUStandardUserDriverDelegate

	/// a menu bar app has no Dock icon to badge: a scheduled check that finds an update shows Sparkle's
	/// window at once (SPUStandardUserDriver: in front, focused only just after launch), and the menu's line
	/// stays until it is installed, skipped, or none is newer
	@objc(supportsGentleScheduledUpdateReminders)
	nonisolated var supportsGentleScheduledUpdateReminders: Bool { true }
}
