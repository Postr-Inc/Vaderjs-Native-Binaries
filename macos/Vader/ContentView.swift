
import SwiftUI
import AppKit
import WebKit

struct ContentView: View {
    var body: some View {
        VaderWebView()
            .frame(
                minWidth: 700,
                minHeight: 500
            )
    }
}

private struct VaderWebView: NSViewRepresentable {
    func makeNSView(context: Context) -> WKWebView {
        let contentController = WKUserContentController()
        let bridge = VaderNativeBridge()

        contentController.addScriptMessageHandler(
            bridge,
            contentWorld: .page,
            name: "vaderNative"
        )

        contentController.addUserScript(
            WKUserScript(
                source: VaderNativeBridge.javascriptBootstrap,
                injectionTime: .atDocumentStart,
                forMainFrameOnly: true
            )
        )

        let configuration = WKWebViewConfiguration()

        configuration.userContentController = contentController

        // Register embedded application resource handler.
        VaderAppLoader.configure(configuration)

        let webView = WKWebView(
            frame: .zero,
            configuration: configuration
        )

        webView.underPageBackgroundColor = NSColor(
            calibratedRed: 8.0 / 255.0,
            green: 11.0 / 255.0,
            blue: 18.0 / 255.0,
            alpha: 1.0
        )

        webView.allowsBackForwardNavigationGestures = true

        if #available(macOS 13.3, *) {
            webView.isInspectable = true
        }

        VaderAppLoader.loadApp(in: webView)

        return webView
    }

    func updateNSView(
        _ nsView: WKWebView,
        context: Context
    ) {}
}
