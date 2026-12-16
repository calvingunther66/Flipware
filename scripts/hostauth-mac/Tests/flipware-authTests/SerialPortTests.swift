import Darwin
import XCTest
@testable import flipware_auth

final class SerialPortTests: XCTestCase {
    private func writeAll(_ fd: Int32, _ text: String) {
        let bytes = Array(text.utf8)
        var offset = 0
        while offset < bytes.count {
            let n = bytes[offset...].withUnsafeBufferPointer {
                Darwin.write(fd, $0.baseAddress, $0.count)
            }
            if n < 0 {
                if errno == EINTR { continue }
                XCTFail("Darwin.write failed with errno \(errno)")
                return
            }
            offset += n
        }
    }

    func testReadUntilPromptImmediateAndAnsiStripping() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.pipe(&fds), 0)
        defer { Darwin.close(fds[1]) }

        let port = SerialPort(fd: fds[0], path: "pipe")
        writeAll(fds[1], "\u{1B}[32mhostauth-ok fp=0123456789abcdef\u{1B}[0m\r\n>: ")

        let lines = try port.readUntilPrompt(timeout: 1.0)
        XCTAssertEqual(lines, ["hostauth-ok fp=0123456789abcdef"])
    }

    func testReadUntilPromptSplitPromptAcrossReads() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.pipe(&fds), 0)

        let port = SerialPort(fd: fds[0], path: "pipe")
        let writeFd = fds[1]
        let writer = DispatchQueue(label: "serial-port-test-split-writer")
        defer {
            writer.sync {}
            Darwin.close(writeFd)
        }
        writer.async {
            usleep(5_000)
            self.writeAll(writeFd, "hostauth-info v=2\r\n>")
            usleep(5_000)
            self.writeAll(writeFd, ": ")
        }

        let start = Date()
        let lines = try port.readUntilPrompt(timeout: 1.0)
        let elapsedMs = Date().timeIntervalSince(start) * 1000.0

        XCTAssertEqual(lines, ["hostauth-info v=2"])
        XCTAssertLessThan(elapsedMs, 50.0)
    }

    func testReadUntilPromptDelayedReplyWakesImmediately() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.pipe(&fds), 0)

        let port = SerialPort(fd: fds[0], path: "pipe")
        let writeFd = fds[1]
        let writer = DispatchQueue(label: "serial-port-test-delayed-writer")
        defer {
            writer.sync {}
            Darwin.close(writeFd)
        }
        writer.async {
            usleep(30_000)
            self.writeAll(writeFd, "hostauth-ok\r\n>: ")
        }

        let start = Date()
        let lines = try port.readUntilPrompt(timeout: 2.0)
        let elapsedMs = Date().timeIntervalSince(start) * 1000.0

        XCTAssertEqual(lines, ["hostauth-ok"])
        XCTAssertLessThan(elapsedMs, 150.0)
        XCTAssertLessThanOrEqual(port.pollCallCount, 2)
    }

    func testTwoSecondIdleWaitTimesOutWithSinglePollCall() {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.pipe(&fds), 0)
        defer { Darwin.close(fds[1]) }

        let port = SerialPort(fd: fds[0], path: "pipe")
        XCTAssertThrowsError(try port.readUntilPrompt(timeout: 2.0)) { error in
            guard case SerialError.timeout = error else {
                XCTFail("Expected SerialError.timeout, got \(error)")
                return
            }
        }
        XCTAssertEqual(port.pollCallCount, 1)
    }

    func testDisconnectDuringIdleWaitThrowsIOError() {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.pipe(&fds), 0)

        let port = SerialPort(fd: fds[0], path: "pipe")
        let writeFd = fds[1]
        let writer = DispatchQueue(label: "serial-port-test-disconnect-writer")
        writer.async {
            usleep(20_000)
            Darwin.close(writeFd)
        }

        let start = Date()
        XCTAssertThrowsError(try port.readUntilPrompt(timeout: 2.0)) { error in
            guard case SerialError.io(let code) = error else {
                XCTFail("Expected SerialError.io(EIO), got \(error)")
                return
            }
            XCTAssertEqual(code, EIO)
        }
        let elapsedMs = Date().timeIntervalSince(start) * 1000.0
        XCTAssertLessThan(elapsedMs, 200.0)
    }

    func testSixSequentialCommandRoundTripsCompleteUnder50ms() throws {
        var fds: [Int32] = [-1, -1]
        XCTAssertEqual(Darwin.socketpair(AF_UNIX, SOCK_STREAM, 0, &fds), 0)
        let peerFd = fds[1]

        let port = SerialPort(fd: fds[0], path: "socketpair")
        let responderDone = DispatchSemaphore(value: 0)
        let responder = DispatchQueue(label: "serial-port-test-responder")
        responder.async {
            defer {
                Darwin.close(peerFd)
                responderDone.signal()
            }
            var pending = ""
            var chunk = [UInt8](repeating: 0, count: 256)
            for _ in 0..<6 {
                while !pending.contains("\r") {
                    let n = Darwin.read(peerFd, &chunk, chunk.count)
                    if n <= 0 { return }
                    pending += String(decoding: chunk[0..<n], as: UTF8.self)
                }
                guard let cr = pending.firstIndex(of: "\r") else { return }
                let cmd = String(pending[..<cr])
                pending = String(pending[pending.index(after: cr)...])
                self.writeAll(peerFd, "\(cmd)\r\nhostauth-ok\r\n>: ")
            }
        }

        let start = Date()
        for i in 0..<6 {
            let replies = try port.command("hostauth step \(i)", timeout: 1.0)
            XCTAssertEqual(replies.count, 1)
            XCTAssertEqual(replies[0].kind, "ok")
        }
        let elapsedMs = Date().timeIntervalSince(start) * 1000.0
        XCTAssertEqual(responderDone.wait(timeout: .now() + 2.0), .success)
        XCTAssertLessThan(elapsedMs, 50.0)
    }
}
