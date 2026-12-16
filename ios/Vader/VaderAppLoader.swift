import Foundation
import WebKit

enum VaderAppLoader {

    private static let devServerURLKey = "VADER_DEV_SERVER_URL"
    private static let devModeKey = "VADER_DEV_MODE"

   static func developmentServerURL(
    in bundle: Bundle = .main
) -> URL? {
    guard let info = bundle.infoDictionary else {
        print("VaderJS: Missing bundle Info.plist")
        return nil
    }

    let rawMode = info[devModeKey]

    print("VaderJS: Dev mode raw value: \(String(describing: rawMode))")
    print("VaderJS: Bundle: \(bundle.bundleURL.path)")

    let devMode = (rawMode as? NSNumber)?.boolValue ?? false

    guard devMode else {
        print("VaderJS: Development mode disabled")
        return nil
    }

    guard
        let rawURL = info[devServerURLKey] as? String,
        let url = URL(string: rawURL),
        let scheme = url.scheme?.lowercased(),
        ["http", "https"].contains(scheme),
        url.host != nil
    else {
        print("VaderJS: Invalid development server URL")
        return nil
    }

    print("VaderJS: Development mode enabled: \(url)")
    return url
}

    static func embeddedAppDirectory(
        in bundle: Bundle = .main
    ) -> URL? {
        guard let resourceURL = bundle.resourceURL else {
            return nil
        }

        let appDirectory = resourceURL.appendingPathComponent(
            "App",
            isDirectory: true
        )

        let entryPoint = appDirectory.appendingPathComponent(
            "index.html"
        )

        guard FileManager.default.fileExists(
            atPath: entryPoint.path
        ) else {
            return nil
        }

        return appDirectory
    }

    static func loadApp(
        in webView: WKWebView,
        bundle: Bundle = .main
    ) {

        // --------------------------------
        // Development mode
        // --------------------------------

        if let devURL = developmentServerURL(in: bundle) {
            print("VaderJS: Loading development server: \(devURL)")

            webView.load(URLRequest(url: devURL))
            return
        }

        // --------------------------------
        // Production mode
        // --------------------------------

        loadEmbeddedApp(in: webView, bundle: bundle)
    }

    static func loadEmbeddedApp(
        in webView: WKWebView,
        bundle: Bundle = .main
    ) {
        guard let appDirectory = embeddedAppDirectory(in: bundle) else {
            showError(
                in: webView,
                title: "VaderJS app not found",
                message: "The embedded app bundle is missing App/index.html."
            )
            return
        }

        let entryPoint = appDirectory.appendingPathComponent("index.html")

        webView.loadFileURL(
            entryPoint,
            allowingReadAccessTo: appDirectory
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
              <head>
                <meta name="viewport" content="width=device-width, initial-scale=1">
              </head>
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
