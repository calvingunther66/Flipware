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

    func testErrorTextTranslatesAllFirmwareTokens() throws {
        let tokens = [
            "no-keys",
            "enclave",
            "integrity",
            "rollback",
            "not-found",
            "storage",
            "backoff",
            "counter-exhausted",
            "usage",
            "no-challenge",
            "expired",
            "rp-mismatch",
            "no-presence",
            "no-verification",
            "synced-credential",
            "bad-flags",
            "counter",
            "bad-signature",
            "invalid-key",
            "duplicate",
            "full",
            "cancelled",
            "locked",
        ]
        for token in tokens {
            let reply = try XCTUnwrap(ReplyLine("hostauth-error \(token)"))
            let text = errorText([reply])
            XCTAssertTrue(
                text.hasPrefix("\(token) ("),
                "Expected plain hint for token '\(token)', got: \(text)"
            )
            XCTAssertTrue(text.hasSuffix(")"))
            XCTAssertGreaterThan(text.count, token.count + 10)
        }

        let backoffReply = try XCTUnwrap(ReplyLine("hostauth-error backoff s=30"))
        let backoffText = errorText([backoffReply])
        XCTAssertTrue(backoffText.hasPrefix("backoff s=30 ("))
        XCTAssertTrue(backoffText.contains("PIN"))

        let fullReply = try XCTUnwrap(ReplyLine("hostauth-error full max=4"))
        let fullText = errorText([fullReply])
        XCTAssertTrue(fullText.hasPrefix("full max=4 ("))
        XCTAssertTrue(fullText.contains("revoke"))
    }

    func testErrorTextHandlesUnknownTokenAndNoErrorReply() throws {
        XCTAssertEqual(errorText([]), "no answer")
        let okReply = try XCTUnwrap(ReplyLine("hostauth-ok enrolled fp=0011223344556677"))
        XCTAssertEqual(errorText([okReply]), "no answer")
        let unknownReply = try XCTUnwrap(ReplyLine("hostauth-error future-token x=1"))
        XCTAssertEqual(errorText([unknownReply]), "future-token x=1")
    }
}
