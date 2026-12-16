import Foundation
import Security

struct VaderNativeError: Error {
    let code: String
    let message: String

    init(_ code: String, _ message: String) {
        self.code = code
        self.message = message
    }
}

final class VaderNativeDispatcher {
    private let fileManager = FileManager.default

    // MARK: - Command Dispatcher

    func dispatch(
        command: String,
        args: [String: Any]
    ) throws -> Any {
        switch command {

        // MARK: System

        case "system.platform":
            return "macos"

        case "system.arch":
            #if arch(arm64)
            return "arm64"
            #elseif arch(x86_64)
            return "x86_64"
            #else
            return "unknown"
            #endif

        case "system.hostname":
            return ProcessInfo.processInfo.hostName

        case "system.version":
            return ProcessInfo.processInfo.operatingSystemVersionString

        case "system.appId":
            return Bundle.main.bundleIdentifier ?? "com.postrinc.vader"

        case "system.appVersion":
            let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "1.0.0"
            let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "1"
            return "\(version) (\(build))"

        // MARK: System Extras (methods/SystemMethods.swift)

        case "system.locale":
            return VaderSystemMethods.locale()

        case "system.timezone":
            return VaderSystemMethods.timezone()

        case "system.screen":
            return VaderSystemMethods.screen()

        case "system.deviceName":
            return VaderSystemMethods.deviceName()

        case "system.isDarkMode":
            return VaderSystemMethods.isDarkMode()

        case "system.isLowPowerMode":
            return VaderSystemMethods.isLowPowerMode()

        case "system.storage":
            return VaderSystemMethods.storage()

        // MARK: Battery & Network (methods/Battery.swift, methods/Network.swift)

        case "battery.getInfo":
            return VaderBattery.getInfo()

        case "network.getInfo":
            return VaderNetwork.getInfo()

        case "network.type":
            let info = VaderNetwork.getInfo()
            return info["type"] as? String ?? "unknown"

        // MARK: App (methods/AppMethods.swift)

        case "app.getInfo":
            return VaderAppMethods.getInfo()

        case "app.getPaths":
            return try VaderAppMethods.getPaths()

        case "app.openExternal":
            let url = args["url"] as? String ?? ""
            try VaderAppMethods.openExternal(url)
            return true

        case "app.revealInFinder":
            let path = try pathArgument(args, key: "path")
            try VaderAppMethods.revealInFinder(path)
            return true

        case "app.setWindowTitle":
            let title = args["title"] as? String ?? ""
            VaderAppMethods.setWindowTitle(title)
            return true

        // MARK: Clipboard (methods/Clipboard.swift)

        case "clipboard.read":
            return VaderClipboard.read()

        case "clipboard.write":
            let text = args["text"] as? String ?? ""
            return VaderClipboard.write(text)

        // MARK: Haptics (methods/Haptics.swift)

        case "haptics.light":
            return VaderHaptics.trigger(.light)

        case "haptics.medium":
            return VaderHaptics.trigger(.medium)

        case "haptics.success":
            return VaderHaptics.trigger(.success)

        case "haptics.error":
            return VaderHaptics.trigger(.error)

        // MARK: Notifications (methods/Notifications.swift)

        case "notifications.permission":
            return try VaderNotifications.requestPermission()

        case "notifications.schedule":
            let title = args["title"] as? String ?? "Notification"
            let body = args["body"] as? String ?? ""
            let delay = (args["delay"] as? Double) ?? 1
            try VaderNotifications.schedule(title: title, body: body, delaySeconds: delay)
            return true

        // MARK: Share (methods/Share.swift)

        case "share.text":
            let text = args["text"] as? String ?? ""
            let title = args["title"] as? String
            try VaderShare.text(text, title: title)
            return true

        // MARK: Crypto (methods/CryptoMethods.swift)

        case "crypto.randomBytes":
            let count = args["count"] as? Int ?? 32
            return VaderCryptoMethods.randomBytes(count)

        case "crypto.sha256":
            let input = args["input"] as? String ?? ""
            return VaderCryptoMethods.sha256(input)

        // MARK: Paths

        case "paths.appData":
            return try directory(
                .applicationSupportDirectory,
                name: "Vader"
            )

        case "paths.appConfig":
            return try directory(
                .libraryDirectory,
                name: "Preferences/Vader"
            )

        case "paths.appCache":
            return try directory(
                .cachesDirectory,
                name: "Vader"
            )

        case "paths.temp":
            return try temporaryDirectory().path

        case "paths.home":
            return NSHomeDirectory()

        case "paths.cwd":
            return Bundle.main.bundlePath

        // MARK: Filesystem

        case "fs.exists":
            let url = try resolve(pathArgument(args, key: "path"))
            return fileManager.fileExists(atPath: url.path)

        case "fs.listDir":
            let url = try resolve(pathArgument(args, key: "path"))
            return try fileManager.contentsOfDirectory(atPath: url.path)

        case "fs.mkdir":
            let url = try resolve(pathArgument(args, key: "path"))

            try fileManager.createDirectory(
                at: url,
                withIntermediateDirectories: true
            )

            return true

        case "fs.readFile":
            let url = try resolve(pathArgument(args, key: "path"))

            return try String(
                contentsOf: url,
                encoding: .utf8
            )

        case "fs.writeFile":
            let url = try resolve(pathArgument(args, key: "path"))

            guard let content = args["content"] as? String else {
                throw VaderNativeError(
                    "INVALID_ARGUMENT",
                    "Expected a string content argument."
                )
            }

            try fileManager.createDirectory(
                at: url.deletingLastPathComponent(),
                withIntermediateDirectories: true
            )

            try content.write(
                to: url,
                atomically: true,
                encoding: .utf8
            )

            return true

        case "fs.remove", "fs.deleteFile":
            let url = try resolve(pathArgument(args, key: "path"))

            let appData = try appDataDirectory()

            guard url.standardizedFileURL.path !=
                    appData.standardizedFileURL.path else {
                throw VaderNativeError(
                    "INVALID_OPERATION",
                    "Cannot remove the application data root."
                )
            }

            if fileManager.fileExists(atPath: url.path) {
                try fileManager.removeItem(at: url)
            }

            return true

        case "fs.rename":
            let source = try resolve(pathArgument(args, key: "path"))
            let destination = try resolve(pathArgument(args, key: "newPath"))

            try fileManager.moveItem(
                at: source,
                to: destination
            )

            return true

        case "fs.copy":
            let source = try resolve(pathArgument(args, key: "path"))
            let destination = try resolve(pathArgument(args, key: "newPath"))

            try fileManager.copyItem(
                at: source,
                to: destination
            )

            return true

        case "fs.stat":
            let url = try resolve(pathArgument(args, key: "path"))

            let attributes = try fileManager.attributesOfItem(
                atPath: url.path
            )

            return [
                "size": (attributes[.size] as? NSNumber)?.intValue ?? 0,
                "isDirectory": (
                    attributes[.type] as? FileAttributeType
                ) == .typeDirectory,
                "modifiedAt": (
                    attributes[.modificationDate] as? Date
                ).map {
                    ISO8601DateFormatter().string(from: $0)
                } ?? ""
            ]

        // MARK: Secure Storage

        case "secureStore.set":
            guard
                let key = args["key"] as? String,
                !key.isEmpty,
                let value = args["value"]
            else {
                throw VaderNativeError(
                    "INVALID_ARGUMENT",
                    "Expected key and value."
                )
            }

            try secureStoreSet(key: key, value: value)
            return true

        case "secureStore.get":
            let key = try pathArgument(args, key: "key")
            return try secureStoreGet(key: key) ?? NSNull()

        case "secureStore.delete":
            let key = try pathArgument(args, key: "key")
            try secureStoreDelete(key: key)
            return true

        case "secureStore.clear":
            try secureStoreClear()
            return true

        case "secureStore.getAll":
            return try secureStoreGetAll()

        case "secureStore.isAvailable":
            return true

        default:
            throw VaderNativeError(
                "NOT_IMPLEMENTED",
                "The macOS native command '\(command)' is not implemented yet."
            )
        }
    }

