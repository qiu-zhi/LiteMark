# 打包与安装器

轻墨 LiteMark 在 Windows 上的打包目录。同一套代码有两个打包档位（`-Profile`）：

| 档位 | 编译器 | 安装器 | 产物 | 目标系统 |
| --- | --- | --- | --- | --- |
| `qt6`（默认） | Qt 6.12 MinGW（`build\`） | QtIFW 4.11 | `LiteMark-Setup-<版本>.exe` | Win10 1809+ / Win11 |
| `qt5` | Qt 5.15.2 MSVC 2019 64 位（`build-qt5\`） | QtIFW 3.2.2 | `LiteMark-Setup-<版本>-win7.exe` | Win7 SP1+ / Win8 / Win10 / Win11 |

Qt5 版用 `-DLITEMARK_USE_QT5=ON` 构建，两个档位共用一份源码。
**Win7 档位不要换 QtIFW 4.x**：它的 installerbase 基于 Qt 6，静态导入
`USER32.dll!GetPointerFrameTouchInfoHistory`，在 Win7 上一启动就报「无法找到入口」；
QtIFW 3.2.2 的静态构建模板不依赖任何 Win8+ API。
另有便携版打包脚本（同样支持 `-Profile qt5`）。

## 快速开始

```powershell
# Qt6 档位（Win10/11）完整构建：编译应用 → windeployqt → 组装 QtIFW 工程 → 生成安装包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1

# 已经编译过，只重新打包
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -SkipBuild

# Qt5 档位（Win7 通用包）
powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -Profile qt5 -SkipBuild

# 便携版（解压即用，不写注册表）
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1
powershell -ExecutionPolicy Bypass -File package\build-portable.ps1 -Profile qt5
```

产物：

| 路径 | 说明 |
| --- | --- |
| `build\out\LiteMark-Setup-<版本>.exe` | Qt6 档位单文件离线安装包（Win10/11） |
| `build\out\LiteMark-Setup-<版本>-win7.exe` | Qt5 档位单文件离线安装包（Win7 SP1+） |
| `build\stage\` | windeployqt 收集的运行时，安装包的数据源 |
| `build\ifw\` | 临时组装的 QtIFW 工程（config + packages） |

版本号从根目录 `CMakeLists.txt` 的 `project(LiteMark VERSION ...)` 读取。

## Android 打包（`build-android.ps1`）

同一套源码另有一键脚本打 arm64-v8a Release APK：编译原生库 → 裁剪部署依赖（剔除 `qmldbg_*`，
`android-extra-libs` 随包 OpenSSL 3 的 `libssl_3.so` / `libcrypto_3.so`）→ `androiddeployqt`
（createRCC + Gradle assembleRelease + 签名）→ `apksigner` 验收。

```powershell
# 本机调试 / 覆盖安装测试：显式用 Android debug.keystore 签名
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning

# 正式分发：必须提供正式 keystore（不加 -DebugSigning 时缺 keystore 会直接报错拒绝打包）
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 `
    -Keystore android\release.keystore -Alias litemark

# 指定版本号、只重跑部署/签名阶段
powershell -ExecutionPolicy Bypass -File package\build-android.ps1 `
    -VersionCode 3 -VersionName 0.1.0 -SkipBuild

