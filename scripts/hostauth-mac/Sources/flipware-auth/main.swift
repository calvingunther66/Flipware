// flipware-auth: enroll this Mac with a Flipper, and sign the Flipper back in over USB
// with a Secure Enclave key, in the WebAuthn assertion format the Flipper verifies.
import CryptoKit
import Foundation

struct Options {
    var command = "help"
    var serviceAction: String?
    var port: String?
    var label = Host.current().localizedName ?? "Mac"
    var policy = KeyPolicy.biometryCurrentSet
    var localOnly = false
    var hours: Double?
    var uid: String?
    var maxUnlocks: Int?
    var wait: Double?
    var useGrant = true

    init(_ args: [String]) {
        var it = args.dropFirst().makeIterator()
        if let first = it.next() { command = first }
        while let arg = it.next() {
            switch arg {
            case "--port": port = it.next()
            case "--label": label = it.next() ?? label
            case "--allow-password": policy = .userPresence
            case "--local-only": localOnly = true
            case "--hours":
                guard let text = it.next(), let value = Double(text), value.isFinite else { fail("--hours needs a number, like 1 or 1.5") }
                hours = value
            case "--uid": uid = it.next()
            case "--max-unlocks":
                guard let text = it.next(), let value = Int(text), value > 0 else { fail("--max-unlocks needs a positive number") }
                maxUnlocks = value
            case "--wait":
                guard let text = it.next(), let value = Double(text), value >= 0 else { fail("--wait needs seconds") }
                wait = value
            case "--no-grant": useGrant = false
            default:
                if command == "service", serviceAction == nil, !arg.hasPrefix("-") {
                    serviceAction = arg
                } else {
                    fail("Unknown option \(arg)")
                }
            }
        }
    }
}

struct DeviceInfo {
    let uid: String
    let locked: Bool
    let pinSet: Bool
    let keys: Int
    let fingerprints: [String]
    let status: String

    init(uid: String, locked: Bool, pinSet: Bool, keys: Int, fingerprints: [String], status: String = "ok") {
        self.uid = uid
        self.locked = locked
        self.pinSet = pinSet
        self.keys = keys
        self.fingerprints = fingerprints
        self.status = status
    }
}

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data((message + "\n").utf8))
    exit(1)
}

func errorText(_ replies: [ReplyLine]) -> String {
    guard let err = replies.first(where: { $0.kind == "error" }) else { return "no answer" }
    let code = err.words.first ?? "unknown"
    let baseWords = err.words.isEmpty ? [code] : err.words
    let extra = err.fields.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }
    let base = (baseWords + extra).joined(separator: " ")
    let hint: String
    switch code {
    case "no-keys":
        hint = "no computers are enrolled on this Flipper; unlock with the PIN and enroll"
    case "enclave":
        hint = "the Flipper's security chip is busy; wait a moment and try again"
    case "integrity":
        hint = "the Flipper's key list failed verification; unlock with the PIN, run revoke-all, and enroll again"
    case "rollback":
        hint = "the Flipper's key list is outdated; unlock with the PIN, run revoke-all, and enroll again"
    case "not-found":
        hint = "this key is not enrolled on the Flipper; check status or enroll again"
    case "storage":
        hint = "could not read or write the Flipper's key storage; check the SD card and try again"
    case "backoff":
        hint = "too many failed sign-ins; wait for the timer to expire, or unlock with the PIN"
    case "counter-exhausted":
        hint = "the Flipper's sign-in counter is exhausted; unlock with the PIN, run revoke-all, and enroll again"
    case "usage":
        hint = "the Flipper rejected the command format; update the CLI or retry"
    case "no-challenge":
        hint = "no active sign-in challenge on the Flipper; retry unlock"
    case "expired":
        hint = "the sign-in challenge expired; retry unlock and approve more quickly"
    case "rp-mismatch":
        hint = "authenticator relying party did not match; re-enroll this computer"
    case "no-presence":
        hint = "user presence was not confirmed; touch or approve the authenticator and try again"
    case "no-verification":
        hint = "user verification is required; approve with biometrics or PIN and try again"
    case "synced-credential":
        hint = "synced passkeys are not accepted; use a device-bound key"
    case "bad-flags":
        hint = "authenticator returned unsupported flags; use a compatible device-bound authenticator"
    case "counter":
        hint = "authenticator sign counter did not advance; unlock with the PIN, revoke this key, and enroll again"
    case "bad-signature":
        hint = "signature did not match any enrolled key; unlock with the PIN, forget, and enroll again"
    case "invalid-key":
        hint = "the Flipper rejected the public key format; use a supported P-256 authenticator"
    case "duplicate":
        hint = "this key is already enrolled on the Flipper"
    case "full":
        hint = "the Flipper's enrolled computer slots are full; revoke an old computer and try again"
    case "cancelled":
        hint = "enrollment was cancelled on the Flipper; run enroll again and hold OK to confirm"
    case "locked":
        hint = "unlock the Flipper with its PIN first"
    default:
        hint = ""
    }
    return hint.isEmpty ? base : "\(base) (\(hint))"
}

