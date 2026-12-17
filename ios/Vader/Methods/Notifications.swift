import Foundation
import UserNotifications

enum VaderNotifications {
    static func requestPermission() throws -> Bool {
        let center = UNUserNotificationCenter.current()
        let semaphore = DispatchSemaphore(value: 0)
        var granted = false

        center.requestAuthorization(options: [.alert, .sound, .badge]) { ok, _ in
            granted = ok
            semaphore.signal()
        }

        _ = semaphore.wait(timeout: .now() + 5)
        return granted
    }

    static func schedule(title: String, body: String, delaySeconds: Double = 1) throws {
        let center = UNUserNotificationCenter.current()
        let content = UNMutableNotificationContent()
        content.title = title
        content.body = body
        content.sound = .default

        let trigger = UNTimeIntervalNotificationTrigger(
            timeInterval: max(0.1, delaySeconds),
            repeats: false
        )

        let request = UNNotificationRequest(
            identifier: UUID().uuidString,
            content: content,
            trigger: trigger
        )

        let semaphore = DispatchSemaphore(value: 0)
        var errorResult: Error?

        center.add(request) { error in
            errorResult = error
            semaphore.signal()
        }

        _ = semaphore.wait(timeout: .now() + 5)

        if let errorResult {
            throw VaderNativeError(
                "NOTIFICATION_ERROR",
                errorResult.localizedDescription
            )
        }
    }
}