    // MARK: - Secure Storage (Keychain)

    private var keychainService: String {
        Bundle.main.bundleIdentifier ?? "com.postrinc.vader"
    }

    private func keychainBaseQuery(
        account: String? = nil
    ) -> [String: Any] {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: keychainService
        ]

        if let account {
            query[kSecAttrAccount as String] = account
        }

        return query
    }

    private func secureStoreSet(
        key: String,
        value: Any
    ) throws {

        guard JSONSerialization.isValidJSONObject(["value": value]) else {
            throw VaderNativeError(
                "INVALID_VALUE",
                "Secure storage values must be JSON serializable."
            )
        }

        let data = try JSONSerialization.data(
            withJSONObject: value,
            options: [.fragmentsAllowed]
        )

        let query = keychainBaseQuery(account: key)

        let attributes: [String: Any] = [
            kSecValueData as String: data
        ]

        let status = SecItemUpdate(
            query as CFDictionary,
            attributes as CFDictionary
        )

        if status == errSecItemNotFound {

            var newItem = query

            attributes.forEach {
                newItem[$0.key] = $0.value
            }

            newItem[kSecAttrAccessible as String] =
                kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly

            let addStatus = SecItemAdd(
                newItem as CFDictionary,
                nil
            )

            guard addStatus == errSecSuccess else {
                throw keychainError(addStatus)
            }

        } else if status != errSecSuccess {
            throw keychainError(status)
        }
    }

    private func secureStoreGet(
        key: String
    ) throws -> Any? {

        var query = keychainBaseQuery(account: key)

        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne

        var result: CFTypeRef?

        let status = SecItemCopyMatching(
            query as CFDictionary,
            &result
        )

        if status == errSecItemNotFound {
            return nil
        }

        guard
            status == errSecSuccess,
            let data = result as? Data
        else {
            throw keychainError(status)
        }

        return try JSONSerialization.jsonObject(
            with: data,
            options: [.fragmentsAllowed]
        )
    }

    private func secureStoreDelete(
        key: String
    ) throws {

        let status = SecItemDelete(
            keychainBaseQuery(account: key) as CFDictionary
        )

        guard
            status == errSecSuccess ||
            status == errSecItemNotFound
        else {
            throw keychainError(status)
        }
    }

    private func secureStoreClear() throws {

        let status = SecItemDelete(
            keychainBaseQuery() as CFDictionary
        )

        guard
            status == errSecSuccess ||
            status == errSecItemNotFound
        else {
            throw keychainError(status)
        }
    }

    private func secureStoreGetAll() throws -> [String: Any] {

        var query = keychainBaseQuery()

        query[kSecReturnAttributes as String] = true
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitAll

        var result: CFTypeRef?

        let status = SecItemCopyMatching(
            query as CFDictionary,
            &result
        )

        if status == errSecItemNotFound {
            return [:]
        }

        guard
            status == errSecSuccess,
            let items = result as? [[String: Any]]
        else {
            throw keychainError(status)
        }

        var output: [String: Any] = [:]

        for item in items {

            guard
                let key = item[kSecAttrAccount as String] as? String,
                let data = item[kSecValueData as String] as? Data
            else {
                continue
            }

            output[key] = try JSONSerialization.jsonObject(
                with: data,
                options: [.fragmentsAllowed]
            )
        }

        return output
    }

    private func keychainError(
        _ status: OSStatus
    ) -> VaderNativeError {

        let message = SecCopyErrorMessageString(
            status,
            nil
        ) as String? ?? "Unknown Keychain error."

        return VaderNativeError(
            "KEYCHAIN_ERROR",
            "\(message) (OSStatus: \(status))"
        )
    }

    // MARK: - Arguments

    private func pathArgument(
        _ args: [String: Any],
        key: String
    ) throws -> String {
        guard let path = args[key] as? String else {
            throw VaderNativeError(
                "INVALID_ARGUMENT",
                "Expected a '\(key)' path."
            )
        }

        return path
    }

    // MARK: - Directories

    private func appDataDirectory() throws -> URL {
        let base = try fileManager.url(
            for: .applicationSupportDirectory,
            in: .userDomainMask,
            appropriateFor: nil,
            create: true
        )

        let url = base.appendingPathComponent(
            "Vader",
            isDirectory: true
        )

        try fileManager.createDirectory(
            at: url,
            withIntermediateDirectories: true
        )

        return url
    }

    private func temporaryDirectory() throws -> URL {
        let url = fileManager.temporaryDirectory
            .appendingPathComponent("Vader", isDirectory: true)

        try fileManager.createDirectory(
            at: url,
            withIntermediateDirectories: true
        )

        return url
    }

    private func directory(
        _ searchPath: FileManager.SearchPathDirectory,
        name: String
    ) throws -> String {
        let base = try fileManager.url(
            for: searchPath,
            in: .userDomainMask,
            appropriateFor: nil,
            create: true
        )

        let url = base.appendingPathComponent(
            name,
            isDirectory: true
        )

        try fileManager.createDirectory(
            at: url,
            withIntermediateDirectories: true
        )

        return url.path
    }

    // MARK: - Secure path resolution

    private func resolve(_ path: String) throws -> URL {
        let candidate: URL

        if path.isEmpty {
            candidate = try appDataDirectory()
        } else if path.hasPrefix("/") {
            candidate = URL(fileURLWithPath: path)
                .standardizedFileURL
        } else {
            candidate = try appDataDirectory()
                .appendingPathComponent(path)
                .standardizedFileURL
        }

        let allowedRoots = [
            try appDataDirectory(),
            try temporaryDirectory()
        ]

        let resolvedPath = candidate
            .resolvingSymlinksInPath()
            .standardizedFileURL
            .path

        let allowed = allowedRoots.contains { root in
            let rootPath = root
                .resolvingSymlinksInPath()
                .standardizedFileURL
                .path

            return resolvedPath == rootPath ||
                resolvedPath.hasPrefix(rootPath + "/")
        }

        guard allowed else {
            throw VaderNativeError(
                "PATH_OUTSIDE_SANDBOX",
                "macOS file access is restricted to Vader's application data and temporary directories."
            )
        }

        return candidate
    }
}