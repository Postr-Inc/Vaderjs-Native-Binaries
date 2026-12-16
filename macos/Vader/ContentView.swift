import SwiftUI
import AppKit
import WebKit

struct ContentView: View {
    var body: some View {
        VaderWebView()
            .frame(minWidth: 700, minHeight: 500)
    }
}

// MARK: - JavaScript Diagnostics

private final class VaderDebugHandler: NSObject, WKScriptMessageHandler {
    func userContentController(
        _ userContentController: WKUserContentController,
        didReceive message: WKScriptMessage
    ) {
        NSLog("[VaderJS JavaScript] %@", "\(message.body)")
    }
}

// MARK: - WebView Diagnostics

private final class VaderWebViewCoordinator: NSObject, WKNavigationDelegate {

    func webView(
        _ webView: WKWebView,
        didStartProvisionalNavigation navigation: WKNavigation!
    ) {
        NSLog("VaderJS: Navigation started")
        NSLog("URL: \(webView.url?.absoluteString ?? "unknown")")
    }

    func webView(
        _ webView: WKWebView,
        didFinish navigation: WKNavigation!
    ) {
        NSLog("VaderJS: Navigation finished")
        NSLog("URL: \(webView.url?.absoluteString ?? "unknown")")

        webView.evaluateJavaScript("""
            ({
                readyState: document.readyState,
                title: document.title,
                url: location.href,
                body: document.body?.innerText,
                appElement: !!document.getElementById("app"),
                scripts: Array.from(document.scripts).map(s => s.src)
            })
        """) { result, error in
            if let error {
                NSLog("VaderJS: DOM inspection failed: \(error)")
            } else {
                NSLog("VaderJS: DOM inspection: \(result ?? "nil")")
            }
        }
    }

    func webView(
        _ webView: WKWebView,
        didFail navigation: WKNavigation!,
        withError error: Error
    ) {
        NSLog("VaderJS: Navigation failed: \(error)")
    }

    func webView(
        _ webView: WKWebView,
        didFailProvisionalNavigation navigation: WKNavigation!,
        withError error: Error
    ) {
        NSLog("VaderJS: Provisional navigation failed: \(error)")
    }

    func webView(
        _ webView: WKWebView,
        didReceiveServerRedirectForProvisionalNavigation navigation: WKNavigation!
    ) {
        NSLog("VaderJS: Server redirect")
    }

    func webView(
        _ webView: WKWebView,
        decidePolicyFor navigationAction: WKNavigationAction,
        decisionHandler: @escaping (WKNavigationActionPolicy) -> Void
    ) {
        NSLog("VaderJS: Navigation request: \(navigationAction.request.url?.absoluteString ?? "unknown")")
        decisionHandler(.allow)
    }

    func webView(
        _ webView: WKWebView,
        didCommit navigation: WKNavigation!
    ) {
        NSLog("VaderJS: Navigation committed")
    }
}

// MARK: - WebView

private struct VaderWebView: NSViewRepresentable {

    func makeCoordinator() -> VaderWebViewCoordinator {
        VaderWebViewCoordinator()
    }

    func makeNSView(context: Context) -> WKWebView {

        let contentController = WKUserContentController()

        // Native bridge — VaderNativeBridge conforms to WKScriptMessageHandlerWithReply,
        // so it must use the reply-capable registration method.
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

        // JavaScript error reporting — VaderDebugHandler conforms to WKScriptMessageHandler,
        // so it uses the non-reply registration method.
        let debugHandler = VaderDebugHandler()

        contentController.add(
            debugHandler,
            contentWorld: .page,
            name: "vaderDebug"
        )

        let debugScript = """
        (() => {
            function report(type, details) {
                try {
                    window.webkit.messageHandlers.vaderDebug.postMessage({
                        type,
                        details: String(details),
                        url: location.href,
                        timestamp: new Date().toISOString()
                    });
                } catch (_) {}
            }

            window.addEventListener("error", event => {
                report(
                    "JavaScript Error",
                    `${event.message} at ${event.filename}:${event.lineno}:${event.colno}`
                );
            });

            window.addEventListener("unhandledrejection", event => {
                const reason = event.reason;
                report(
                    "Unhandled Promise Rejection",
                    reason?.stack || reason
                );
            });

            console.log("[VaderJS] Debug monitoring initialized");
        })();
        """

        contentController.addUserScript(
            WKUserScript(
                source: debugScript,
                injectionTime: .atDocumentStart,
                forMainFrameOnly: false
            )
        )

        let configuration = WKWebViewConfiguration()
        configuration.userContentController = contentController

        // Embedded app URL scheme
        VaderAppLoader.configure(configuration)

        let webView = WKWebView(
            frame: .zero,
            configuration: configuration
        )

        webView.navigationDelegate = context.coordinator

        webView.underPageBackgroundColor = NSColor(
            calibratedRed: 8.0 / 255.0,
            green: 11.0 / 255.0,
            blue: 18.0 / 255.0,
            alpha: 1.0
        )

        webView.allowsBackForwardNavigationGestures = true

        // Enable Web Inspector (Safari Develop menu / right-click > Inspect Element)
       #if DEBUG
if #available(macOS 13.3, *) {
    webView.isInspectable = true
}
#endif

        NSLog("VaderJS: WKWebView initialized")
        NSLog("VaderJS: JavaScript diagnostics enabled")

        VaderAppLoader.loadApp(in: webView)

        return webView
    }

    func updateNSView(_ nsView: WKWebView, context: Context) {}
}