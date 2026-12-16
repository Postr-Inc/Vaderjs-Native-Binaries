import Foundation
import WebKit

private final class VaderURLSchemeHandler: NSObject, WKURLSchemeHandler {
    private let appDirectory: URL
    private let rootPath: String

    init(appDirectory: URL) {
        let resolved = appDirectory
            .standardizedFileURL
            .resolvingSymlinksInPath()

        self.appDirectory = resolved
        self.rootPath = resolved.path
    }

    func webView(
        _ webView: WKWebView,
        start urlSchemeTask: WKURLSchemeTask
    ) {
        guard let url = urlSchemeTask.request.url else {
            urlSchemeTask.didFailWithError(URLError(.badURL))
            return
        }

        let relativePath = url.path
            .trimmingCharacters(in: CharacterSet(charactersIn: "/"))

        let requestedFile = relativePath.isEmpty
            ? "index.html"
            : relativePath

        let fileURL = appDirectory
            .appendingPathComponent(requestedFile)
            .standardizedFileURL
            .resolvingSymlinksInPath()

        let filePath = fileURL.path

        guard filePath.hasPrefix(rootPath + "/"),
              FileManager.default.fileExists(atPath: filePath),
              let data = try? Data(contentsOf: fileURL) else {
            NSLog("VaderJS scheme: 404 \(url.absoluteString) -> \(filePath)")
            urlSchemeTask.didFailWithError(URLError(.fileDoesNotExist))
            return
        }

        let mimeType = Self.mimeType(for: fileURL.pathExtension)

        NSLog("VaderJS scheme: 200 \(url.absoluteString) [\(mimeType), \(data.count) bytes]")

        let response = URLResponse(
            url: url,
            mimeType: mimeType,
            expectedContentLength: data.count,
            textEncodingName: "utf-8"
        )

        urlSchemeTask.didReceive(response)
        urlSchemeTask.didReceive(data)
        urlSchemeTask.didFinish()
    }

    func webView(
        _ webView: WKWebView,
        stop urlSchemeTask: WKURLSchemeTask
    ) {
        NSLog("VaderJS scheme: STOPPED \(urlSchemeTask.request.url?.absoluteString ?? "?")")
    }

    private static func mimeType(for pathExtension: String) -> String {
        switch pathExtension.lowercased() {
        case "html", "htm": return "text/html"
        case "js", "mjs": return "application/javascript"
        case "css": return "text/css"
        case "json": return "application/json"
        case "svg": return "image/svg+xml"
        case "png": return "image/png"
        case "jpg", "jpeg": return "image/jpeg"
        case "gif": return "image/gif"
        case "webp": return "image/webp"
        case "ico": return "image/x-icon"
        case "woff": return "font/woff"
        case "woff2": return "font/woff2"
        case "ttf": return "font/ttf"
        case "otf": return "font/otf"
        case "wasm": return "application/wasm"
        case "map": return "application/json"
        case "txt": return "text/plain"
        case "xml": return "application/xml"
        default: return "application/octet-stream"
        }
    }
}

enum VaderAppLoader {
    private static let devServerURLKey = "VADER_DEV_SERVER_URL"
    private static let devModeKey = "VADER_DEV_MODE"

    private static var schemeHandler: VaderURLSchemeHandler?

    static func developmentServerURL(
        in bundle: Bundle = .main
    ) -> URL? {
        guard let info = bundle.infoDictionary else {
            return nil
        }

        let devMode = (info[devModeKey] as? NSNumber)?.boolValue ?? false

        guard devMode,
              let rawURL = info[devServerURLKey] as? String,
              let url = URL(string: rawURL),
              ["http", "https"].contains(url.scheme?.lowercased() ?? ""),
              url.host != nil else {
            return nil
        }

        return url
    }

    static func embeddedAppDirectory(
        in bundle: Bundle = .main
    ) -> URL? {
        guard let resourceURL = bundle.resourceURL else {
            return nil
        }

        let directory = resourceURL.appendingPathComponent(
            "App",
            isDirectory: true
        )

        let index = directory.appendingPathComponent("index.html")

        return FileManager.default.fileExists(atPath: index.path)
            ? directory
            : nil
    }

    static func configure(
        _ configuration: WKWebViewConfiguration,
        bundle: Bundle = .main
    ) {
        guard let appDirectory = embeddedAppDirectory(in: bundle) else {
            NSLog("VaderJS: Embedded app directory not found")
            return
        }

        let handler = VaderURLSchemeHandler(
            appDirectory: appDirectory
        )

        schemeHandler = handler

        configuration.setURLSchemeHandler(
            handler,
            forURLScheme: "vader"
        )

        NSLog("VaderJS: Scheme handler configured for vader:// -> \(appDirectory.path)")
    }

    static func loadApp(
        in webView: WKWebView,
        bundle: Bundle = .main
    ) {
        if let devURL = developmentServerURL(in: bundle) {
            NSLog("VaderJS: Loading dev server \(devURL.absoluteString)")
            webView.load(URLRequest(url: devURL))
            return
        }

        guard embeddedAppDirectory(in: bundle) != nil else {
            showError(
                in: webView,
                title: "VaderJS app not found",
                message: "The embedded app bundle is missing App/index.html."
            )
            return
        }

        let startURL = URL(string: "vader://app/index.html")!
        NSLog("VaderJS: Loading \(startURL.absoluteString)")
        webView.load(URLRequest(url: startURL))
    }

    private static func showError(
        in webView: WKWebView,
        title: String,
        message: String
    ) {
        webView.loadHTMLString(
            """
            <!doctype html>
            <html lang="en">
            <body style="font: -apple-system-body; padding: 24px; background: #080b12; color: #e6e6e6">
                <h1>\(title)</h1>
                <p>\(message)</p>
            </body>
            </html>
            """,
            baseURL: nil
        )
    }
}