func info(_ port: SerialPort) throws -> DeviceInfo {
    let replies = try port.command("hostauth info")
    guard let line = replies.first(where: { $0.kind == "info" }), let uid = line.fields["uid"] else {
        fail("This Flipper doesn't answer `hostauth info`. Is it running Flipware with host sign-in?")
    }
    guard line.fields["v"] == HostAuth.protocolVersion, line.fields["rp"] == HostAuth.rpId else {
        fail("This Flipper speaks host sign-in v\(line.fields["v"] ?? "?"); this tool speaks v\(HostAuth.protocolVersion).")
    }
    guard HostAuth.isValidUID(uid) else {
        throw KeyStoreError.invalidUID(uid)
    }
    return DeviceInfo(
        uid: uid, locked: line.fields["locked"] == "1", pinSet: line.fields["pin"] == "1",
        keys: Int(line.fields["keys"] ?? "0") ?? 0,
        fingerprints: replies.filter { $0.kind == "key" }.compactMap { $0.fields["fp"] },
        status: line.fields["status"] ?? "ok")
}

func openPort(_ options: Options) throws -> SerialPort {
    let port = try SerialPort(path: options.port ?? SerialPort.autodetect())
    try port.sync()
    return port
}

func enroll(_ options: Options, port existing: SerialPort? = nil) throws {
    let port = try existing ?? openPort(options)
    let device = try info(port)
    if device.locked { fail("Unlock the Flipper with its PIN first, then enroll.") }
    if (try? KeyStore.load(uid: device.uid)) != nil {
        fail("This Mac already has a key for Flipper \(device.uid). Run `flipware-auth forget` first.")
    }

    let label = HostAuth.sanitizeLabel(options.label)
    let (stored, key) = try KeyStore.create(uid: device.uid, label: label, policy: options.policy)
    print("Fingerprint: \(HostAuth.grouped(stored.fingerprint))")
    print("Check that the Flipper shows the same fingerprint, then hold OK on it (Back cancels).")

    // uv=1: every signature needs Touch ID (or the password with --allow-password),
    // which WebAuthn calls user verification
    let pubHex = key.publicKey.x963Representation.hexString
    let replies = try port.command("hostauth enroll \(pubHex) 1 \(label)", timeout: 75)
    guard let ok = replies.first(where: { $0.kind == "ok" }), ok.fields["fp"] == stored.fingerprint else {
        fail("Enrollment failed: \(errorText(replies))")
    }
    try KeyStore.save(stored)
    print("Enrolled with Flipper \(device.uid).")
    switch options.policy {
    case .biometryCurrentSet:
        print("Each unlock needs Touch ID. Changing your Touch ID fingers invalidates this key; then unlock with the PIN and enroll again.")
    case .userPresence:
        print("Each unlock needs Touch ID, your Watch or your Mac password.")
    }
    if !device.pinSet { print("Note: this Flipper has no PIN set, so there is nothing to unlock yet.") }
}

