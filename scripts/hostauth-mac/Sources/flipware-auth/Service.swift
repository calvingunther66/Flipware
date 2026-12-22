// Per-user macOS LaunchAgent management and guided setup for `flipware-auth`.
//
// Runs `flipware-auth watch` inside the logged-in user's Aqua GUI session
// (`LimitLoadToSessionType = Aqua`) so Secure Enclave Touch ID prompts via
// LAContext continue to appear when no terminal is open or after a reboot.
import CryptoKit
import Darwin
import Foundation

enum ServiceState: Equatable {
    case active(pid: Int?)
    case stopped
    case notInstalled
}

struct ServiceStatusInfo: Equatable {
    let state: ServiceState
    let label: String
    let plistURL: URL
    let logURL: URL
    let programArguments: [String]?
}

struct CommandResult {
    let status: Int32
    let stdout: String
    let stderr: String
}

enum ServiceError: Error, CustomStringConvertible, Equatable {
    case rootNotAllowed
    case executableNotFound
    case launchctlFailed(String)
    case invalidAction(String)

    var description: String {
        switch self {
        case .rootNotAllowed:
            return "Refusing to install a background service as root. Run `flipware-auth service install` as your normal desktop user so Touch ID and the Secure Enclave work in your Aqua GUI session."
        case .executableNotFound:
            return "Could not determine the path to the `flipware-auth` executable."
        case .launchctlFailed(let message):
            return "launchctl failed: \(message)"
        case .invalidAction(let action):
            return "Unknown service subcommand '\(action)'. Use `service install`, `service status`, or `service uninstall`."
        }
    }
}

struct ServiceManager {
    static let label = "dev.flipware.hostauth"

    typealias Runner = (_ executable: String, _ arguments: [String]) throws -> CommandResult

    let uid: uid_t
    let homeDirectory: URL
    let supportDirectory: URL
    let runCommand: Runner

    init(
        uid: uid_t = geteuid(),
        homeDirectory: URL = FileManager.default.homeDirectoryForCurrentUser,
        supportDirectory: URL = KeyStore.directory,
        runCommand: @escaping Runner = ServiceManager.defaultRunCommand
    ) {
        self.uid = uid
        self.homeDirectory = homeDirectory
        self.supportDirectory = supportDirectory
        self.runCommand = runCommand
    }

    var launchAgentsDirectory: URL {
        homeDirectory.appendingPathComponent("Library/LaunchAgents", isDirectory: true)
    }

    var plistURL: URL {
        launchAgentsDirectory.appendingPathComponent("\(Self.label).plist")
    }

    var logURL: URL {
        supportDirectory.appendingPathComponent("service.log")
    }

    var domainTarget: String {
        "gui/\(uid)"
    }

    var serviceTarget: String {
        "\(domainTarget)/\(Self.label)"
    }

    static func resolvedExecutablePath(
        bundleURL: URL? = Bundle.main.executableURL,
        argv0: String? = CommandLine.arguments.first,
        currentDirectory: String = FileManager.default.currentDirectoryPath
    ) throws -> String {
        if let url = bundleURL {
            return url.resolvingSymlinksInPath().standardizedFileURL.path
        }
        if let argv0, !argv0.isEmpty {
            let url: URL
            if argv0.hasPrefix("/") {
                url = URL(fileURLWithPath: argv0)
            } else {
                url = URL(fileURLWithPath: currentDirectory).appendingPathComponent(argv0)
            }
            return url.resolvingSymlinksInPath().standardizedFileURL.path
        }
        throw ServiceError.executableNotFound
    }

    func buildProgramArguments(executablePath: String, port: String? = nil, useGrant: Bool = true) -> [String] {
        var args = [executablePath, "watch"]
        if let port, !port.isEmpty {
            args += ["--port", port]
        }
        if !useGrant {
            args.append("--no-grant")
        }
        return args
    }

    func plistDictionary(programArguments: [String]) -> [String: Any] {
        [
            "Label": Self.label,
            "ProgramArguments": programArguments,
            "RunAtLoad": true,
            "KeepAlive": true,
            "LimitLoadToSessionType": "Aqua",
            "StandardOutPath": logURL.path,
            "StandardErrorPath": logURL.path,
        ]
    }

    func renderPlistData(programArguments: [String]) throws -> Data {
        let dict = plistDictionary(programArguments: programArguments)
        return try PropertyListSerialization.data(fromPropertyList: dict, format: .xml, options: 0)
    }

