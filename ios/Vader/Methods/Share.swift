import Foundation

#if os(macOS)
import AppKit
#elseif os(iOS)
import UIKit
#endif

enum VaderShare {
    static func text(_ text: String, title: String? = nil) throws {
        #if os(macOS)
        guard let window = NSApp.keyWindow ?? NSApp.mainWindow else {
            throw VaderNativeError("NO_WINDOW", "No active window to present share sheet.")
        }
        let picker = NSSharingServicePicker(items: [text])
        picker.show(relativeTo: .zero, of: window.contentView!, preferredEdge: .minY)
        #elseif os(iOS)
        guard let scene = UIApplication.shared.connectedScenes.first as? UIWindowScene,
              let root = scene.windows.first?.rootViewController
        else {
            throw VaderNativeError("NO_WINDOW", "No active view controller for sharing.")
        }
        let controller = UIActivityViewController(activityItems: [text], applicationActivities: nil)
        root.present(controller, animated: true)
        #else
        throw VaderNativeError("NOT_SUPPORTED", "Share is not supported.")
        #endif
    }
}