/// Returns true if the Flipper ended up unlocked.
@discardableResult
func unlock(_ options: Options, port existing: SerialPort? = nil) throws -> Bool {
    let port = try existing ?? openPort(options)
    let device = try info(port)
    if !device.locked {
        print("Flipper \(device.uid) is already unlocked.")
        return true
    }
    let stored = try KeyStore.load(uid: device.uid)

    let challengeReplies = try port.command("hostauth challenge")
    guard let challenge = challengeReplies.first(where: { $0.kind == "challenge" }) else {
        fail("No challenge: \(errorText(challengeReplies))")
    }
    // Only sign what we expect: protocol v2, our relying party, an unlock, for the
    // Flipper this key was enrolled with (a different device relaying another
    // Flipper's challenge gets nothing)
    guard challenge.fields["v"] == HostAuth.protocolVersion, challenge.fields["rp"] == HostAuth.rpId,
        let challengeText = challenge.fields["challenge"],
        let raw = Data(base64url: challengeText), let binding = HostAuth.parseBinding(raw),
        binding.action == HostAuth.actionUnlock,
        binding.uid.hexString == device.uid, device.uid == stored.uid
    else { fail("Unexpected challenge from the Flipper; not signing it.") }

    // WebAuthn assertion: sign authenticatorData || SHA-256(clientDataJSON).
    // UP and UV are set by this tool: what makes them true is the Secure Enclave
    // access control, which refuses to sign without Touch ID (or the password).
    let authData = HostAuth.authenticatorData(flags: HostAuth.flagUP | HostAuth.flagUV)
    var message = authData
    message.append(Data(SHA256.hash(data: HostAuth.clientData(challenge: challengeText))))
    var granted: Data?
    if options.useGrant {
        switch GrantClient.sign(challenge: challengeText, uid: device.uid) {
        case .signed(let der):
            granted = der
            print("Using the active grant: no Touch ID needed.")
        case .refused(let why):
            print("The active grant did not sign (\(why)); falling back to Touch ID.")
        case .noGrant: break
        }
    }
    let signature = try granted ?? KeyStore.sign(message, with: stored, reason: "unlock Flipper \(device.uid)")

    // A successful unlock restarts the Flipper's shell, so the reply can get cut off.
    // Ask again rather than trusting a missing line.
    let replies =
        (try? port.command("hostauth response \(authData.hexString) \(signature.hexString)", timeout: 10)) ?? []
    if replies.contains(where: { $0.kind == "ok" }) {
        print("Flipper \(device.uid) unlocked.")
        return true
    }
    if replies.contains(where: { $0.kind == "error" }) {
        let hint =
            granted == nil
            ? ""
            : "\nThe grant key may no longer be enrolled. Use `unlock --no-grant`, then `forget-grant` and `enroll-grant`."
        fail("Sign-in refused: \(errorText(replies))" + hint)
    }
    try port.sync()  // the restarted shell prints a fresh banner and prompt
    let after = try info(port)
    if !after.locked { print("Flipper \(device.uid) unlocked.") } else { fail("Sign-in did not go through.") }
    return !after.locked
}

func watch(_ options: Options) throws {
    print("Watching for locked Flipper devices. Ctrl-C to stop.")
    var seen = Set<String>()
    while true {
        let ports = Set(options.port.map { [$0] } ?? SerialPort.flipperPorts())
        for path in ports.subtracting(seen) {
            var opts = options
            opts.port = path
            do { try unlock(opts) } catch { print("\(path): \(error)") }
        }
        seen = ports.intersection(Set(SerialPort.flipperPorts()))
        sleep(2)
    }
}

func status(_ options: Options) throws {
    let device = try info(try openPort(options))
    let local = try? KeyStore.load(uid: device.uid)
    print("Flipper \(device.uid): \(device.locked ? "locked" : "unlocked"), PIN \(device.pinSet ? "set" : "not set"), \(device.keys) computer(s) enrolled")
    if let local {
        let enrolled = device.locked ? "unknown while locked" : (device.fingerprints.contains(local.fingerprint) ? "yes" : "no")
        print("This Mac: \(HostAuth.grouped(local.fingerprint)) (\(local.policy.rawValue)), enrolled on the Flipper: \(enrolled)")
        if local.policy == .biometryCurrentSet, let then = local.biometryState, let now = KeyStore.biometryState(), now != then {
            print("Touch ID fingers changed since enrollment: this key no longer works. Unlock with the PIN, then forget and enroll.")
        }
    } else {
        print("This Mac has no key for it.")
    }
    if let file = try? GrantKey.load(uid: device.uid) {
        let enrolled = device.locked ? "unknown while locked" : (device.fingerprints.contains(file.fingerprint) ? "yes" : "no")
        print("Grant key: \(HostAuth.grouped(file.fingerprint)), enrolled on the Flipper: \(enrolled)")
    } else {
        print("Grant key: none (`flipware-auth enroll-grant` enables timed grants).")
    }
    if let grant = GrantClient.status() {
        print("Unlock grant: active for Flipper \(grant.uid), \(formatDuration(grant.seconds)) left, \(grant.unlocksLeft) unlock(s) left.")
    } else {
        print("Unlock grant: none (every unlock needs Touch ID).")
    }
}

