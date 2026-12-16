import Foundation
import SystemConfiguration

#if os(iOS)
import Network
#endif

enum VaderNetwork {
    static func getInfo() -> [String: Any] {
        #if os(iOS)
        return getIOSInfo()
        #elseif os(macOS)
        return getMacOSInfo()
        #else
        return ["isConnected": false, "type": "unknown", "isExpensive": false, "isConstrained": false, "timestamp": ISO8601DateFormatter().string(from: Date())]
        #endif
    }

    #if os(macOS)
    private static func getMacOSInfo() -> [String: Any] {
        var isConnected = false
        if let reachability = SCNetworkReachabilityCreateWithName(nil, "apple.com") {
            var flags = SCNetworkReachabilityFlags()
            if SCNetworkReachabilityGetFlags(reachability, &flags) {
                isConnected = flags.contains(.reachable) && !flags.contains(.connectionRequired)
            }
        }
        return [
            "isConnected": isConnected,
            "type": isConnected ? "wifi_or_ethernet" : "none",
            "isExpensive": false,
            "isConstrained": false,
            "timestamp": ISO8601DateFormatter().string(from: Date())
        ]
    }
    #endif

    #if os(iOS)
    private static func getIOSInfo() -> [String: Any] {
        let monitor = NWPathMonitor()
        let semaphore = DispatchSemaphore(value: 0)
        var result: [String: Any] = [
            "isConnected": false,
            "type": "none",
            "isExpensive": false,
            "isConstrained": false,
            "timestamp": ISO8601DateFormatter().string(from: Date())
        ]

        monitor.pathUpdateHandler = { path in
            let connected = path.status == .satisfied
            var type = "unknown"
            if path.usesInterfaceType(.wifi) { type = "wifi" }
            else if path.usesInterfaceType(.cellular) { type = "cellular" }
            else if path.usesInterfaceType(.wiredEthernet) { type = "ethernet" }
            else if !connected { type = "none" }

            result["isConnected"] = connected
            result["type"] = type
            result["isExpensive"] = path.isExpensive
            result["isConstrained"] = path.isConstrained
            semaphore.signal()
        }

        monitor.start(queue: DispatchQueue.global(qos: .background))
        _ = semaphore.wait(timeout: .now() + 1.0)
        monitor.cancel()

        return result
    }
    #endif
}