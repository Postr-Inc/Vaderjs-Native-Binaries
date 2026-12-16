
import Foundation
import WebKit
import UniformTypeIdentifiers

private final class VaderURLSchemeHandler: NSObject, WKURLSchemeHandler {
    private let appDirectory: URL

    init(appDirectory: URL) {
        self.appDirectory = appDirectory
    }

    func webView(
        _ webView: WKWebView,
        start urlSchemeTask: WKURLSchemeTask
    ) {
        guard let url = urlSchemeTask.request.url else {
            urlSchemeTask.didFailWithError(
                URLError(.badURL)
            )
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

        let rootPath = appDirectory.standardizedFileURL.path
        let filePath = fileURL.path

        guard filePath.hasPrefix(rootPath + "/"),
              FileManager.default.fileExists(atPath: filePath),
              let data = try? Data(contentsOf: fileURL) else {
            urlSchemeTask.didFailWithError(
                URLError(.fileDoesNotExist)
            )
            return
        }

        let mimeType = UTType(filenameExtension: fileURL.pathExtension)?
            .preferredMIMEType ?? "application/octet-stream"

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
        // No asynchronous operation to cancel.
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
            print("VaderJS: Embedded app directory not found")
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
    }

    static func loadApp(
        in webView: WKWebView,
        bundle: Bundle = .main
    ) {
        if let devURL = developmentServerURL(in: bundle) {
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

        webView.load(
            URLRequest(url: URL(string: "vader://app/index.html")!)
        )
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
            <body style="font: -apple-system-body; padding: 24px">
                <h1>\(title)</h1>
                <p>\(message)</p>
            </body>
            </html>
            """,
            baseURL: nil
        )
    }
}
