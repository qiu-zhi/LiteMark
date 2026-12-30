# Packaging and Installer

Packaging notes for LiteMark, covering the Windows installer and Android APK.

## Build profiles (Windows)

| Profile | Compiler / build directory | Installer | Output | Target system |
| --- | --- | --- | --- | --- |
| `qt6` (default) | Qt 6.12 MinGW 64-bit (`build\`) | QtIFW 4.11 | `LiteMark-Setup-<version>.exe` | Windows 10 1809+ / Windows 11 (64-bit) |
| `qt5` | Qt 5.15.2 MSVC 2019 64-bit (`build-qt5\`) | QtIFW 3.2.2 | `LiteMark-Setup-<version>-win7.exe` | Windows 7 SP1 / Windows 8 / Windows 10 / Windows 11 (64-bit only) |

- Configure the Qt5 profile with `-DLITEMARK_USE_QT5=ON`; both profiles share the same source tree.
- **The Win7 profile must use QtIFW 3.2.2**: the installerbase from QtIFW 4.x depends on Win8+ APIs (`GetPointerFrameTouchInfoHistory`) and cannot start on Win7.
- **All Windows installers are 64-bit**; Qt 6 does not officially support 32-bit Windows, and the current Win7 profile is also a Qt 5.15 MSVC 2019 64-bit build, so 32-bit systems cannot run it.
- The version number comes from `project(LiteMark VERSION ...)` in the root `CMakeLists.txt`.

### Windows 7 SP1 64-bit updates (install in order)

Only Windows 7 SP1 64-bit is supported. The update files are not bundled; download the **x64** versions from the Microsoft Update Catalog and install them in order below. **No restart is required between steps**:

1. [KB4490628](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4490628): Servicing Stack Update (SSU)
2. [KB4474419](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4474419): v3, SHA-2 code signing support
3. [KB2999226](https://www.catalog.update.microsoft.com/Search.aspx?q=KB2999226): Universal CRT, if needed; skip it if the VC++ 2015–2022 x64 runtime is already installed

The VC runtime cannot replace KB4490628 / KB4474419; there is no 32-bit Windows installer (a 32-bit toolchain build would be needed separately).

## Windows installer

Prerequisites:

- Qt 6 profile: Qt 6.12 MinGW 64-bit and QtIFW 4.11.
- Qt 5 profile: Qt 5.15.2 MSVC 2019 64-bit, QtIFW 3.2.2, and VS 2022 Build Tools (for the MSVC CRT runtime).
- Python (only needed when regenerating installer assets); `cmake` and `ninja` must be on `PATH`.

> The repository contains no machine-specific absolute paths. Qt and QtIFW can be installed
> in any directory; pass their actual locations with `-QtBin` (the Qt `bin` directory) and
> `-IfwDir` (the QtIFW root). Replace the placeholders below with your local install paths:
> `<Qt6>` is the Qt6 installation root (containing `6.12.0\mingw_64` and
> `6.12.0\android_arm64_v8a`), `<Qt5>` is the Qt5 installation root (containing
> `5.15.2\msvc2019_64`), and `<QtIFW4>` / `<QtIFW3>` are the QtIFW 4.11 / 3.2.2 roots.

```powershell
# Qt6 profile (Win10/11) full flow: build -> windeployqt -> assemble QtIFW project -> build installer
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 `
    -QtBin "<Qt6>\6.12.0\mingw_64\bin" -IfwDir "<QtIFW4>"

# Already built; repackage only
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -SkipBuild `
    -QtBin "<Qt6>\6.12.0\mingw_64\bin" -IfwDir "<QtIFW4>"

# Qt5 profile (universal package for Win7 SP1 64-bit): first run cmake --build build-qt5 in a vcvars64 environment, then package with -SkipBuild
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -Profile qt5 -SkipBuild `
    -QtBin "<Qt5>\5.15.2\msvc2019_64\bin" -IfwDir "<QtIFW3>"
```

Available parameters: `-Profile qt6|qt5`, `-Version`, `-BuildDir`, `-QtBin`, `-IfwDir`, `-SkipBuild`.

Outputs:

| Path | Description |
| --- | --- |
| `package\build\out\LiteMark-Setup-<version>.exe` | Qt6 profile single-file offline installer |
| `package\build\out\LiteMark-Setup-<version>-win7.exe` | Qt5 profile single-file offline installer |
| `package\build\stage\`, `package\build\ifw\` | Runtime staging and temporary QtIFW project (safe to delete) |

Packaging notes:

- `package\tools\stage-runtime.ps1` runs `windeployqt`, trims the runtime, and collects the app-local MSVC CRT. The Qt5 profile also copies `libssl-1_1-x64.dll` / `libcrypto-1_1-x64.dll` from `package\tools\openssl\x64\` (for HTTPS remote images). DLLs in that directory are not tracked in the repository; obtain them from the Qt toolchain package `qt.tools.openssl` (see the `README.md` in that directory).
- If installer assets are missing, generate them first: `python package\tools\make-assets.py` (creates `package\assets\`), and `python package\tools\make-file-icon.py` (creates the `.md` file icon).
- Both profiles share the installation directory `LiteMark` and the same user data; on upgrade, `runtime-manifest.txt` inside the package automatically removes runtime libraries and QML plugins left over from the previous profile, while keeping `settings.ini`, `workspaces/`, `fonts/`, and `backgrounds/`.
- The packaging script automatically handles the icon/manifest work required for file association registration, switches the PE subsystem to GUI (removing the console flash at installer startup), and performs post-install cleanup. No manual edits to the output are needed.
- The installer pages support Simplified Chinese / Traditional Chinese / English: Simplified Chinese is the source text; at packaging time, Qt's `lrelease` compiles the `.ts` files under `installer\translations\` into `.qm` files placed in the component meta. QtIFW automatically loads the one matching the system's preferred UI language, falling back to Simplified Chinese if none matches. For Traditional Chinese, it also generates the `zh-Hant.qm` alias (Qt 6 `zh-Hant-*`) and the `zh-TW/zh-HK/zh-MO.qm` aliases (Qt 5 regional tags).

## Android APK

Prerequisites:

- Qt for Android arm64-v8a and the corresponding desktop Qt host (specify them with `-QtAndroidDir` and `-QtHostDir`, corresponding to `<Qt6>\6.12.0\android_arm64_v8a` and `<Qt6>\6.12.0\mingw_64`).
- JDK 17+ (use `JAVA_HOME` or `-JavaHome`), the Android SDK (one of `build-tools` 37.0.0 / 36.0.0 / 34.0.0 is required; use `ANDROID_SDK_ROOT` / `ANDROID_HOME` or `-AndroidSdk`), and Ninja; `cmake` and `ninja` must be on `PATH`.
- OpenSSL 3: `libssl_3.so` / `libcrypto_3.so` under `<AndroidSdk>\android_openssl\ssl_3\arm64-v8a\` (can be overridden with `OPENSSL_ROOT_DIR`), bundled into the APK to support HTTPS.

```powershell
# Local debugging / upgrade testing: signed with the Android debug.keystore (output includes -debugsigned)
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64"

# Official distribution: a release keystore is required (packaging refuses without one when -DebugSigning is not set)
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64" `
    -Keystore android\release.keystore -Alias litemark

# Re-run the deploy / signing stage only
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning -SkipBuild `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64"
```

- Common parameters: `-BuildDir` (default `build-android`), `-StageDir`, `-OutputDir` (default `build-android\out`), `-VersionCode`, `-VersionName`, `-Abi`, `-QtAndroidDir`, `-QtHostDir`, `-AndroidSdk`, `-JavaHome`, `-Keystore`, `-Alias`, `-StorePass`, `-KeyPass`, `-KeystoreProps`, `-DebugSigning`, `-SkipBuild`.
- Signing configuration priority: command-line parameters → `android\keystore.properties` (not tracked) → environment variables `LITEMARK_ANDROID_KEYSTORE` / `_KEY_ALIAS` / `_STORE_PASS` / `_KEY_PASS`.
- Output: `build-android\out\LiteMark-<VersionName>-<Abi>[-debugsigned].apk`. The script verifies the signing certificate, package name/version, `.so` count and permissions, and strips `qmldbg_*` debug plugins.

## Directory layout

```
package/
├─ assets/                     Installer and file icon assets (generated by make-assets.py / make-file-icon.py)
├─ installer/
│  ├─ config/                  QtIFW config: config.xml, controller.qs, style.qss
│  ├─ packages/app.litemark.LiteMark/meta/
│  │                           package.xml, installscript.qs, targetpage.ui, readypage.ui
│  └─ translations/            Installer translation sources: en.ts, zh_TW.ts (.qm generated at packaging time)
├─ tools/
│  ├─ stage-runtime.ps1        windeployqt + runtime trimming + CRT / OpenSSL completion
│  ├─ make-assets.py           Generates installer icons and Android icons
│  ├─ make-file-icon.py        Generates the .md file icon
│  ├─ openssl/                 Qt5 profile OpenSSL 1.1.1k x64 runtime and license (DLLs not tracked)
│  ├─ capture-pages.ps1        Captures each installer page for verification
│  └─ flash-probe.ps1          Checks the installer's window / child process at startup
├─ build-installer.ps1         Windows installer (qt6 / qt5)
└─ build-android.ps1           Android APK
```
