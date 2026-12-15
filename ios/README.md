# VaderJS for iOS

The iOS target hosts VaderJS inside WKWebView and exposes native functionality through the same JSON request/response contract used by the desktop native runtimes.

## Build

The Xcode project is generated from the root project.yml using XcodeGen.

Requirements:

- macOS
- Xcode with an iOS Simulator runtime
- XcodeGen

```sh
brew install xcodegen
xcodegen generate --spec project.yml
xcodebuild -project Vader.xcodeproj -scheme Vader -sdk iphonesimulator CODE_SIGNING_ALLOWED=NO build
```

GitHub Actions runs this simulator build on a hosted macOS runner for pushes to main, ios/** branches, pull requests, and manual workflow dispatches.

## JavaScript bridge

The WebView receives a window.nativeCall(command, args) function. It sends { id, command, args } to the vaderNative WebKit message handler and resolves with the standard response envelope:

- Success: { id, ok: true, data }
- Failure: { id, ok: false, error: { code, message } }

## Initial command coverage

- system.platform, system.arch, system.hostname, system.version, system.appId
- paths.appData, paths.appConfig, paths.appCache, paths.temp, paths.home, paths.cwd
- fs.exists, fs.listDir, fs.mkdir, fs.readFile, fs.writeFile, fs.remove, fs.rename, fs.copy, fs.stat

Filesystem operations are confined to the iOS app container. Relative paths resolve from the Vader application-support directory. iOS does not permit arbitrary child-process execution, so desktop process commands will need an explicit unsupported response.

This is the first scaffold, not feature parity with the Windows and Linux runtimes yet.
