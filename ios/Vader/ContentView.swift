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

        VaderAppLoader.loadEmbeddedApp(in: webView)
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}
}
