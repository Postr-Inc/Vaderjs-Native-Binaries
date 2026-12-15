import XCTest
@testable import Vader

final class NativeDispatcherTests: XCTestCase {
    private let dispatcher = VaderNativeDispatcher()

    func testPlatformReportsIOS() throws {
        let result = try dispatcher.dispatch(command: "system.platform", args: [:])
        XCTAssertEqual(result as? String, "ios")
    }

    func testAppDataPathIsInsideSandbox() throws {
        let result = try dispatcher.dispatch(command: "paths.appData", args: [:])
        let path = try XCTUnwrap(result as? String)
        XCTAssertTrue(path.hasPrefix(NSHomeDirectory()))
        XCTAssertTrue(FileManager.default.fileExists(atPath: path))
    }

    func testFilesystemWriteReadAndRemove() throws {
        let filename = "vader-test-\(UUID().uuidString).txt"
        let contents = "VaderJS iOS bridge test"

        _ = try dispatcher.dispatch(
            command: "fs.writeFile",
            args: ["path": filename, "content": contents]
        )

        let readBack = try dispatcher.dispatch(
            command: "fs.readFile",
            args: ["path": filename]
        )
        XCTAssertEqual(readBack as? String, contents)

        let exists = try dispatcher.dispatch(
            command: "fs.exists",
            args: ["path": filename]
        )
        XCTAssertEqual(exists as? Bool, true)

        _ = try dispatcher.dispatch(
            command: "fs.remove",
            args: ["path": filename]
        )
    }

    func testFilesystemRejectsPathsOutsideAppContainer() {
        XCTAssertThrowsError(
            try dispatcher.dispatch(
                command: "fs.exists",
                args: ["path": "/etc/passwd"]
            )
        ) { error in
            XCTAssertEqual((error as? VaderNativeError)?.code, "PATH_OUTSIDE_SANDBOX")
        }
    }

    func testFilesystemRejectsSymlinkEscapingAppContainer() throws {
        let appData = try XCTUnwrap(
            try dispatcher.dispatch(command: "paths.appData", args: [:]) as? String
        )
        let linkName = "vader-sandbox-link-\\(UUID().uuidString)"
        let linkURL = URL(fileURLWithPath: appData).appendingPathComponent(linkName)

        try FileManager.default.createSymbolicLink(
            at: linkURL,
            withDestinationURL: URL(fileURLWithPath: "/etc", isDirectory: true)
        )
        defer { try? FileManager.default.removeItem(at: linkURL) }

        XCTAssertThrowsError(
            try dispatcher.dispatch(
                command: "fs.exists",
                args: ["path": "\\(linkName)/passwd"]
            )
        ) { error in
            XCTAssertEqual((error as? VaderNativeError)?.code, "PATH_OUTSIDE_SANDBOX")
        }
    }
}