# 通用参数
# -BuildDir（默认 build-android） -StageDir -OutputDir（默认 build-android\out）
# -QtAndroidDir -QtHostDir -AndroidSdk -JavaHome -Abi（默认 arm64-v8a）
# -Keystore -Alias -StorePass -KeyPass -KeystoreProps（默认 android\keystore.properties）
# -DebugSigning -SkipBuild
```

签名配置优先级：命令行参数 → `android/keystore.properties`（**不入库**，`.gitignore` 已忽略
`keystore.properties`、`*.keystore`、`*.jks`）→ 环境变量 `LITEMARK_ANDROID_KEYSTORE` /
`_KEY_ALIAS` / `_STORE_PASS` / `_KEY_PASS`（兼容 `QT_ANDROID_KEYSTORE_PATH` 等）。

- 产物：`build-android/out/LiteMark-<VersionName>-<Abi>[-debugsigned].apk`（`-DebugSigning` 时带
  `-debugsigned` 后缀，避免和正式包混淆）。
- 依赖：Qt for Android（默认 `D:\Qt6-12\6.12.0\android_arm64_v8a`）、JDK、Android SDK（build-tools
  37 / 36 / 34 任一带 `aapt`、`apksigner`、`zipalign`）、Ninja；`cmake` 与 `ninja` 需在 `PATH` 中
  （Qt 安装可先把 `D:\Qt6-12\6.12.0\mingw_64\bin` 与 `D:\Qt6-12\Tools\Ninja` 加进 `PATH`）。
- OpenSSL 3：`D:\Android\Sdk\android_openssl\ssl_3\arm64-v8a` 下的 `libssl_3.so` / `libcrypto_3.so`
  随 APK 打入（HTTPS 远程图片与更新检查用）。
- 更新源：`CMakeLists.txt` 的 `LITEMARK_UPDATE_REPO` 默认值会编译进包内（缓存中 Qt6 / Qt5 / Android
  各有值，正式发布前按渠道重配后重新配置构建目录）。
- 验收：脚本会解析 `apksigner verify --print-certs` 输出证书 DN 与 SHA-256、`aapt dump badging`
  包信息，并检查 `.so` 数量与权限列表；使用 debug 签名且指纹与历史 debug 包不同时会告警（覆盖安装
  会报签名冲突）。
- Windows PowerShell 5 注意：`$ErrorActionPreference = "Stop"` 下原生命令写到 stderr 的普通警告
  （如 javac 的 deprecation）会被当成终止错误；脚本对 `androiddeployqt` 调用段临时切回 `Continue`，
  只以退出码判定失败，并用 `finally` 恢复环境变量与 `GRADLE_OPTS`。

## 为什么不用 NSIS

NSIS 原生界面偏旧。曾尝试 [NSIS-UI-Plugin](https://github.com/sway913/NSIS-UI-Plugin)
做自定义 Qt 界面，但该插件在当前工具链下无法编译。QtIFW 自带 Qt 界面、离线安装包、
维护工具（卸载 / 升级）和文件关联操作，因此改用 QtIFW。早期搭的 `nsis/` 目录已删除。

## 目录结构

```
package/
├─ assets/                     安装器素材（make-assets.py 出 app.ico / app.png / tick.png，
│                              make-file-icon.py 出 markdown.ico / markdown.png）
├─ installer/
│  ├─ config/
│  │  ├─ config.xml            产品信息、向导样式、控制脚本
│  │  ├─ controller.qs         控制器脚本：读安装标记、默认目录、页面抬头
│  │  └─ style.qss             深色底 + 薄荷绿的安装器样式：一套抬头、一种强调色
│  └─ packages/app.litemark.LiteMark/
│     └─ meta/
│        ├─ package.xml        组件元数据 + 自定义界面文件登记
│        ├─ installscript.qs   页面装配、安装选项、旧版清理、文件关联、快捷方式、安装标记
│        ├─ targetpage.ui      「安装目录」页（路径输入 + 覆盖安装提示）
│        └─ readypage.ui       「安装选项」页（选项卡片）
├─ build/                      构建产物（已被 .gitignore 忽略，可整个删掉）
│  └─ out/LiteMark-Setup-*.exe 最终安装包；stage/、ifw/、shots/ 都是中间产物
└─ tools/
   ├─ make-assets.py           由 qml/icons/app_icon.png 生成安装器图标与安卓图标
   ├─ make-file-icon.py        由 tools/icon-src/markdown.png 母图生成 markdown.ico（白纸折角 + 青绿→蓝 md 徽标）
   ├─ icon-src/markdown.png    .md 文件图标母图（512px，已去元数据）
   ├─ openssl/                 Qt5 档位随包的 OpenSSL 1.1.1k x64 运行库与许可文本（HTTPS 远程图片用）
   ├─ stage-runtime.ps1        windeployqt + 运行时裁剪
   ├─ capture-pages.ps1        逐页截图核对界面（只截图，不安装）
   └─ flash-probe.ps1          盯启动瞬间有没有多余窗口/子进程

```

## 安装器界面

页面顺序：**欢迎 → 安装目录 → 安装摘要 → 安装 → 完成**（组件选择、许可协议、开始菜单页隐藏）。
整个向导只有一套规矩：

- **抬头只有一行**：`动作：LiteMark`，10pt、不加粗、暖灰 `#6F6A62`，
  五页都在同一位置（文字左边界 x=26）。品牌只出现在窗口标题栏的图标上，
  页面内容里不再重复放 logo。不要「眉标 / 产品名 / 说明」三行叠在一起，
  也不要给产品名加粗放大。体积、可用空间这类补充信息挂在同一行的括号里或行尾。
