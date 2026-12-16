import Foundation

#if os(macOS)
import AppKit
#elseif os(iOS)
import UIKit
#endif

enum VaderSystemMethods {
    static func locale() -> String {
        Locale.current.identifier
    }

    static func timezone() -> String {
        TimeZone.current.identifier
    }

    static func screen() -> [String: Any] {
        #if os(macOS)
        let screen = NSScreen.main
        return [
            "width": screen?.frame.width ?? 0,
            "height": screen?.frame.height ?? 0,
            "scale": screen?.backingScaleFactor ?? 1
        ]
        #elseif os(iOS)
        let screen = UIScreen.main
        return [
            "width": screen.bounds.width,
            "height": screen.bounds.height,
            "scale": screen.scale
        ]
        #else
        return ["width": 0, "height": 0, "scale": 1]
        #endif
    }

    static func deviceName() -> String {
        #if os(macOS)
        return Host.current().localizedName ?? "Mac"
        #elseif os(iOS)
        return UIDevice.current.name
        #else
        return "Device"
        #endif
    }

    static func isDarkMode() -> Bool {
        #if os(macOS)
        let appearance = NSApp.effectiveAppearance
        return appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        #elseif os(iOS)
        return UITraitCollection.current.userInterfaceStyle == .dark
        #else
        return false
        #endif
    }

    static func isLowPowerMode() -> Bool {
        ProcessInfo.processInfo.isLowPowerModeEnabled
    }

    static func storage() -> [String: Any] {
        do {
            let url = URL(fileURLWithPath: NSHomeDirectory())
            let values = try url.resourceValues(forKeys: [
                .volumeAvailableCapacityKey,
                .volumeTotalCapacityKey
            ])
            return [
                "free": values.volumeAvailableCapacity ?? 0,
                "total": values.volumeTotalCapacity ?? 0
            ]
        } catch {
            return ["free": 0, "total": 0]
        }
    }
}