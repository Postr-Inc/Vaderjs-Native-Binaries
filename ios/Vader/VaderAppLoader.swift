import Foundation
import WebKit

enum VaderAppLoader {
    static func embeddedAppDirectory(in bundle: Bundle = .main) -> URL? {
        guard let resourceURL = bundle.resourceURL else { return nil }
        let appDirectory = resourceURL.appendingPathComponent("App", isDirectory: true)
        let entryPoint = appDirectory.appendingPathComponent("index.html", isDirectory: false)

        guard FileManager.default.fileExists(atPath: entryPoint.path) else {
            return nil
        }

        return appDirectory
    }

    static func loadEmbeddedApp(in webView: WKWebView, bundle: Bundle = .main) {
        guard let appDirectory = embeddedAppDirectory(in: bundle) else {
            webView.loadHTMLString(
                """
                <!doctype html>
                <html lang="en">
                  <head><meta name="viewport" content="width=device-width, initial-scale=1"></head>
                  <body style="font: -apple-system-body; padding: 24px">
                    <h1>VaderJS app not found</h1>
                    <p>The embedded app bundle is missing App/index.html.</p>
                  </body>
                </html>
                """,
                baseURL: nil
            )
            return
        }

        let entryPoint = appDirectory.appendingPathComponent("index.html", isDirectory: false)
        webView.loadFileURL(entryPoint, allowingReadAccessTo: appDirectory)
    }
}