- **一种强调色**：薄荷绿 `#34D399` 只出现在主按钮、进度条、勾选框上。
  勾选框是自己画的（系统默认是 Windows 蓝，和强调色打架）。
- **配色跟主程序走**：背景 `#0D0D0F`、表面 `#1D1D22`、文字 `#EDEBE6`、
  次级文字 `#A3A19B`，直接取自 `qml/design/Tokens.qml` 的深色分支。
  **图标跟主程序也是同一枚**：`assets/app.png` / `app.ico` 由 `make-assets.py`
  从 `qml/icons/app_icon.png` 直接生成（2026-12-19 定稿为深墨蓝底 + 青绿渐变 M 与折角文档页的霓虹标，
  桌面安装包、exe、任务栏、标题栏、安卓桌面图标全部同一张图）。
- 内容区左边界统一 26px，窗口 640×296。

实现要点：

- 抬头由框架的标题标签承载，靠 `QWizard > QWidget > QLabel` 一条规则统一样式，
  各页文字写在 `qproperty-title` 里。
- ⚠️ QSS 里的中文会乱码，必须写成 `&#xxxxx;` 实体；纯文本（不含 `<`）的 `qproperty-text`
  不会解码实体，要用 `<span>` 包一层强制走富文本。
- ⚠️ **安装中 / 完成页的标题是运行时写死的**（英文 "Installing…"、"Creating Maintenance Tool"），
  `qproperty-title` 会被覆盖 —— 只能在 `controller.qs` 的 `PerformInstallationPageCallback` /
  `FinishedPageCallback` 里进页面时再设一次。安装中页的标题还会随阶段变化，覆盖不住。
- 图片进安装包的唯一途径是被 `config.xml` 引用：`binarycreator` **只打包引用到的素材**。
  勾选框的对勾用 `:/metadata/installer-config/tick_png`，所以 `config.xml` 里挂了一条
  `<Background>tick.png</Background>`（Modern 样式不绘制 BackgroundPixmap），纯为打包。
  - 资源名里的 `.` 会被换成 `_`（`app.png` → `app_png`），写原名加载不到。
- QSS 里 `image: url(...)` 只有**绝对资源路径**（`:/…`）能解析，相对路径一律失效。
- 安装目录页 / 安装摘要页是本项目自己的 `.ui`：裸 `QVBoxLayout`，左/右 26、上 8、下 20。
  它们的抬头同样走标题带（`installscript.qs` 里 `setPageHeading()` 设 `page.title`），
  所以位置和框架页天然一致。
- `.ui` 里的富文本必须转义（`&lt;img …&gt;`），否则 QUiLoader 直接报
  `Unexpected element html`，整页加载失败。
- 框架自带的页眉空白带用 `QWizard { qproperty-options: 2 }`（IgnoreSubTitles）+
  `QWizardPage { qproperty-subTitle: "" }` 干掉。
- 完成页那四行英文样板文案（已安装到 / 请点完成…）是冗余，用
  `max-height: 0` 压掉，只留抬头、运行勾选和完成按钮。
- **启动阶段不要起任何子进程**：`reg.exe`、`cmd`、`powershell.exe` 都是控制台程序，
  安装器窗口还没画出来就调用它们，Windows 会先建一个控制台窗口 —— 黑框就是这么来的。
  所以「有没有装过」改成读文本标记文件（`installer.readFile`，零进程）。
  覆盖安装时 QtIFW 自己处理 `TargetDirectoryInUse`，不再需要改名维护工具。
  （更根本的那一下来自安装包自身的 console 子系统，见文末「注意」。）

## 安装目录规则

1. 已经装过 → 沿用原目录；
2. D 盘是本地固定盘且存在 `D:\Program Files` → `D:\Program Files\LiteMark`；
3. 否则放 C 盘 → `C:\Program Files\LiteMark`。
   光驱、U 盘不会当成 D 盘；`D:\Program Files` 不存在时直接回落到 C 盘。
   旧版安装包误用过的 `...\Programs\LiteMark`（以及旧 Win7 档位的 `LiteMark-Win7`）
   标记会被忽略，不再沿用旧路径。

