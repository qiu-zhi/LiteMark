# 打包与安装器

轻墨 LiteMark 的打包说明，覆盖 Windows 安装包 / 便携版与 Android APK。

## 构建档位（Windows）

| 档位 | 编译器 / 构建目录 | 安装器 | 产物 | 目标系统 |
| --- | --- | --- | --- | --- |
| `qt6`（默认） | Qt 6.12 MinGW 64 位（`build\`） | QtIFW 4.11 | `LiteMark-Setup-<版本>.exe` | Windows 10 1809+ / Windows 11（64 位） |
| `qt5` | Qt 5.15.2 MSVC 2019 64 位（`build-qt5\`） | QtIFW 3.2.2 | `LiteMark-Setup-<版本>-win7.exe` | Windows 7 SP1 / Windows 8 / Windows 10 / Windows 11（仅 64 位） |

- Qt5 档位配置时加 `-DLITEMARK_USE_QT5=ON`，两档共用同一份源码。
- **Win7 档位必须使用 QtIFW 3.2.2**：QtIFW 4.x 的 installerbase 依赖 Win8+ API（`GetPointerFrameTouchInfoHistory`），在 Win7 上无法启动。
- **所有 Windows 安装包均为 64 位**；Qt6 官方不支持 32 位 Windows，当前 Win7 档位也只有 Qt 5.15 MSVC 2019 64 位构建，32 位系统无法运行。
- 版本号取自根目录 `CMakeLists.txt` 的 `project(LiteMark VERSION ...)`。

### Windows 7 SP1 64 位补丁（按顺序安装）

Windows 7 档位只支持 **Windows 7 SP1 64 位**。首次安装 LiteMark 前按以下顺序安装补丁即可，**不需要每步重启**；全部装完后再重启一次（如系统提示需要）再安装 LiteMark。补丁文件（约 62 MB）不随仓库提交，请从微软官方更新目录下载 **x64** 版本：

1. **先装 [KB4490628](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4490628)（服务堆栈更新 / SSU）**：为后续更新提供较新的服务堆栈；不先装它，再装 SHA-2 更新可能失败。选择「Windows 7 x64」的 `windows6.1-kb4490628-x64_*.msu`（约 9.1 MB）。
2. **再装 [KB4474419](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4474419)（v3，SHA-2 代码签名支持）**：Windows 7 SP1 默认缺少 SHA-2 签名支持，缺少它会导致新版安装包、系统更新或程序的签名校验失败。选择「Windows 7 x64」的 `windows6.1-kb4474419-v3-x64_*.msu`（约 53.3 MB）。
3. **最后按需装 [KB2999226](https://www.catalog.update.microsoft.com/Search.aspx?q=KB2999226)（Universal CRT）**：Qt5 / MSVC 2019 运行库依赖 Universal CRT；若系统已安装 VC++ 2015–2022 x64 运行库或已通过系统更新获得，可跳过。

说明：

- **VC 运行库不能替代系统补丁**：VS 2005 / VC++ 2005 运行库对这几个补丁都无效；VC++ 2015–2022 x64 运行库最多只能覆盖 KB2999226 对应的 Universal CRT 部分，仍替代不了 **KB4490628**（服务堆栈更新）和 **KB4474419**（SHA-2 签名支持），这两个补丁必须按顺序单独安装。
- 64 位系统请下载文件名带 `-x64` 的补丁；带 `-x86` 的补丁仅适用于 32 位系统，这里不需要。
- 32 位 Windows 7 没有对应安装包；如需支持，需要单独准备 Qt 5.15 的 32 位工具链、32 位 OpenSSL / QtIFW 重新构建，且 32 位进程地址空间有限，大文件能力会明显受限。

## Windows 安装包

前置环境：

- Qt 6 档位：Qt 6.12 MinGW 64 位、QtIFW 4.11。
- Qt 5 档位：Qt 5.15.2 MSVC 2019 64 位、QtIFW 3.2.2、VS 2022 Build Tools（提供 MSVC CRT 运行库）。
- Python（仅重新生成安装器素材时需要）；`cmake`、`ninja` 在 `PATH` 中。

> 仓库不包含任何本机绝对路径。Qt 与 QtIFW 可以安装在任何目录，打包时用
> `-QtBin`（Qt 的 `bin` 目录）和 `-IfwDir`（QtIFW 根目录）指定实际位置；
> 下面占位符均替换为本机安装路径：`<Qt6>` = Qt6 安装根目录（其下为
> `6.12.0\mingw_64`、`6.12.0\android_arm64_v8a`），`<Qt5>` = Qt5 安装根目录
> （其下为 `5.15.2\msvc2019_64`），`<QtIFW4>` / `<QtIFW3>` = QtIFW 4.11 / 3.2.2 根目录。

```powershell
# Qt6 档位（Win10/11）完整流程：编译 → windeployqt → 组装 QtIFW 工程 → 生成安装包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 `
    -QtBin "<Qt6>\6.12.0\mingw_64\bin" -IfwDir "<QtIFW4>"

# 已编译，只重新打包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -SkipBuild `
    -QtBin "<Qt6>\6.12.0\mingw_64\bin" -IfwDir "<QtIFW4>"

# Qt5 档位（Win7 SP1 64 位通用包）：先在 vcvars64 环境中 cmake --build build-qt5，再跳过编译打包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -Profile qt5 -SkipBuild `
    -QtBin "<Qt5>\5.15.2\msvc2019_64\bin" -IfwDir "<QtIFW3>"

# 便携版（解压即用，不写注册表）
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1 `
    -QtBin "<Qt6>\6.12.0\mingw_64\bin"
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1 -Profile qt5 `
    -QtBin "<Qt5>\5.15.2\msvc2019_64\bin"
