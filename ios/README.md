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

GitHub Actions is configured for manual workflow dispatch only so development pushes do not consume hosted macOS runner minutes. Run the iOS Build and Test workflow from the Actions tab when a milestone is ready.

## Loading an application

The native host loads its embedded web application from `ios/Vader/Resources/App`. This directory is copied into the app bundle as `App/`, and `index.html` is the entry point. The complete contents of a production VaderJS `dist/` directory belong here, including generated JavaScript chunks, the `src/vader/` runtime bundle, route bundles, and public assets.

The iOS loader uses `WKWebView.loadFileURL(_:allowingReadAccessTo:)` and grants read access only to the embedded app directory. It does not load a development server or grant access to the rest of the filesystem. The checked-in app is a small bridge smoke-test fixture, not a full generated VaderJS project.

The Android production builder already follows the same basic packaging model by copying `dist/` into the APK assets directory. An iOS CLI packaging target still needs to be added to the VaderNative CLI so project builds automatically populate this resource directory.

## JavaScript bridge

The WebView receives a `window.nativeCall(command, args)` function. It sends `{ id, command, args }` to the `vaderNative` WebKit message handler and resolves with the standard response envelope:

- Success: `{ id, ok: true, data }`
- Failure: `{ id, ok: false, error: { code, message } }`

## Initial command coverage

- `system.platform`, `system.arch`, `system.hostname`, `system.version`, `system.appId`
- `paths.appData`, `paths.appConfig`, `paths.appCache`, `paths.temp`, `paths.home`, `paths.cwd`
- `fs.exists`, `fs.listDir`, `fs.mkdir`, `fs.readFile`, `fs.writeFile`, `fs.remove`, `fs.rename`, `fs.copy`, `fs.stat`

Filesystem operations are confined to the iOS app container. Relative paths resolve from the Vader application-support directory. The dispatcher resolves symbolic links before checking the container boundary so a symlink cannot be used to escape the sandbox. iOS does not permit arbitrary child-process execution, so desktop process commands will need an explicit unsupported response.

This is an early runtime scaffold, not feature parity with the Windows, Linux, or Android runtimes.