**Qt6 与 Qt5 档位共用同一个安装目录 `LiteMark`**：默认目录、安装标记
（`%LOCALAPPDATA%\LiteMark\install.txt`）、桌面/开始菜单快捷方式都不再带 `-Win7` 后缀，
安装器界面与主体包完全一致。两个档位共用同一份安装，不能并存；**切换档位可直接运行另一档位的安装包覆盖安装**，无需先手动卸载——安装收尾会按新包的 `runtime-manifest.txt` 自动清掉另一档位留下的运行库和 QML 插件，同时保留 `settings.ini`、`workspaces/`、`fonts/`、`backgrounds/` 等用户数据。（Qt5 档位仍使用 Qt 5.15，可用在 Win7 SP1+ / Win8 / Win10 / Win11。）

## 检测与覆盖安装

- **唯一一份**：靠标记文件 `%LOCALAPPDATA%\LiteMark\install.txt` 判断是否已安装，
  内容一行 `版本|安装目录`，安装完成时写入、卸载时删除；文件里指向的程序不存在时
  视为“未安装”。**为什么不用注册表**：读注册表得调 `reg.exe` 这类控制台程序，
  安装器窗口还没画出来时调它，Windows 会先建一个控制台窗口 —— 启动时那个一闪而过的
  黑框就是这么来的。`installer.readFile` 读文件不起任何进程，启动干净。
- QtIFW 只要在目标目录看到 `LiteMarkMaintenance.exe` 就拒绝安装
  （`TargetDirectoryInUse`）。`controller.qs` 在启动时用
  `setMessageBoxAutomaticAnswer("TargetDirectoryInUse", QMessageBox.Yes)`
  直接答“是”，由 QtIFW 自己覆盖安装 —— 不弹确认框、不改名、不起任何进程。
- 覆盖安装由 QtIFW 自己完成：它先替换文件，占用中的文件改名成 `*.tmpUpdate`，
  安装收尾时由 `LiteMark.exe --post-install` 清理。
  **不能**调用旧版维护工具的 `purge`：它在 Windows 上会把自己复制到临时目录，
  在后台继续删文件，与本次解压并发抢目录，装完经常缺文件。
- 打包时会在安装数据根目录生成 `runtime-manifest.txt`（本包实际带的所有文件清单）。
  `--post-install` 据此清理旧档位残留：只清理 QML/插件运行时目录里不在新清单中的文件，
  以及根目录不在新清单中的 Qt 运行库（`Qt5*.dll`/`Qt6*.dll`、图形与编译器运行库等），
  不碰用户数据、维护工具和未知文件。这样 Qt6 → Qt5 或 Qt5 → Qt6 直接覆盖安装不会混装。
- 结果：始终只有一份安装、一条“应用和功能”记录，旧目录不会残留。

## 文件关联

⚠️ 注册表里写路径**必须用反斜杠**：`DefaultIcon` 写成 `D:/Program Files/LiteMark/LiteMark.exe,0`
时资源管理器解析不到，`.md` 文件图标就是空白，「打开方式」里那一条也变成白纸。
`exePath()` 给的是正斜杠，注册前要先过 `nativePath()`；命令里的 exe 路径还要加引号
（安装路径可能带空格）。

早期开发版留下过 `LiteMark.lmdtest`、`LiteMarkTest` 两个垃圾 ProgId（其中一个把
`hello.txt` 注册成了“应用”），安装完成时会一并清掉，否则「打开方式」列表里会冒出
好几个 LiteMark。

安装收尾时由 `LiteMark.exe --post-install` 写 `HKCU\Software\Classes`：
`.md`、`.markdown`、`.mdown`、`.mkd`、`.mdwn` → `LiteMark.md`，卸载时由
`LiteMark.exe --unregister-association` 撤销并还原用户原来的图标/ProgId。
（不用 QtIFW 的 `RegisterFileType`：它写不出 `OpenWithProgids` 要求的 `REG_NONE`。）

**类型名统一写 `LiteMark`**（`LiteMark.md` 的默认值、「打开方式」的 `FriendlyAppName`、
`Capabilities` 的 `ApplicationName` 都是它；`ApplicationDescription` 用英文
`Lightweight local Markdown editor`）。中文品牌名只留在程序的「关于」对话框里，
资源管理器、开始菜单、快捷方式备注、安装向导一律 LiteMark —— 2026-12-14 用户定。

