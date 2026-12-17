import Foundation

#if os(macOS)
import AppKit
#elseif os(iOS)
import UIKit
#endif

enum VaderAppMethods {
    static func getInfo() -> [String: Any] {
        let info = Bundle.main.infoDictionary ?? [:]
        let name = info["CFBundleDisplayName"] as? String
            ?? info["CFBundleName"] as? String
            ?? "App"
        let version = info["CFBundleShortVersionString"] as? String ?? "1.0.0"
        let build = info["CFBundleVersion"] as? String ?? "1"
        let bundleId = Bundle.main.bundleIdentifier ?? ""
        let description = info["CFBundleGetInfoString"] as? String ?? ""

        return [
            "name": name,
            "version": version,
            "build": build,
            "bundleId": bundleId,
            "description": description
        ]
    }

    static func getPaths() throws -> [String: Any] {
        let fm = FileManager.default
        let base = try fm.url(
            for: .applicationSupportDirectory,
            in: .userDomainMask,
            appropriateFor: nil,
            create: true
        )
        let appData = base.appendingPathComponent("Vader", isDirectory: true)
        try fm.createDirectory(at: appData, withIntermediateDirectories: true)

        let cache = try fm.url(
            for: .cachesDirectory,
            in: .userDomainMask,
            appropriateFor: nil,
            create: true
        )
        let appCache = cache.appendingPathComponent("Vader", isDirectory: true)
        try fm.createDirectory(at: appCache, withIntermediateDirectories: true)

        return [
            "appData": appData.path,
            "appCache": appCache.path,
            "temp": NSTemporaryDirectory(),
            "home": NSHomeDirectory()
        ]
    }

    static func openExternal(_ urlString: String) throws {
        guard let url = URL(string: urlString) else {
            throw VaderNativeError("INVALID_ARGUMENT", "Invalid URL: \(urlString)")
        }
        #if os(macOS)
        if !NSWorkspace.shared.open(url) {
            throw VaderNativeError("OPEN_FAILED", "Could not open URL.")
        }
        #elseif os(iOS)
        UIApplication.shared.open(url, options: [:], completionHandler: nil)
        #endif
    }

    static func revealInFinder(_ path: String) throws {
        #if os(macOS)
        let url = URL(fileURLWithPath: path)
        guard FileManager.default.fileExists(atPath: url.path) else {
            throw VaderNativeError("NOT_FOUND", "File does not exist: \(path)")
        }
        NSWorkspace.shared.activateFileViewerSelecting([url])
        #else
        throw VaderNativeError("NOT_SUPPORTED", "revealInFinder is macOS only.")
        #endif
    }

    static func setWindowTitle(_ title: String) {
        #if os(macOS)
        NSApp.keyWindow?.title = title
        #elseif os(iOS)
        // Window titles aren't exposed the same way on iOS; no-op.
        #endif
    }
}