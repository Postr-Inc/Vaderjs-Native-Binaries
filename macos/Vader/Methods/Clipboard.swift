import Foundation
#if os(macOS)
import AppKit
#elseif os(iOS)
import UIKit
#endif

enum VaderClipboard {
    static func read() -> String {
        #if os(macOS)
        return NSPasteboard.general.string(forType: .string) ?? ""
        #elseif os(iOS)
        return UIPasteboard.general.string ?? ""
        #else
        return ""
        #endif
    }

    static func write(_ text: String) -> Bool {
        #if os(macOS)
        NSPasteboard.general.clearContents()
        return NSPasteboard.general.setString(text, forType: .string)
        #elseif os(iOS)
        UIPasteboard.general.string = text
        return true
        #else
        return false
        #endif
    }
}