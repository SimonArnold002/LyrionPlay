import Foundation

/// Update checks (Sparkle): a scheduled check that failed because the network did (the Mac logged in before its
/// network was up, GitHub not answering) is tried again an hour later, until one answers. Sparkle alone would wait
/// a whole day: it dates a check from its start (SPUUpdater updateLastUpdateCheckDate). The update notice before it
/// retried within the hour (§A2 UPDATE NOTICE; CODE-REVIEW 2026-12-13 (2) finding 4). A server that answered, even
/// with an error (a release without appcast.xml: 404), is not asked again before the next day's check.
public enum UpdateRetry {
	public static let interval: TimeInterval = 3600

	/// a retry armed at `armedAt` is due an hour later by the CLOCK, not by a Timer, which counts only the time the
	/// Mac is awake (measured 2026-11-26, §A2 UPDATE NOTICE); a clock set back before `armedAt` makes it due at once
	/// (CODE-REVIEW 2026-12-13 (3) finding 5)
	public static func isDue(armedAt: Date, now: Date) -> Bool {
		now >= armedAt.addingTimeInterval(interval) || now < armedAt
	}

	/// `error`, or an error it wraps: Sparkle passes a failed load on as its SUDownloadError with the URL-loading
	/// error under NSUnderlyingErrorKey, one or two levels down; an HTTP error status has no URL-loading error in it
	public static func isNetworkFailure(_ error: Error?) -> Bool {
		var current = error.map { $0 as NSError }
		for _ in 0..<8 {
			guard let e = current else { return false }
			if e.domain == NSURLErrorDomain { return true }
			current = e.userInfo[NSUnderlyingErrorKey] as? NSError
		}
		return false
	}
}
