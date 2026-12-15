import Foundation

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

    func dispatch(command: String, args: [String: Any]) throws -> Any {
        switch command {
        case "system.platform":
            return "ios"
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
        case "paths.appData":
            return try directory(.applicationSupportDirectory, name: "Vader")
        case "paths.appConfig":
            return try directory(.libraryDirectory, name: "Preferences/Vader")
        case "paths.appCache":
            return try directory(.cachesDirectory, name: "Vader")
        case "paths.temp":
            return NSTemporaryDirectory()
        case "paths.home":
            return NSHomeDirectory()
        case "paths.cwd":
            return Bundle.main.bundlePath
        case "fs.exists":
            let url = try resolve(pathArgument(args, key: "path"))
            return fileManager.fileExists(atPath: url.path)
        case "fs.listDir":
            let url = try resolve(pathArgument(args, key: "path"))
            return try fileManager.contentsOfDirectory(atPath: url.path)
        case "fs.mkdir":
            let url = try resolve(pathArgument(args, key: "path"))
            try fileManager.createDirectory(at: url, withIntermediateDirectories: true)
            return true
        case "fs.readFile":
            let url = try resolve(pathArgument(args, key: "path"))
            return try String(contentsOf: url, encoding: .utf8)
        case "fs.writeFile":
            let url = try resolve(pathArgument(args, key: "path"))
            guard let content = args["content"] as? String else {
                throw VaderNativeError("INVALID_ARGUMENT", "Expected a string content argument.")
            }
            try fileManager.createDirectory(
                at: url.deletingLastPathComponent(),
                withIntermediateDirectories: true
            )
            try content.write(to: url, atomically: true, encoding: .utf8)
            return true
        case "fs.remove":
            let url = try resolve(pathArgument(args, key: "path"))
            try fileManager.removeItem(at: url)
            return true
        case "fs.rename":
            let source = try resolve(pathArgument(args, key: "path"))
            let destination = try resolve(pathArgument(args, key: "newPath"))
            try fileManager.moveItem(at: source, to: destination)
            return true
        case "fs.copy":
            let source = try resolve(pathArgument(args, key: "path"))
            let destination = try resolve(pathArgument(args, key: "newPath"))
            try fileManager.copyItem(at: source, to: destination)
            return true
        case "fs.stat":
            let url = try resolve(pathArgument(args, key: "path"))
            let attributes = try fileManager.attributesOfItem(atPath: url.path)
            return [
                "size": (attributes[.size] as? NSNumber)?.intValue ?? 0,
                "isDirectory": (attributes[.type] as? FileAttributeType) == .typeDirectory,
                "modifiedAt": (attributes[.modificationDate] as? Date).map {
                    ISO8601DateFormatter().string(from: $0)
                } ?? ""
            ]
        default:
            throw VaderNativeError(
                "NOT_IMPLEMENTED",
                "The iOS native command '\(command)' is not implemented yet."
            )
        }
    }

    private func pathArgument(_ args: [String: Any], key: String) throws -> String {
        guard let path = args[key] as? String, !path.isEmpty else {
            throw VaderNativeError("INVALID_ARGUMENT", "Expected a non-empty '\(key)' path.")
        }
        return path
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
        let url = base.appendingPathComponent(name, isDirectory: true)
        try fileManager.createDirectory(at: url, withIntermediateDirectories: true)
        return url.path
    }

    private func resolve(_ path: String) throws -> URL {
        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true).standardizedFileURL
        let candidate: URL

        if path.hasPrefix("/") {
            candidate = URL(fileURLWithPath: path).standardizedFileURL
        } else {
            let dataDirectory = try URL(
                fileURLWithPath: directory(.applicationSupportDirectory, name: "Vader"),
                isDirectory: true
            )
            candidate = dataDirectory.appendingPathComponent(path).standardizedFileURL
        }

        // Resolve existing symbolic links before enforcing the container boundary.
        // This also resolves symlinked parent directories when the final file does not exist yet.
        let resolvedHome = home.resolvingSymlinksInPath().standardizedFileURL.path
        let resolvedPath = candidate.resolvingSymlinksInPath().standardizedFileURL.path
        guard resolvedPath == resolvedHome || resolvedPath.hasPrefix(resolvedHome + "/") else {
            throw VaderNativeError("PATH_OUTSIDE_SANDBOX", "iOS file access is restricted to the app container.")
        }
        return candidate
    }
}
