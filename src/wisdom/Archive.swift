// CryptoKit owns nonce generation, authenticated encryption and verification.
// The surrounding C++ code supplies a derived 256-bit key and a bounded buffer.
import CryptoKit
import Foundation

@_cdecl("ep_wisdom_crypt")
public func archiveCrypt(_ opening: Int32, _ input: UnsafePointer<UInt8>, _ count: Int32,
                         _ header: UnsafePointer<UInt8>, _ headerSize: Int32,
                         _ bytes: UnsafePointer<UInt8>, _ output: UnsafeMutablePointer<UInt8>,
                         _ capacity: Int32) -> Int32 {
    do {
        let key = SymmetricKey(data: UnsafeRawBufferPointer(start: bytes, count: 32))
        let message = Data(bytes: input, count: Int(count))
        let context = Data(bytes: header, count: Int(headerSize))
        let result: Data
        if opening == 1 {
            let box = try AES.GCM.SealedBox(combined: message)
            result = try AES.GCM.open(box, using: key, authenticating: context)
        } else {
            let sealed = try AES.GCM.seal(message, using: key, authenticating: context)
            guard let combined = sealed.combined else { return -1 }
            result = combined
        }
        guard result.count <= Int(capacity) else { return -1 }
        result.copyBytes(to: output, count: result.count)
        return Int32(result.count)
    } catch {
        return -1
    }
}