```

可用参数：`-Profile qt6|qt5`、`-Version`、`-BuildDir`、`-QtBin`、`-IfwDir`、`-SkipBuild`（`build-installer.ps1`）；`build-portable.ps1` 支持 `-Profile`、`-Version`、`-BuildDir`、`-QtBin`、`-SkipBuild`。

产物：

| 路径 | 说明 |
| --- | --- |
| `package\build\out\LiteMark-Setup-<版本>.exe` | Qt6 档位单文件离线安装包 |
| `package\build\out\LiteMark-Setup-<版本>-win7.exe` | Qt5 档位单文件离线安装包 |
| `package\build\out\LiteMark-Portable-<版本>.zip` / `...-win7.zip` | 便携版 |
| `package\build\stage\`、`package\build\ifw\` | 运行时暂存与临时 QtIFW 工程（可删除） |

打包要点：

- `package\tools\stage-runtime.ps1` 负责 `windeployqt`、运行时裁剪与 app-local MSVC CRT；Qt5 档位还会从 `package\tools\openssl\x64\` 复制 `libssl-1_1-x64.dll` / `libcrypto-1_1-x64.dll`（供 HTTPS 远程图片），该目录的 DLL 不入库，需从 Qt 工具链 `qt.tools.openssl` 获取（见目录内 `README.md`）。
- 缺少安装器素材时先运行：`python package\tools\make-assets.py`（生成 `package\assets\`），`python package\tools\make-file-icon.py`（生成 `.md` 文件图标）。
- 两个档位共用安装目录 `LiteMark` 与同一份用户数据；覆盖安装时由包内 `runtime-manifest.txt` 自动清理上一档位残留的运行库和 QML 插件，保留 `settings.ini`、`workspaces/`、`fonts/`、`backgrounds/`。
- 打包脚本自动完成文件关联注册所需的图标/清单处理、PE 子系统改为 GUI（消除安装器启动黑框）以及安装收尾清理，无需手工修改产物。

## Android APK

前置环境：

- Qt for Android arm64-v8a 与对应的桌面 Qt Host（分别用 `-QtAndroidDir`、`-QtHostDir` 指定，对应 `<Qt6>\6.12.0\android_arm64_v8a` 与 `<Qt6>\6.12.0\mingw_64`）。
- JDK 17+（可用 `JAVA_HOME` 或 `-JavaHome` 指定）、Android SDK（需 `build-tools` 37.0.0 / 36.0.0 / 34.0.0 之一；可用 `ANDROID_SDK_ROOT` / `ANDROID_HOME` 或 `-AndroidSdk` 指定）、Ninja；`cmake`、`ninja` 在 `PATH` 中。
- OpenSSL 3：`<AndroidSdk>\android_openssl\ssl_3\arm64-v8a\` 下的 `libssl_3.so` / `libcrypto_3.so`（可通过 `OPENSSL_ROOT_DIR` 指定），随 APK 打包以支持 HTTPS。

```powershell
# 本机调试 / 覆盖测试：使用 Android debug.keystore 签名（产物带 -debugsigned）
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64"

# 正式分发：必须提供正式 keystore（不加 -DebugSigning 且缺 keystore 会拒绝打包）
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64" `
    -Keystore android\release.keystore -Alias litemark

# 只重跑部署 / 签名阶段
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning -SkipBuild `
    -QtAndroidDir "<Qt6>\6.12.0\android_arm64_v8a" -QtHostDir "<Qt6>\6.12.0\mingw_64"
```

- 常用参数：`-BuildDir`（默认 `build-android`）、`-StageDir`、`-OutputDir`（默认 `build-android\out`）、`-VersionCode`、`-VersionName`、`-Abi`、`-QtAndroidDir`、`-QtHostDir`、`-AndroidSdk`、`-JavaHome`、`-Keystore`、`-Alias`、`-StorePass`、`-KeyPass`、`-KeystoreProps`、`-DebugSigning`、`-SkipBuild`。
- 签名配置优先级：命令行参数 → `android\keystore.properties`（不入库）→ 环境变量 `LITEMARK_ANDROID_KEYSTORE` / `_KEY_ALIAS` / `_STORE_PASS` / `_KEY_PASS`。
- 产物：`build-android\out\LiteMark-<VersionName>-<Abi>[-debugsigned].apk`。脚本会校验签名证书、包名/版本、`.so` 数量与权限，并剔除 `qmldbg_*` 调试插件。

## 目录结构

```
package/
├─ assets/                     安装器与文件图标素材（make-assets.py / make-file-icon.py 生成）
├─ installer/
│  ├─ config/                  QtIFW 配置：config.xml、controller.qs、style.qss
│  └─ packages/app.litemark.LiteMark/meta/
│                              package.xml、installscript.qs、targetpage.ui、readypage.ui
├─ tools/
│  ├─ stage-runtime.ps1        windeployqt + 运行时裁剪 + CRT / OpenSSL 补齐
│  ├─ make-assets.py           生成安装器图标与安卓图标
│  ├─ make-file-icon.py        生成 .md 文件图标
│  ├─ openssl/                 Qt5 档位 OpenSSL 1.1.1k x64 运行库与许可（DLL 不入库）
│  ├─ capture-pages.ps1        安装器逐页截图核对
│  └─ flash-probe.ps1          检查安装器启动瞬间的窗口 / 子进程
├─ build-installer.ps1         Windows 安装包（qt6 / qt5）
├─ build-portable.ps1          Windows 便携版
└─ build-android.ps1           Android APK
```