/// Make the sealed second key that timed grants sign with, and enroll it on the Flipper.
func enrollGrant(_ options: Options) throws {
    let port = try openPort(options)
    let device = try info(port)
    if device.locked { fail("Unlock the Flipper first, then run enroll-grant.") }
    guard let main = try? KeyStore.load(uid: device.uid) else { fail("Run `flipware-auth enroll` first.") }
    if GrantKey.exists(uid: device.uid) {
        fail("This Mac already has a grant key for Flipper \(device.uid). Run `flipware-auth forget-grant` first.")
    }

    let label = String(HostAuth.sanitizeLabel(options.label).prefix(23)).trimmingCharacters(in: .whitespaces) + " grant"
    let made = try GrantKey.create(uid: device.uid, policy: main.policy)
    print("Fingerprint: \(HostAuth.grouped(made.file.fingerprint))")
    print("Check that the Flipper shows the same fingerprint, then hold OK on it (Back cancels).")

    let replies = try port.command("hostauth enroll \(made.publicKeyX963.hexString) 1 \(label)", timeout: 75)
    guard let ok = replies.first(where: { $0.kind == "ok" }), ok.fields["fp"] == made.file.fingerprint else {
        fail("Enrollment failed: \(errorText(replies))")
    }
    do {
        try GrantKey.save(made.file)
    } catch {
        _ = try? port.command("hostauth revoke \(made.file.fingerprint)")  // don't leave an orphan
        throw error
    }
    print("Grant key enrolled with Flipper \(device.uid). `flipware-auth grant` can now be used.")
}

/// Returns true when a `hostauth revoke` reply indicates the key is no longer on the Flipper.
func isRevokeComplete(_ replies: [ReplyLine]) -> Bool {
    if replies.contains(where: { $0.kind == "ok" }) { return true }
    if let code = replies.first(where: { $0.kind == "error" })?.words.first,
        code == "not-found" || code == "no-keys"
    {
        return true
    }
    return false
}

/// Revoke one fingerprint on the Flipper. "not-found" and "no-keys" count as done.
func revoke(_ fingerprint: String, on port: SerialPort) throws {
    let replies = try port.command("hostauth revoke \(fingerprint)")
    if isRevokeComplete(replies) { return }
    fail("The Flipper did not revoke the key (\(errorText(replies))); the local key was kept.")
}

/// Revoke and delete the grant key only. --local-only just deletes it here.
func forgetGrant(_ options: Options) throws {
    _ = GrantClient.revoke()  // a running grant holds this key
    if options.localOnly {
        let uid = try Grant.resolveUID(options.uid)
        try GrantKey.delete(uid: uid)
        print("Deleted this Mac's grant key for Flipper \(uid). It may still be listed on the Flipper.")
        return
    }
    let port = try openPort(options)
    let device = try info(port)
    if device.locked { fail("Unlock the Flipper first (or use --local-only).") }
    guard GrantKey.exists(uid: device.uid) else { fail("This Mac has no grant key for Flipper \(device.uid).") }
    if let file = try? GrantKey.load(uid: device.uid) { try revoke(file.fingerprint, on: port) }
    try GrantKey.delete(uid: device.uid)
    print("Revoked and deleted this Mac's grant key for Flipper \(device.uid).")
}

/// Revoke this Mac's keys on the Flipper and delete them here. With --local-only
/// (Flipper lost, or its key list already reset) only the local keys are deleted.
func forget(_ options: Options) throws {
    _ = GrantClient.revoke()
    if options.localOnly {
        guard let path = options.port ?? (try? SerialPort.autodetect()) else {
            // No Flipper attached: forget every local key
            let uids = KeyStore.storedUIDs()
            for uid in uids {
                try GrantKey.delete(uid: uid)
                try KeyStore.delete(uid: uid)
            }
            print("Deleted \(uids.count) local key(s).")
            return
        }
        var opts = options
        opts.port = path
        let device = try info(try openPort(opts))
        try GrantKey.delete(uid: device.uid)
        try KeyStore.delete(uid: device.uid)
        print("Deleted this Mac's key for Flipper \(device.uid). It may still be listed on the Flipper; it can't be used without this Mac.")
        return
    }
    let port = try openPort(options)
    let device = try info(port)
    if device.locked { fail("Unlock the Flipper first (or use --local-only).") }
    guard let local = try? KeyStore.load(uid: device.uid) else {
        fail("This Mac has no key for Flipper \(device.uid).")
    }
    if let file = try? GrantKey.load(uid: device.uid) { try revoke(file.fingerprint, on: port) }
    try GrantKey.delete(uid: device.uid)
    try revoke(local.fingerprint, on: port)
    try KeyStore.delete(uid: device.uid)
    print("Revoked on the Flipper and deleted this Mac's key for Flipper \(device.uid).")
}

