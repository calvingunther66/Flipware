import Foundation
import XCTest
@testable import flipware_auth

final class ServiceTests: XCTestCase {
    private func makeTempDir() throws -> URL {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("flipware-service-tests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        addTeardownBlock {
            try? FileManager.default.removeItem(at: dir)
        }
        return dir
    }

    func testPlistContainsAquaSessionAndWatchArguments() throws {
        let tmp = try makeTempDir()
        let manager = ServiceManager(
            uid: 501,
            homeDirectory: tmp,
            supportDirectory: tmp.appendingPathComponent("support", isDirectory: true),
            runCommand: { _, _ in CommandResult(status: 0, stdout: "", stderr: "") }
        )

        let args = manager.buildProgramArguments(executablePath: "/usr/local/bin/flipware-auth")
        let data = try manager.renderPlistData(programArguments: args)
        let parsed = try XCTUnwrap(
            PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        )

        XCTAssertEqual(parsed["Label"] as? String, "dev.flipware.hostauth")
        XCTAssertEqual(parsed["ProgramArguments"] as? [String], ["/usr/local/bin/flipware-auth", "watch"])
        XCTAssertEqual(parsed["RunAtLoad"] as? Bool, true)
        XCTAssertEqual(parsed["KeepAlive"] as? Bool, true)
        XCTAssertEqual(parsed["LimitLoadToSessionType"] as? String, "Aqua")
        XCTAssertEqual(parsed["StandardOutPath"] as? String, manager.logURL.path)
        XCTAssertEqual(parsed["StandardErrorPath"] as? String, manager.logURL.path)
    }

    func testInstallIsIdempotentAndEnforcesPrivateLogPermissions() throws {
        let tmp = try makeTempDir()
        var recorded: [[String]] = []
        let manager = ServiceManager(
            uid: 501,
            homeDirectory: tmp,
            supportDirectory: tmp.appendingPathComponent("support", isDirectory: true),
            runCommand: { exe, args in
                recorded.append([exe] + args)
                if args.first == "print" {
                    return CommandResult(status: 0, stdout: "state = running\npid = 4242\n", stderr: "")
                }
                return CommandResult(status: 0, stdout: "", stderr: "")
            }
        )

        let first = try manager.install(executablePath: "/opt/v1/flipware-auth")
        XCTAssertEqual(first.state, .active(pid: 4242))
        XCTAssertEqual(first.programArguments, ["/opt/v1/flipware-auth", "watch"])
        XCTAssertTrue(FileManager.default.fileExists(atPath: manager.plistURL.path))

        let dirAttrs = try FileManager.default.attributesOfItem(atPath: manager.supportDirectory.path)
        XCTAssertEqual((dirAttrs[.posixPermissions] as? NSNumber)?.intValue, 0o700)
        let logAttrs = try FileManager.default.attributesOfItem(atPath: manager.logURL.path)
        XCTAssertEqual((logAttrs[.posixPermissions] as? NSNumber)?.intValue, 0o600)

        // Reinstall after moving binary updates plist and unloads previous instance first.
        recorded.removeAll()
        let second = try manager.install(executablePath: "/opt/v2/flipware-auth", useGrant: false)
        XCTAssertEqual(second.programArguments, ["/opt/v2/flipware-auth", "watch", "--no-grant"])
        XCTAssertEqual(recorded[0], ["/bin/launchctl", "bootout", "gui/501/dev.flipware.hostauth"])
        XCTAssertEqual(recorded[1], ["/bin/launchctl", "bootstrap", "gui/501", manager.plistURL.path])
    }

    func testUninstallStopsAndRemovesPlistAndStatusReflectsNotInstalled() throws {
        let tmp = try makeTempDir()
        var recorded: [[String]] = []
        let manager = ServiceManager(
            uid: 501,
            homeDirectory: tmp,
            supportDirectory: tmp.appendingPathComponent("support", isDirectory: true),
            runCommand: { exe, args in
                recorded.append([exe] + args)
                if args.first == "print" {
                    return CommandResult(status: 113, stdout: "", stderr: "Could not find service")
                }
                return CommandResult(status: 0, stdout: "", stderr: "")
            }
        )

        XCTAssertEqual(manager.status().state, .notInstalled)

        _ = try manager.install(executablePath: "/usr/local/bin/flipware-auth")
        XCTAssertEqual(manager.status().state, .stopped)

        recorded.removeAll()
        try manager.uninstall()
        XCTAssertFalse(FileManager.default.fileExists(atPath: manager.plistURL.path))
        XCTAssertEqual(recorded, [["/bin/launchctl", "bootout", "gui/501/dev.flipware.hostauth"]])
        XCTAssertEqual(manager.status().state, .notInstalled)
    }