    func ensurePrivateLogFile() throws {
        let fm = FileManager.default
        try fm.createDirectory(
            at: supportDirectory,
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700]
        )
        try fm.setAttributes([.posixPermissions: 0o700], ofItemAtPath: supportDirectory.path)
        if !fm.fileExists(atPath: logURL.path) {
            fm.createFile(atPath: logURL.path, contents: nil, attributes: [.posixPermissions: 0o600])
        } else {
            try fm.setAttributes([.posixPermissions: 0o600], ofItemAtPath: logURL.path)
        }
    }

    @discardableResult
    func install(executablePath: String, port: String? = nil, useGrant: Bool = true) throws -> ServiceStatusInfo {
        guard uid != 0 else { throw ServiceError.rootNotAllowed }

        let fm = FileManager.default
        try ensurePrivateLogFile()
        try fm.createDirectory(at: launchAgentsDirectory, withIntermediateDirectories: true)

        let programArgs = buildProgramArguments(executablePath: executablePath, port: port, useGrant: useGrant)
        let data = try renderPlistData(programArguments: programArgs)
        try data.write(to: plistURL, options: [.atomic])
        try fm.setAttributes([.posixPermissions: 0o644], ofItemAtPath: plistURL.path)

        // Idempotent reload: unload any previous instance before bootstrapping the updated plist.
        _ = try? runCommand("/bin/launchctl", ["bootout", serviceTarget])

        let bootstrap = try runCommand("/bin/launchctl", ["bootstrap", domainTarget, plistURL.path])
        if bootstrap.status != 0 {
            let detail = [bootstrap.stderr, bootstrap.stdout]
                .map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
                .first(where: { !$0.isEmpty }) ?? "exit code \(bootstrap.status)"
            throw ServiceError.launchctlFailed("bootstrap \(domainTarget) \(plistURL.path): \(detail)")
        }

        _ = try? runCommand("/bin/launchctl", ["kickstart", "-k", serviceTarget])
        return status()
    }

    func uninstall() throws {
        guard uid != 0 else { throw ServiceError.rootNotAllowed }
        _ = try? runCommand("/bin/launchctl", ["bootout", serviceTarget])
        let fm = FileManager.default
        if fm.fileExists(atPath: plistURL.path) {
            try fm.removeItem(at: plistURL)
        }
    }

    func status() -> ServiceStatusInfo {
        let fm = FileManager.default
        guard fm.fileExists(atPath: plistURL.path) else {
            return ServiceStatusInfo(
                state: .notInstalled,
                label: Self.label,
                plistURL: plistURL,
                logURL: logURL,
                programArguments: nil
            )
        }

        let programArgs = readProgramArguments()
        if let result = try? runCommand("/bin/launchctl", ["print", serviceTarget]), result.status == 0 {
            let parsed = Self.parseLaunchctlPrint(result.stdout)
            return ServiceStatusInfo(
                state: parsed,
                label: Self.label,
                plistURL: plistURL,
                logURL: logURL,
                programArguments: programArgs
            )
        }
        return ServiceStatusInfo(
            state: .stopped,
            label: Self.label,
            plistURL: plistURL,
            logURL: logURL,
            programArguments: programArgs
        )
    }

    private func readProgramArguments() -> [String]? {
        guard let data = try? Data(contentsOf: plistURL),
            let plist = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
            let args = plist["ProgramArguments"] as? [String]
        else { return nil }
        return args
    }

    static func parseLaunchctlPrint(_ output: String) -> ServiceState {
        var pid: Int?
        var isRunning = false
        for rawLine in output.components(separatedBy: .newlines) {
            let line = rawLine.trimmingCharacters(in: .whitespaces)
            if line.hasPrefix("pid = ") {
                let value = line.dropFirst("pid = ".count).trimmingCharacters(in: .whitespaces)
                if let parsed = Int(value), parsed > 0 {
                    pid = parsed
                }
            } else if line.hasPrefix("state = ") {
                let value = line.dropFirst("state = ".count).trimmingCharacters(in: .whitespaces)
                if value == "running" {
                    isRunning = true
                }
            }
        }
        if isRunning || pid != nil {
            return .active(pid: pid)
        }
        return .stopped
    }

    static func defaultRunCommand(_ executable: String, _ arguments: [String]) throws -> CommandResult {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: executable)
        process.arguments = arguments
        let outPipe = Pipe()
        let errPipe = Pipe()
        process.standardOutput = outPipe
        process.standardError = errPipe
        process.standardInput = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        let stdout = String(data: outPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        let stderr = String(data: errPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        return CommandResult(status: process.terminationStatus, stdout: stdout, stderr: stderr)
    }
}

func printServiceStatus(_ info: ServiceStatusInfo) {
    switch info.state {
    case .active(let pid):
        if let pid {
            print("Service: active (running, pid \(pid))")
        } else {
            print("Service: active (running)")
        }
    case .stopped:
        print("Service: stopped")
    case .notInstalled:
        print("Service: not installed")
    }
    print("Label: \(info.label)")
    print("Plist: \(info.plistURL.path)")
    if let args = info.programArguments {
        print("Command: \(args.joined(separator: " "))")
    }
    print("Log: \(info.logURL.path)")
}