资源管理器查文件图标分两层：先看扩展名键（`.md\DefaultIcon`），没有再回落到
ProgId 的 `DefaultIcon`。只写 ProgId 时，系统里已有 `UserChoice`（例如以前把 `.md`
交给 MarkText、后来那个程序又卸载了）的机器仍会显示旧图标 / 白纸，看起来就是
“装了轻墨但 .md 图标没变”。所以安装完成时会给五个扩展名各写一份
`.ext\DefaultIcon`，指向 `<安装目录>\LiteMark.md.ico`（白纸折角 + 青绿→蓝 md 徽标、
雾蓝灰描边与深墨蓝文本线，
由 `tools/make-file-icon.py` 从 `tools/icon-src/markdown.png` 母图生成）。原图标备份在
`HKCU\Software\LiteMark\IconBackup`，卸载时恢复。

图标写完后只调用 `SHChangeNotify(SHCNE_ASSOCCHANGED)` 刷新缓存。**不要**再拉
`ie4uinit.exe -show`：它是控制台程序，会在安装流程里闪一个黑框，Win11 上该参数
也已被忽略。应用内「设置 → 文件关联 → 注册」走同一套逻辑
（`AppController::registerMarkdownAssociation`）。

> Windows 10/11 的默认打开方式由 `UserChoice` 决定，安装程序**不会**修改它，
> 也不会绕过去改系统默认程序。安装完成后用户可在「设置 → 默认应用」里选择轻墨；
> 同一扩展名第一次双击时系统也会询问。

## 其它注册表项

| 键 | 用途 |
| --- | --- |
| `%LOCALAPPDATA%\LiteMark\install.txt` | 安装标记（`版本|安装目录`），判断“已安装/装在哪”；Qt6 / Qt5 档位共用 |
| `HKCU\Software\Classes\LiteMark.md` | 文件类型 ProgId（含 `DefaultIcon`） |
| `HKCU\Software\Classes\.md` 等 | 扩展名关联；`DefaultIcon` 决定资源管理器里显示的图标（优先级高于 ProgId） |
| `HKCU\Software\Classes\Applications\LiteMark.exe` | 「打开方式」里的应用登记（名称 / 图标 / 支持的扩展名） |
| `HKCU\Software\LiteMark\Capabilities`、`HKCU\Software\RegisteredApplications\LiteMark` | Windows 11「设置 → 默认应用」按文件类型列出轻墨 |
| `HKCU\Software\LiteMark\IconBackup` | 安装前的扩展名图标备份，卸载时恢复 |
| `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\{GUID}` | QtIFW 自动写入的卸载登记项 |

## 注意

- ⚠️ **启动黑框的真正原因**：`binarycreator` 生成的安装包是 **console 子系统**的
  （`PE` 头 `Subsystem = 3`），Windows 双击它时会先建一个黑色控制台窗口，QtIFW 随后
  再把它藏起来 —— 于是“启动前一闪而过”。`build-installer.ps1` 打完包会把该字段
  改成 `2`（GUI），黑框就没了。维护工具是 QtIFW 从 installerbase 复制的，同样是
  console 子系统，安装完成时由 `LiteMark.exe --post-install` 一并改成 GUI
  （见 `FileAssociation_win.cpp` 的 `patchWindowsSubsystem`；PE32/PE32+ 的
  Subsystem 都在 OptionalHeader 起始 +68，不要按位宽改偏移）。
  排查工具：`tools\flash-probe.ps1`（列启动瞬间冒出来的新进程和窗口）。
- 安装器素材需要先运行 `python package\tools\make-assets.py`；`build-installer.ps1`
  缺素材时会直接报错。
- 样式表里的 `url(...)` 只认绝对资源路径（`:/metadata/installer-config/xxx_png`），
  相对路径解析不到 —— QtIFW 是把 `style.qss` 当字符串塞给 `setStyleSheet()` 的。
- 安装器界面还是中英混排：按钮（Next / Install / Finish）、进度页的阶段文案都是
  QtIFW 自己的英文串，本项目没有随包发 `Translations`。要彻底中文化得补 QtIFW 的
  `.qm`，并在 `config.xml` 里用 `<Translations>` 登记。
- 覆盖安装时如果旧版程序正在运行，QtIFW 会把占用中的文件改名成 `*.tmpUpdate`；
  安装完成时会尝试清理，删不掉的会在下次覆盖安装随目录一起清掉。
