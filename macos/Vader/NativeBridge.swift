import Foundation
import WebKit

final class VaderNativeBridge:
    NSObject,
    WKScriptMessageHandlerWithReply {

    static let javascriptBootstrap = """
        window.__VADER_NATIVE_PLATFORM__ = "macos";
        window.__VADER_NATIVE_BOOTSTRAP_LOADED__ = true;

        console.log("[VaderJS] Bootstrap executed");
        console.log("[VaderJS] Platform:", window.__VADER_NATIVE_PLATFORM__);

        (() => {
          if (window.nativeCall) return;

          let nextId = 0;

          window.nativeCall = async (command, args = {}) => {
            const id = String(++nextId);

            try {
              return await window.webkit.messageHandlers.vaderNative.postMessage({
                id,
                command,
                args
              });
            } catch (error) {
              return {
                id,
                ok: false,
                error: {
                  code: "BRIDGE_ERROR",
                  message: String(error)
                }
              };
            }
          };
        })();
        """

    private let dispatcher = VaderNativeDispatcher()

    func userContentController(
        _ userContentController: WKUserContentController,
        didReceive message: WKScriptMessage,
        replyHandler: @escaping (Any?, String?) -> Void
    ) {
        guard
            let request = message.body as? [String: Any],
            let id = request["id"] as? String,
            let command = request["command"] as? String
        else {
            replyHandler([
                "id": UUID().uuidString,
                "ok": false,
                "error": [
                    "code": "INVALID_REQUEST",
                    "message": "Expected an object containing id and command."
                ]
            ], nil)

            return
        }

        let args = request["args"] as? [String: Any] ?? [:]

        do {
            let data = try dispatcher.dispatch(
                command: command,
                args: args
            )

            replyHandler([
                "id": id,
                "ok": true,
                "data": data
            ], nil)

        } catch let error as VaderNativeError {
            replyHandler([
                "id": id,
                "ok": false,
                "error": [
                    "code": error.code,
                    "message": error.message
                ]
            ], nil)

        } catch {
            replyHandler([
                "id": id,
                "ok": false,
                "error": [
                    "code": "NATIVE_ERROR",
                    "message": error.localizedDescription
                ]
            ], nil)
        }
    }
}