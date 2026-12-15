import SwiftUI
import WebKit

struct ContentView: View {
    var body: some View {
        VaderWebView()
            .ignoresSafeArea()
    }
}

private struct VaderWebView: UIViewRepresentable {
    func makeUIView(context: Context) -> WKWebView {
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

        let webView = WKWebView(frame: .zero, configuration: configuration)
        if #available(iOS 16.4, *) {
            webView.isInspectable = true
        }
        webView.loadHTMLString(Self.startPage, baseURL: nil)
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}

    private static let startPage = """
    <!doctype html>
    <html>
      <head>
        <meta name="viewport" content="width=device-width, initial-scale=1">
        <meta charset="utf-8">
        <title>VaderJS iOS</title>
        <style>
          body { font: 16px -apple-system, sans-serif; padding: 32px; background: #101318; color: #f4f6fa; }
          h1 { margin-top: 12vh; }
          pre { white-space: pre-wrap; overflow-wrap: anywhere; background: #202630; padding: 16px; border-radius: 12px; }
        </style>
      </head>
      <body>
        <h1>VaderJS for iOS</h1>
        <p>Native bridge bootstrap loaded.</p>
        <pre id="result">Checking native bridge…</pre>
        <script>
          window.nativeCall("system.platform").then(result => {
            document.getElementById("result").textContent = JSON.stringify(result, null, 2);
          });
        </script>
      </body>
    </html>
    """
}
