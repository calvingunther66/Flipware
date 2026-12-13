// The second Flipper key, used only by timed grants.
//
// macOS stops honouring a Touch ID approval about 10 minutes after it is given (measured:
// a grant still signed at 9.5 minutes and failed at 10.5), so a grant can't just keep an
// approval of the main key around. Instead:
// - `enroll-grant` makes a Secure Enclave signing key that needs no Touch ID and enrolls
//   its public half on the Flipper. Its enclave-wrapped blob is written to disk only after
//   being sealed to a second Secure Enclave key that does need Touch ID.
// - `grant` asks for Touch ID once, opens the seal and keeps the signing key in the memory
//   of the `grant-serve` process until the grant ends.
import CryptoKit
import Foundation
import LocalAuthentication
import Security

struct GrantKeyFile: Codable {
    var version: Int
    var uid: String  // Flipper UID, hex
    var fingerprint: String  // of the grant public key, as enrolled on the Flipper
    var policy: KeyPolicy  // what opening the seal asks for
    var sealingKeyBlob: Data  // SecureEnclave.P256.KeyAgreement.PrivateKey.dataRepresentation
    var ephemeralPublicKey: Data  // X9.63
    var sealedKey: Data  // AES-GCM combined form of the signing key's dataRepresentation
    var biometryState: Data?  // Touch ID set at enrollment, to explain a dead seal
}

enum GrantKey {
    static let fileExtension = "grantkey"  // not .json: those are the main keys (storedUIDs)

    static func url(uid: String) -> URL {
        KeyStore.directory.appendingPathComponent("\(uid).\(fileExtension)")
    }

    /// No biometry flag: the signing key must keep working for the whole grant, also with
    /// the Mac's screen locked. What protects it is the seal around its blob.
    private static func signingAccess() throws -> SecAccessControl {
        guard
            let access = SecAccessControlCreateWithFlags(
                nil, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly, [.privateKeyUsage], nil)
        else { throw KeyStoreError.accessControl }
        return access
    }

    private static func sealingSecret(_ shared: SharedSecret, uid: String, fingerprint: String) -> SymmetricKey {
        shared.hkdfDerivedSymmetricKey(
            using: SHA256.self, salt: Data("flipware-grant-key-v1".utf8),
            sharedInfo: Data("\(uid) \(fingerprint)".utf8), outputByteCount: 32)
    }

    /// Makes a new sealed grant key. Needs no Touch ID: sealing uses only public keys.
    static func create(uid: String, policy: KeyPolicy) throws -> (file: GrantKeyFile, publicKeyX963: Data) {
        guard SecureEnclave.isAvailable else { throw KeyStoreError.noSecureEnclave }
        let state = KeyStore.biometryState()
        if policy == .biometryCurrentSet && state == nil { throw KeyStoreError.noTouchID }

        let signing = try SecureEnclave.P256.Signing.PrivateKey(accessControl: signingAccess())
        let sealing = try SecureEnclave.P256.KeyAgreement.PrivateKey(
            accessControl: KeyStore.accessControl(policy: policy))
        let publicKey = signing.publicKey.x963Representation
        let fingerprint = HostAuth.fingerprint(publicKeyX963: publicKey)

        let ephemeral = P256.KeyAgreement.PrivateKey()
        let shared = try ephemeral.sharedSecretFromKeyAgreement(with: sealing.publicKey)
        let box = try AES.GCM.seal(
            signing.dataRepresentation, using: sealingSecret(shared, uid: uid, fingerprint: fingerprint))
        guard let sealed = box.combined else { throw KeyStoreError.signing("could not seal the grant key") }

        let file = GrantKeyFile(
            version: 1, uid: uid, fingerprint: fingerprint, policy: policy,
            sealingKeyBlob: sealing.dataRepresentation,
            ephemeralPublicKey: ephemeral.publicKey.x963Representation, sealedKey: sealed,
            biometryState: state)
        return (file, publicKey)
    }

    /// Opens the seal. `context` must already hold a Touch ID approval (or be allowed to ask).
    static func open(_ file: GrantKeyFile, context: LAContext) throws -> SecureEnclave.P256.Signing.PrivateKey {
        let sealing = try SecureEnclave.P256.KeyAgreement.PrivateKey(
            dataRepresentation: file.sealingKeyBlob, authenticationContext: context)
        let ephemeral = try P256.KeyAgreement.PublicKey(x963Representation: file.ephemeralPublicKey)
        let shared = try sealing.sharedSecretFromKeyAgreement(with: ephemeral)
        let blob = try AES.GCM.open(
            AES.GCM.SealedBox(combined: file.sealedKey),
            using: sealingSecret(shared, uid: file.uid, fingerprint: file.fingerprint))
        return try SecureEnclave.P256.Signing.PrivateKey(dataRepresentation: blob)
    }

    static func exists(uid: String) -> Bool { FileManager.default.fileExists(atPath: url(uid: uid).path) }

    static func save(_ file: GrantKeyFile) throws {
        try FileManager.default.createDirectory(
            at: KeyStore.directory, withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        try JSONEncoder().encode(file).write(to: url(uid: file.uid), options: [.atomic])
        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: url(uid: file.uid).path)
    }

    static func load(uid: String) throws -> GrantKeyFile {
        guard let data = try? Data(contentsOf: url(uid: uid)) else { throw GrantError.noGrantKey(uid) }
        guard let file = try? JSONDecoder().decode(GrantKeyFile.self, from: data), file.version == 1,
            file.uid == uid
        else { throw GrantError.badGrantKey(uid) }
        return file
    }

    static func delete(uid: String) throws {
        if exists(uid: uid) { try FileManager.default.removeItem(at: url(uid: uid)) }
    }

    /// Throws when a Touch ID finger change has permanently killed the sealing key.
    static func checkNotInvalidated(_ file: GrantKeyFile) throws {
        if file.policy == .biometryCurrentSet, let then = file.biometryState,
            let now = KeyStore.biometryState(), now != then
        {
            throw GrantError.sealInvalidated(file.uid)
        }
    }

    /// Keep the opened key inside this process: no core dump, no debugger attaching.
    static func hardenProcess() {
        var none = rlimit(rlim_cur: 0, rlim_max: 0)
        setrlimit(RLIMIT_CORE, &none)
        // PT_DENY_ATTACH (31); ptrace isn't exported to Swift
        typealias Ptrace = @convention(c) (CInt, pid_t, UnsafeMutableRawPointer?, CInt) -> CInt
        if let symbol = dlsym(UnsafeMutableRawPointer(bitPattern: -2), "ptrace") {  // RTLD_DEFAULT
            _ = unsafeBitCast(symbol, to: Ptrace.self)(31, 0, nil, 0)
        }
    }
}