/// Revoke every computer on the Flipper (also works if its key list fails its integrity check).
func revokeAll(_ options: Options) throws {
    let port = try openPort(options)
    let device = try info(port)
    if device.locked { fail("Unlock the Flipper first.") }
    let replies = try port.command("hostauth revoke all")
    guard replies.contains(where: { $0.kind == "ok" }) else { fail("Revoke failed: \(errorText(replies))") }
    _ = GrantClient.revoke()
    try? GrantKey.delete(uid: device.uid)
    try? KeyStore.delete(uid: device.uid)
    print("Every computer was revoked on Flipper \(device.uid).")
}

/// Offline protocol self-test (no Flipper or Secure Enclave needed).
func selftest() throws {
    let uid = Data([0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF])
    var raw = Data(HostAuth.tag)
    raw.append(HostAuth.actionUnlock)
    raw.append(UInt8(HostAuth.uidLength))
    raw.append(uid)
    raw.append(contentsOf: [0, 0, 0, 7, 0, 0, 0, 9])
    raw.append(Data(repeating: 0x42, count: HostAuth.nonceLength))
    let challenge = raw.base64EncodedString()
        .replacingOccurrences(of: "+", with: "-")
        .replacingOccurrences(of: "/", with: "_")
        .replacingOccurrences(of: "=", with: "")
    guard let decoded = Data(base64url: challenge),
        let binding = HostAuth.parseBinding(decoded),
        binding.action == HostAuth.actionUnlock,
        binding.uid == uid,
        binding.epoch == 7,
        binding.counter == 9
    else { fail("selftest: binding round-trip failed") }

    let authData = HostAuth.authenticatorData(flags: HostAuth.flagUP | HostAuth.flagUV)
    guard authData.count == 37 else { fail("selftest: unexpected authenticatorData length") }
    let clientData = HostAuth.clientData(challenge: challenge)
    var message = authData
    message.append(Data(SHA256.hash(data: clientData)))

    let key = P256.Signing.PrivateKey()
    let sig = try key.signature(for: message)
    let der = try P256.Signing.ECDSASignature(derRepresentation: sig.derRepresentation)
    guard key.publicKey.isValidSignature(der, for: message) else {
        fail("selftest: signature verification failed")
    }
    guard HostAuth.sanitizeLabel("  My Mac\tBook  ") == "My Mac?Book",
        HostAuth.sanitizeLabel(String(repeating: "x", count: 50)).count == 29
    else { fail("selftest: label sanitization failed") }
    print("selftest ok")
}

let options = Options(CommandLine.arguments)
do {
    switch options.command {
    case "setup": try setupCommand(options)
    case "service": try serviceCommand(options)
    case "enroll": try enroll(options)
    case "unlock": try unlock(options)
    case "watch": try watch(options)
    case "status": try status(options)
    case "forget": try forget(options)
    case "grant": try grantCommand(options)
    case "enroll-grant": try enrollGrant(options)
    case "forget-grant": try forgetGrant(options)
    case "revoke-grant": revokeGrant()
    case "grant-serve": grantServe(options)  // started by `grant`, not for direct use
    case "grant-selftest": try grantSelftest(options)
    case "selftest": try selftest()
    case "revoke-all": try revokeAll(options)
    default:
        print(
            """
            usage: flipware-auth <command> [--port PATH]
              setup [--label NAME] [--allow-password]     guided setup: selftest, enroll if needed, install service
              service <install|status|uninstall>          manage the per-user macOS LaunchAgent background watcher
              enroll [--label NAME] [--allow-password]    Flipper unlocked; hold OK on it to confirm
              unlock [--no-grant]                         Flipper locked; Touch ID on the Mac (or an active grant)
              enroll-grant [--label NAME]                 once, before the first grant; hold OK on the Flipper
              grant [--hours N] [--uid UID] [--max-unlocks N]
                                                          one Touch ID, then unlocks need none for up to N hours
                                                          (default 1, at most 2; default 25 unlocks)
              revoke-grant                                end a grant now
              grant-selftest [--wait SECONDS]             check the grant works on this Mac (no Flipper)
              selftest                                    check message formatting (no hardware needed)
              watch                                       unlock whenever a locked Flipper is plugged in
              status                                      includes the grant, if any
              forget [--local-only]                       revoke on the Flipper and delete the local keys
              forget-grant [--local-only]                 the same for the grant key only
              revoke-all                                  revoke every computer on the Flipper
            """)
    }
} catch {
    fail("\(error)")
}
