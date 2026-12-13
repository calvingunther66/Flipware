import XCTest
@testable import flipware_auth

final class HostAuthValidationTests: XCTestCase {
    private func assertInvalidUID<T>(
        _ uid: String,
        _ expression: @autoclosure () throws -> T,
        file: StaticString = #filePath,
        line: UInt = #line
    ) {
        XCTAssertThrowsError(try expression(), "Expected invalidUID for '\(uid)'", file: file, line: line) { error in
            guard case KeyStoreError.invalidUID = error else {
                XCTFail("Expected KeyStoreError.invalidUID for '\(uid)', got \(error)", file: file, line: line)
                return
            }
        }
    }

    func testIsValidUIDAcceptsExact16LowercaseHex() {
        XCTAssertTrue(HostAuth.isValidUID("0123456789abcdef"))
        XCTAssertTrue(HostAuth.isValidUID("0000000000000000"))
        XCTAssertTrue(HostAuth.isValidUID("fedcba9876543210"))
    }

    func testIsValidUIDRejectsInvalidAndTraversalStrings() {
        let invalid = [
            "../../canary",
            "../grant",
            "abc/def",
            "0123456789ABCDEF",
            "0123456789abcde",
            "0123456789abcdef0",
            "",
            "0123456789abcde ",
            " 0123456789abcde",
            "0123456789abcde\0",
            "0123456789abcde.",
            "0123456789abcdeg",
        ]
        for uid in invalid {
            XCTAssertFalse(HostAuth.isValidUID(uid), "Expected isValidUID to reject '\(uid)'")
        }
    }

    func testKeyStoreURLAcceptsValidUIDWithinDirectory() throws {
        let uid = "0123456789abcdef"
        let url = try KeyStore.url(uid: uid)
        XCTAssertEqual(url.lastPathComponent, "\(uid).json")
        XCTAssertEqual(
            url.standardizedFileURL.deletingLastPathComponent(),
            KeyStore.directory.standardizedFileURL
        )
    }

    func testKeyStoreURLRejectsTraversalAndInvalidUIDs() {
        let invalid = [
            "../../canary",
            "../grant",
            "abc/def",
            "0123456789ABCDEF",
            "0123456789abcde",
            "0123456789abcdef0",
            "",
            "0123456789abcde\0",
        ]
        for uid in invalid {
            assertInvalidUID(uid, try KeyStore.url(uid: uid))
        }
    }

    func testGrantResolveUIDLowercasesAndValidates() throws {
        XCTAssertEqual(try Grant.resolveUID("0123456789abcdef"), "0123456789abcdef")
        XCTAssertEqual(try Grant.resolveUID("0123456789ABCDEF"), "0123456789abcdef")
        assertInvalidUID("../../canary", try Grant.resolveUID("../../canary"))
        assertInvalidUID("../grant", try Grant.resolveUID("../grant"))
        assertInvalidUID("abc/def", try Grant.resolveUID("abc/def"))
        assertInvalidUID("0123456789abcde", try Grant.resolveUID("0123456789abcde"))
    }
}
