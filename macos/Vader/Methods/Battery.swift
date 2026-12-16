import Foundation
import IOKit.ps
#if os(iOS)
import UIKit
#endif

enum VaderBattery {
    static func getInfo() -> [String: Any] {
        #if os(macOS)
        return getMacOSInfo()
        #elseif os(iOS)
        return getIOSInfo()
        #else
        return baseInfo()
        #endif
    }

    private static func baseInfo() -> [String: Any] {
        [
            "level": -1,
            "isCharging": false,
            "isPluggedIn": false,
            "state": "unknown",
            "isLowPowerMode": ProcessInfo.processInfo.isLowPowerModeEnabled,
            "timestamp": ISO8601DateFormatter().string(from: Date())
        ]
    }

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
            state = "charging"; isCharging = true; isPluggedIn = true
        case .full:
            state = "full"; isCharging = false; isPluggedIn = true
        case .unplugged:
            state = "unplugged"; isCharging = false; isPluggedIn = false
        default:
            state = "unknown"; isCharging = false; isPluggedIn = false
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

    #if os(macOS)
    private static func getMacOSInfo() -> [String: Any] {
        guard let snapshot = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let sources = IOPSCopyPowerSourcesList(snapshot)?.takeRetainedValue() as? [CFTypeRef],
              let source = sources.first,
              let description = IOPSGetPowerSourceDescription(snapshot, source)?.takeUnretainedValue() as? [String: Any]
        else {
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
        if isCharging { state = "charging" }
        else if isPluggedIn { state = "full" }
        else { state = "unplugged" }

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