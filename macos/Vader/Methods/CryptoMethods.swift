import Foundation
import Security
import CryptoKit

enum VaderCryptoMethods {
    static func randomBytes(_ count: Int) -> String {
        var bytes = [UInt8](repeating: 0, count: max(0, count))
        _ = SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes)
        return Data(bytes).base64EncodedString()
    }

    static func sha256(_ input: String) -> String {
        let data = Data(input.utf8)
        let digest = SHA256.hash(data: data)
        return digest.map { String(format: "%02x", $0) }.joined()
    }
}