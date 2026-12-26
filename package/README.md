# 打包与安装器

轻墨 LiteMark 的打包说明，覆盖 Windows 安装包 / 便携版与 Android APK。

## 构建档位（Windows）

| 档位 | 编译器 / 构建目录 | 安装器 | 产物 | 目标系统 |
| --- | --- | --- | --- | --- |
| `qt6`（默认） | Qt 6.12 MinGW（`build\`） | QtIFW 4.11 | `LiteMark-Setup-<版本>.exe` | Win10 1809+ / Win11 |
| `qt5` | Qt 5.15.2 MSVC 2019 64 位（`build-qt5\`） | QtIFW 3.2.2 | `LiteMark-Setup-<版本>-win7.exe` | Win7 SP1+ / Win8 / Win10 / Win11 |

- Qt5 档位配置时加 `-DLITEMARK_USE_QT5=ON`，两档共用同一份源码。
- **Win7 档位必须使用 QtIFW 3.2.2**：QtIFW 4.x 的 installerbase 依赖 Win8+ API（`GetPointerFrameTouchInfoHistory`），在 Win7 上无法启动。
- Win7 SP1 需提前安装补丁：`KB4490628`（服务堆栈更新）、`KB4474419`（v3，SHA-2 代码签名支持）、`KB2999226`（Universal CRT）。
- 版本号取自根目录 `CMakeLists.txt` 的 `project(LiteMark VERSION ...)`。

## Windows 安装包

前置环境（脚本默认路径，可用参数覆盖）：

- Qt 6 档位：Qt 6.12 MinGW 64 位、QtIFW 4.11。
- Qt 5 档位：Qt 5.15.2 MSVC 2019 64 位、QtIFW 3.2.2、VS 2022 Build Tools（提供 MSVC CRT 运行库）。
- Python（仅重新生成安装器素材时需要）；`cmake`、`ninja` 在 `PATH` 中。

```powershell
# Qt6 档位（Win10/11）完整流程：编译 → windeployqt → 组装 QtIFW 工程 → 生成安装包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1

# 已编译，只重新打包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -SkipBuild

# Qt5 档位（Win7 通用包）：先在 vcvars64 环境中 cmake --build build-qt5，再跳过编译打包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -Profile qt5 -SkipBuild

# 便携版（解压即用，不写注册表）
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1 -Profile qt5
```

可用参数：`-Profile qt6|qt5`、`-Version`、`-BuildDir`、`-QtBin`、`-IfwDir`、`-SkipBuild`（`build-installer.ps1`）；`build-portable.ps1` 支持 `-Profile`、`-Version`、`-BuildDir`、`-QtBin`、`-SkipBuild`。

默认工具路径：

- Qt6：`D:\Qt6-12\6.12.0\mingw_64\bin`，QtIFW：`D:\Qt6-12\Tools\QtInstallerFramework\4.11`
- Qt5：`D:\Qt\5.15.2\msvc2019_64\bin`，QtIFW：`D:\Qt\Tools\QtInstallerFramework\3.2.2`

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

- Qt for Android arm64-v8a（默认 `D:\Qt6-12\6.12.0\android_arm64_v8a`）与 Qt Host（默认 `D:\Qt6-12\6.12.0\mingw_64`）。
- JDK 17+、Android SDK（需 `build-tools` 37.0.0 / 36.0.0 / 34.0.0 之一）、Ninja；`cmake`、`ninja` 在 `PATH` 中。
- OpenSSL 3：`<AndroidSdk>\android_openssl\ssl_3\arm64-v8a\` 下的 `libssl_3.so` / `libcrypto_3.so`（可通过 `OPENSSL_ROOT_DIR` 指定），随 APK 打包以支持 HTTPS。

```powershell
# 本机调试 / 覆盖测试：使用 Android debug.keystore 签名（产物带 -debugsigned）
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning

# 正式分发：必须提供正式 keystore（不加 -DebugSigning 且缺 keystore 会拒绝打包）
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 `
    -Keystore android\release.keystore -Alias litemark

# 只重跑部署 / 签名阶段
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning -SkipBuild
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