func serviceCommand(_ options: Options) throws {
    let manager = ServiceManager()
    guard let action = options.serviceAction else {
        print(
            """
            usage: flipware-auth service <install|status|uninstall> [--port PATH] [--no-grant]
              install     install and start the per-user LaunchAgent in the Aqua GUI session
              status      show whether the background watcher is running and its plist/log paths
              uninstall   stop and remove the per-user LaunchAgent
            """)
        return
    }

    switch action {
    case "install":
        let exe = try ServiceManager.resolvedExecutablePath()
        let info = try manager.install(executablePath: exe, port: options.port, useGrant: options.useGrant)
        print("Installed LaunchAgent \(info.label) at \(info.plistURL.path).")
        printServiceStatus(info)
    case "status":
        printServiceStatus(manager.status())
    case "uninstall":
        try manager.uninstall()
        print("Stopped and removed LaunchAgent \(ServiceManager.label) (\(manager.plistURL.path)).")
    default:
        throw ServiceError.invalidAction(action)
    }
}

enum SetupEnrollmentAction: Equatable {
    case alreadyEnrolled
    case needsEnroll
    case reenrollStaleKey
    case lockedNeedsPin(hasLocalKey: Bool)
    case deviceStorageError
}

func evaluateSetupEnrollment(device: DeviceInfo, localKey: StoredKey?) -> SetupEnrollmentAction {
    if let local = localKey {
        if device.locked {
            return .lockedNeedsPin(hasLocalKey: true)
        }
        if device.status == "error" {
            return .deviceStorageError
        }
        if device.fingerprints.contains(local.fingerprint) {
            return .alreadyEnrolled
        }
        return .reenrollStaleKey
    } else {
        if device.locked {
            return .lockedNeedsPin(hasLocalKey: false)
        }
        return .needsEnroll
    }
}

func setupCommand(_ options: Options) throws {
    guard geteuid() != 0 else { throw ServiceError.rootNotAllowed }

    print("1/4 Running self-test...")
    try selftest()

    print("2/4 Checking macOS prerequisites...")
    guard SecureEnclave.isAvailable else { throw KeyStoreError.noSecureEnclave }
    if options.policy == .biometryCurrentSet && KeyStore.biometryState() == nil {
        throw KeyStoreError.noTouchID
    }
    print("Prerequisites OK (Secure Enclave and \(options.policy == .biometryCurrentSet ? "Touch ID" : "user presence") available).")

    print("3/4 Checking Flipper Zero enrollment...")
    do {
        let port = try openPort(options)
        let device = try info(port)
        let local = try? KeyStore.load(uid: device.uid)
        switch evaluateSetupEnrollment(device: device, localKey: local) {
        case .alreadyEnrolled:
            print("Flipper \(device.uid) is already enrolled on this Mac; skipping enrollment.")
        case .lockedNeedsPin(hasLocalKey: true):
            fail("Flipper \(device.uid) is locked; unlock it with its PIN first so active enrollment can be verified, then run `flipware-auth setup` again.")
        case .lockedNeedsPin(hasLocalKey: false):
            fail("Unlock Flipper \(device.uid) with its PIN first, then run `flipware-auth setup` again.")
        case .deviceStorageError:
            fail("Flipper \(device.uid) reported a key storage or integrity error; keeping this Mac's local key. Clear enrolled computers on the Flipper (or run `flipware-auth revoke-all`), then run `flipware-auth setup` again.")
        case .reenrollStaleKey:
            print("Local key for Flipper \(device.uid) is no longer enrolled on the Flipper; removing stale local key and re-enrolling...")
            // A grant key revoked along with it would keep signing refused unlocks
            if let grantKey = try? GrantKey.load(uid: device.uid), !device.fingerprints.contains(grantKey.fingerprint) {
                _ = GrantClient.revoke()
                try GrantKey.delete(uid: device.uid)
            }
            try KeyStore.delete(uid: device.uid)
            try enroll(options, port: port)
        case .needsEnroll:
            try enroll(options, port: port)
        }
    }

    print("4/4 Installing background LaunchAgent service...")
    let exe = try ServiceManager.resolvedExecutablePath()
    let manager = ServiceManager()
    let serviceInfo = try manager.install(executablePath: exe, port: options.port, useGrant: options.useGrant)
    printServiceStatus(serviceInfo)
    print("Setup complete. Plugging in a locked Flipper Zero will prompt for Touch ID automatically, even with no terminal open.")
}
