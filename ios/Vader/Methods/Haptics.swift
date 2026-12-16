import Foundation
#if os(iOS)
import UIKit
#elseif os(macOS)
import AppKit
#endif

enum VaderHaptics {
    enum Kind: String {
        case light, medium, success, error
    }

    static func trigger(_ kind: Kind) -> Bool {
        #if os(iOS)
        switch kind {
        case .light:
            UIImpactFeedbackGenerator(style: .light).impactOccurred()
        case .medium:
            UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        case .success:
            UINotificationFeedbackGenerator().notificationOccurred(.success)
        case .error:
            UINotificationFeedbackGenerator().notificationOccurred(.error)
        }
        return true
        #elseif os(macOS)
        // macOS has no standard haptic API; on supported Macs
        // NSHapticFeedbackManager can be used for trackpad feedback.
        switch kind {
        case .light:
            NSHapticFeedbackManager.defaultPerformer.perform(.generic, performanceTime: .now)
        case .medium:
            NSHapticFeedbackManager.defaultPerformer.perform(.alignment, performanceTime: .now)
        case .success:
            NSHapticFeedbackManager.defaultPerformer.perform(.levelChange, performanceTime: .now)
        case .error:
            NSHapticFeedbackManager.defaultPerformer.perform(.generic, performanceTime: .now)
        }
        return true
        #else
        return false
        #endif
    }
}