    func testInstallRefusesRootUser() throws {
        let tmp = try makeTempDir()
        let manager = ServiceManager(
            uid: 0,
            homeDirectory: tmp,
            supportDirectory: tmp.appendingPathComponent("support", isDirectory: true),
            runCommand: { _, _ in CommandResult(status: 0, stdout: "", stderr: "") }
        )

        XCTAssertThrowsError(try manager.install(executablePath: "/usr/local/bin/flipware-auth")) { error in
            XCTAssertEqual(error as? ServiceError, .rootNotAllowed)
        }
    }

    func testParseLaunchctlPrintStates() {
        XCTAssertEqual(
            ServiceManager.parseLaunchctlPrint("gui/501/dev.flipware.hostauth = {\n\tstate = running\n\tpid = 1234\n}\n"),
            .active(pid: 1234)
        )
        XCTAssertEqual(
            ServiceManager.parseLaunchctlPrint("gui/501/dev.flipware.hostauth = {\n\tstate = waiting\n}\n"),
            .stopped
        )
    }

    func testEvaluateSetupEnrollmentDetectsActiveStaleLockedAndErrorStates() {
        let uid = "0123456789abcdef"
        let fp = "0011223344556677"
        let localKey = StoredKey(
            version: 2,
            uid: uid,
            label: "Mac",
            fingerprint: fp,
            policy: .biometryCurrentSet,
            keyBlob: Data([1, 2, 3]),
            biometryState: nil
        )

        let activeDevice = DeviceInfo(
            uid: uid, locked: false, pinSet: true, keys: 1, fingerprints: [fp], status: "ok"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: activeDevice, localKey: localKey),
            .alreadyEnrolled
        )

        let staleDevice = DeviceInfo(
            uid: uid, locked: false, pinSet: true, keys: 0, fingerprints: [], status: "none"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: staleDevice, localKey: localKey),
            .reenrollStaleKey
        )

        let lockedWithLocal = DeviceInfo(
            uid: uid, locked: true, pinSet: true, keys: 1, fingerprints: [], status: "ok"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: lockedWithLocal, localKey: localKey),
            .lockedNeedsPin(hasLocalKey: true)
        )

        let lockedWithoutLocal = DeviceInfo(
            uid: uid, locked: true, pinSet: true, keys: 0, fingerprints: [], status: "none"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: lockedWithoutLocal, localKey: nil),
            .lockedNeedsPin(hasLocalKey: false)
        )

        let errorDevice = DeviceInfo(
            uid: uid, locked: false, pinSet: true, keys: 0, fingerprints: [], status: "error"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: errorDevice, localKey: localKey),
            .deviceStorageError
        )

        let freshDevice = DeviceInfo(
            uid: uid, locked: false, pinSet: true, keys: 0, fingerprints: [], status: "none"
        )
        XCTAssertEqual(
            evaluateSetupEnrollment(device: freshDevice, localKey: nil),
            .needsEnroll
        )
    }

    func testIsRevokeCompleteAcceptsOkNotFoundAndNoKeys() throws {
        let okReply = try XCTUnwrap(ReplyLine("hostauth-ok revoked n=1 left=0"))
        let notFoundReply = try XCTUnwrap(ReplyLine("hostauth-error not-found"))
        let noKeysReply = try XCTUnwrap(ReplyLine("hostauth-error no-keys"))
        let storageReply = try XCTUnwrap(ReplyLine("hostauth-error storage"))
        let integrityReply = try XCTUnwrap(ReplyLine("hostauth-error integrity"))

        XCTAssertTrue(isRevokeComplete([okReply]))
        XCTAssertTrue(isRevokeComplete([notFoundReply]))
        XCTAssertTrue(isRevokeComplete([noKeysReply]))
        XCTAssertFalse(isRevokeComplete([storageReply]))
        XCTAssertFalse(isRevokeComplete([integrityReply]))
        XCTAssertFalse(isRevokeComplete([]))
    }
}
