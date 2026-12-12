import Foundation
import Security

// Fixed service, hashed project scope. Secrets travel only over private pipes.
// No command-line credentials, shell, plaintext fallback, or Keychain UI.
SecKeychainSetUserInteractionAllowed(false)
let service = "org.ps5steam.session.v1"
func output(_ result: [String: Any]) -> Never {
    let bytes = try! JSONSerialization.data(withJSONObject: result, options: [.sortedKeys])
    FileHandle.standardOutput.write(bytes)
    exit(0)
}
let bytes = FileHandle.standardInput.readData(ofLength: 65537)
guard bytes.count <= 65536,
      let input = try? JSONSerialization.jsonObject(with: bytes) as? [String: Any],
      let scope = input["scope"] as? String,
      scope.range(of: "^[0-9a-f]{64}$", options: .regularExpression) != nil,
      let action = input["action"] as? String,
      ["read", "write", "delete"].contains(action) else { output(["status": -50]) }
var query: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
    kSecAttrService as String: service, kSecAttrAccount as String: scope,
    kSecAttrSynchronizable as String: false]
if action == "read" {
    query[kSecReturnData as String] = true
    query[kSecMatchLimit as String] = kSecMatchLimitOne
    var item: CFTypeRef?
    let status = SecItemCopyMatching(query as CFDictionary, &item)
    if status == errSecItemNotFound { output(["status": 0, "data": NSNull()]) }
    guard status == errSecSuccess, let data = item as? Data, data.count <= 32768 else {
        output(["status": status == errSecSuccess ? errSecDecode : status])
    }
    output(["status": 0, "data": data.base64EncodedString()])
}
if action == "delete" {
    let status = SecItemDelete(query as CFDictionary)
    output(["status": status == errSecItemNotFound ? 0 : status])
}
guard let encoded = input["data"] as? String,
      let data = Data(base64Encoded: encoded), data.count <= 32768 else { output(["status": -50]) }
// Update leaves the creating executable's ACL intact; Add creates its default
// restricted ACL. Never pass an empty trusted-application list (all apps).
var status = SecItemUpdate(query as CFDictionary, [kSecValueData as String: data] as CFDictionary)
if status == errSecItemNotFound {
    query[kSecValueData as String] = data
    query[kSecAttrLabel as String] = "PS5Steam — sesja Steam"
    status = SecItemAdd(query as CFDictionary, nil)
}
output(["status": status])
