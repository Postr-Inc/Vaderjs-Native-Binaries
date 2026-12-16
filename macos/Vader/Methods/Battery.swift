import Foundation
import IOKit.ps
#if os(iOS)
import UIKit
#endif

struct VaderBatteryInfo {
    let level: Int
    let isCharging: Bool
    let isPluggedIn: Bool
    let state: String
    let isLowPowerMode: Bool
    let timestamp: String
}

enum VaderBattery {
    static func getInfo() throws -> [String: Any] {
        #if os(macOS)
        return try getMacOSInfo()
        #elseif os(iOS)
        return getIOSInfo()
        #else
        throw VaderNativeError("NOT_SUPPORTED", "Battery info is not supported on this platform.")
        #endif
    }

    // MARK: - iOS
    #if os(iOS)
    private static func getIOSInfo() -> [String: Any] {
        let device = UIDevice.current
        device.isBatteryMonitoringEnabled = true

        let levelFloat = device.batteryLevel
        let level = levelFloat < 0 ? -1 : Int((levelFloat * 100).rounded())

        let state: String
        let isCharging: Bool
        let isPluggedIn: Bool

        switch device.batteryState {
        case .charging:
            state = "charging"
            isCharging = true
            isPluggedIn = true
        case .full:
            state = "full"
            isCharging = false
            isPluggedIn = true
        case .unplugged:
            state = "unplugged"
            isCharging = false
            isPluggedIn = false
        default:
            state = "unknown"
            isCharging = false
            isPluggedIn = false
        }

        return [
            "level": level,
            "isCharging": isCharging,
            "isPluggedIn": isPluggedIn,
            "state": state,
            "isLowPowerMode": ProcessInfo.processInfo.isLowPowerModeEnabled,
            "timestamp": ISO8601DateFormatter().string(from: Date())
        ]
    }
    #endif

    // MARK: - macOS
    #if os(macOS)
    private static func getMacOSInfo() throws -> [String: Any] {
        guard let snapshot = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let sources = IOPSCopyPowerSourcesList(snapshot)?.takeRetainedValue() as? [CFTypeRef],
              let source = sources.first,
              let description = IOPSGetPowerSourceDescription(snapshot, source)?.takeUnretainedValue() as? [String: Any]
        else {
            // Desktop Mac without a battery
            return [
                "level": -1,
                "isCharging": false,
                "isPluggedIn": true,
                "state": "no_battery",
                "isLowPowerMode": ProcessInfo.processInfo.isLowPowerModeEnabled,
                "timestamp": ISO8601DateFormatter().string(from: Date())
            ]
        }

        let currentCapacity = description[kIOPSCurrentCapacityKey] as? Int ?? -1
        let maxCapacity = description[kIOPSMaxCapacityKey] as? Int ?? 100
        let level = maxCapacity > 0 ? Int((Double(currentCapacity) / Double(maxCapacity) * 100.0).rounded()) : -1

        let isCharging = (description[kIOPSIsChargingKey] as? Bool) ?? false
        let powerSource = (description[kIOPSPowerSourceStateKey] as? String) ?? ""
        let isPluggedIn = powerSource == kIOPSACPowerValue

        let state: String
        if isCharging {
            state = "charging"
        } else if isPluggedIn {
            state = "full"
        } else {
            state = "unplugged"
        }

        return [
            "level": level,
            "isCharging": isCharging,
            "isPluggedIn": isPluggedIn,
            "state": state,
            "isLowPowerMode": ProcessInfo.processInfo.isLowPowerModeEnabled,
            "timestamp": ISO8601DateFormatter().string(from: Date())
        ]
    }
    #endif
}