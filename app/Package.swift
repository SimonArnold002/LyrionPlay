// swift-tools-version:6.0
// LyrionPlay: the agent that runs the squeezelite engine, and the menu bar app that controls
// it. scripts/build.sh assembles both, plus engine/squeezelite, into one signed app bundle.
import PackageDescription

let package = Package(
	name: "LyrionPlay",
	platforms: [.macOS(.v14)],
	dependencies: [
		// the menu app's updates (DEVELOPER ID, NOTARIZED, SPARKLE in the repo ledger): Sparkle's own
		// prebuilt framework, pinned to this release; its Package.swift pins the archive's SHA-256
		.package(url: "https://github.com/sparkle-project/Sparkle", exact: "2.10.1"),
	],
	targets: [
		.target(name: "PlayerCore"),
		.executableTarget(name: "Agent", dependencies: ["PlayerCore"]),
		.executableTarget(
			name: "App",
			dependencies: ["PlayerCore", .product(name: "Sparkle", package: "Sparkle")],
			// scripts/build.sh puts Sparkle.framework in the bundle's Contents/Frameworks
			linkerSettings: [.unsafeFlags(["-Xlinker", "-rpath", "-Xlinker", "@executable_path/../Frameworks"])]
		),
		.testTarget(name: "PlayerCoreTests", dependencies: ["PlayerCore"]),
	],
	swiftLanguageModes: [.v5]
)
