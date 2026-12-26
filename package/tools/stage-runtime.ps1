#Requires -Version 5.1
<#
.SYNOPSIS
    收集 LiteMark 的运行依赖到指定目录（windeployqt + 精简）。

.DESCRIPTION
    供 build-installer.ps1 / build-portable.ps1 共用。
    只保留 Basic 控件风格和实际用到的 QML 模块，去掉 windeployqt 顺带收集的
    材质/图片/通用风格、PDF、Lottie、虚拟键盘、Quick3D、QML 调试器等。
    Qt5（5.15）与 Qt6 的运行时目录布局不同（Qt5 的 QML 模块直接放在 stage 根目录、
    目录名 QtQuick.2 / QtQuick / QtQml / Qt），裁剪清单按大版本分别处理。
    Qt5 是 MSVC 构建，windeployqt --compiler-runtime 找不到 VS 环境时不会带 CRT，
    这里额外从 VS Redist 目录复制 app-local CRT DLL。
#>
param(
    [Parameter(Mandatory = $true)][string]$Stage,
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$QtBin,
    [Parameter(Mandatory = $true)][string]$QmlDir
)

$ErrorActionPreference = "Stop"

$WindeployQt = Join-Path $QtBin "windeployqt.exe"
if (-not (Test-Path $WindeployQt)) { throw "找不到 windeployqt：$WindeployQt" }

$QtMajor = if (Test-Path (Join-Path $QtBin "Qt5Core.dll")) { 5 }
           elseif (Test-Path (Join-Path $QtBin "Qt6Core.dll")) { 6 }
           else { throw "无法从 $QtBin 判断 Qt 大版本（找不到 Qt5Core.dll / Qt6Core.dll）" }

Remove-Item $Stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $Stage | Out-Null
Copy-Item $Exe (Join-Path $Stage "LiteMark.exe") -Force

# windeployqt 会按 PATH 找同版本 Qt 的依赖库：先把目标 Qt 的 bin 放最前面；
# 同时清掉外部注入的插件/QML 搜索路径，避免把另一个 Qt 的插件卷进来。
$oldPath = $env:PATH
$oldPluginPath = $env:QT_PLUGIN_PATH
$oldQmlPath = $env:QML2_IMPORT_PATH
$env:PATH = "$QtBin;$env:PATH"
Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
Remove-Item Env:QML2_IMPORT_PATH -ErrorAction SilentlyContinue
try {
    & $WindeployQt --release --no-translations --compiler-runtime --dir $Stage `
        --qmldir $QmlDir (Join-Path $Stage "LiteMark.exe")
    if ($LASTEXITCODE -ne 0) { throw "windeployqt 失败" }
} finally {
    $env:PATH = $oldPath
    if ($null -ne $oldPluginPath) { $env:QT_PLUGIN_PATH = $oldPluginPath }
    if ($null -ne $oldQmlPath) { $env:QML2_IMPORT_PATH = $oldQmlPath }
}

function Remove-Staged([string]$Relative) {
    $path = Join-Path $Stage $Relative
    if (Test-Path $path) { Remove-Item $path -Recurse -Force }
}

if ($QtMajor -eq 6) {
    foreach ($rel in @(
            # Qt6Svg.dll 不能删：imageformats\qsvg.dll 依赖它，删了 SVG 图片就加载失败。
            "opengl32sw.dll", "Qt6Pdf.dll", "Qt6VirtualKeyboard.dll",
            "Qt6Lottie.dll", "Qt6LottieVectorImageGenerator.dll",
            "Qt6QuickVectorImage.dll", "Qt6QuickVectorImageGenerator.dll",
            "Qt6Quick3DUtils.dll", "Qt6QuickControls2Fusion.dll",
            "Qt6QuickControls2FusionStyleImpl.dll", "Qt6QuickControls2Imagine.dll",
            "Qt6QuickControls2ImagineStyleImpl.dll", "Qt6QuickControls2Material.dll",
            "Qt6QuickControls2MaterialStyleImpl.dll", "Qt6QuickControls2Universal.dll",
            "Qt6QuickControls2UniversalStyleImpl.dll", "Qt6QuickControls2FluentWinUI3.dll",
            "Qt6QuickControls2FluentWinUI3StyleImpl.dll", "Qt6QuickControls2Windows.dll",
            "Qt6QuickControls2WindowsStyleImpl.dll",
            "qmltooling", "platforminputcontexts", "networkinformation", "generic",
            "vectorimageformats", "qml\QML", "qml\Qt", "qml\QtQml\DesignSupport",
            "qml\QtQml\StateMachine", "qml\QtQml\XmlListModel",
            "qml\QtQuick\Effects", "qml\QtQuick\Pdf", "qml\QtQuick\Scene2D",
            "qml\QtQuick\Particles", "qml\QtQuick\LocalStorage", "qml\QtQuick\NativeStyle",
            "qml\QtQuick\Controls\Fusion", "qml\QtQuick\Controls\Imagine",
            "qml\QtQuick\Controls\Material", "qml\QtQuick\Controls\Universal",
            "qml\QtQuick\Controls\FluentWinUI3", "qml\QtQuick\Controls\Windows",
            "qml\QtQuick\Controls\Native",
            "imageformats\qpdf.dll", "imageformats\qtiff.dll", "imageformats\qtga.dll",
            "imageformats\qicns.dll", "imageformats\qwbmp.dll",
            "iconengines\qsvgicon.dll"
        )) {
        Remove-Staged $rel
    }
} else {
    # ---- Qt 5.15：QML 模块直接铺在 stage 根目录（QtQuick.2 / QtQuick / QtQml / Qt） ----
    foreach ($rel in @(
            # 软件 OpenGL 回退太大（~20MB）；ANGLE（libEGL/libGLESv2）留着，
            # 老显卡 / 无驱动兜底用得上。
            "opengl32sw.dll",
            # 3D / Gamepad / SQL / 其他没被程序或 QML 用到的 Qt 模块
            "Qt53DAnimation.dll", "Qt53DCore.dll", "Qt53DExtras.dll", "Qt53DInput.dll",
            "Qt53DLogic.dll", "Qt53DQuickScene2D.dll", "Qt53DRender.dll",
            "Qt5Gamepad.dll", "Qt5RemoteObjects.dll", "Qt5Sql.dll", "Qt5XmlPatterns.dll",
            "Qt5QuickParticles.dll", "Qt5Concurrent.dll",
            # 注意：Qt5Widgets.dll 不能删 —— Qt.labs.platform 的
            # qtlabsplatformplugin.dll 依赖它来弹原生文件对话框。
            "bearer", "gamepads", "geometryloaders", "renderers", "renderplugins",
            "sceneparsers", "scenegraph", "sqldrivers", "styles", "qmltooling",
            "iconengines", "QtGraphicalEffects",
            # QtQuick 下只保留 Controls.2 / Templates.2 / Layouts / Shapes / Window.2
            "QtQuick\Controls", "QtQuick\Dialogs", "QtQuick\Extras",
            "QtQuick\LocalStorage", "QtQuick\Particles.2", "QtQuick\PrivateWidgets",
            "QtQuick\Scene2D", "QtQuick\Scene3D", "QtQuick\XmlListModel",
            # QtQml 下只保留 Models.2 / WorkerScript.2
            "QtQml\RemoteObjects", "QtQml\StateMachine",
            # Qt.labs 只用到 platform（文件对话框）
            "Qt\labs\folderlistmodel", "Qt\labs\settings",
            # 没被任何图片/图标路径用到
            "imageformats\qicns.dll", "imageformats\qtga.dll",
            "imageformats\qtiff.dll", "imageformats\qwbmp.dll"
        )) {
        Remove-Staged $rel
    }

    # app-local MSVC CRT：windeployqt 在没跑 vcvars 的 shell 里找不到 VS 目录，
    # 不会带 vc_redist；直接复制 CRT DLL 到 exe 旁边，干净机器也能直接运行。
    $crtDir = $null
    if ($env:VCToolsRedistDir) {
        $try = Get-ChildItem (Join-Path $env:VCToolsRedistDir "x64\Microsoft.VC*.CRT") -Directory -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($try) { $crtDir = $try.FullName }
    }
    if (-not $crtDir) {
        $vsRoots = @(
            "${env:ProgramFiles(x86)}\Microsoft Visual Studio",
            "$env:ProgramFiles\Microsoft Visual Studio"
        ) | Where-Object { $_ -and (Test-Path $_) }
        foreach ($root in $vsRoots) {
            $redistRoots = Get-ChildItem -Path (Join-Path $root "*\*\VC\Redist\MSVC") -Directory -ErrorAction SilentlyContinue
            foreach ($rr in $redistRoots) {
                $found = Get-ChildItem -Path (Join-Path $rr.FullName "*\x64\Microsoft.VC*.CRT") -Directory -ErrorAction SilentlyContinue |
                    Where-Object { Test-Path (Join-Path $_.FullName "msvcp140.dll") } |
                    Sort-Object FullName -Descending |
                    Select-Object -First 1
                if ($found) { $crtDir = $found.FullName; break }
            }
            if ($crtDir) { break }
        }
    }
    if (-not $crtDir) {
        throw "找不到 MSVC CRT 目录（x64\Microsoft.VC*.CRT），无法补齐 Qt5 运行库；请在 vcvars64 环境里运行，或确认已安装 VS BuildTools"
    }
    foreach ($dll in @("msvcp140.dll", "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll", "concrt140.dll")) {
        $src = Join-Path $crtDir $dll
        if (Test-Path $src) { Copy-Item $src (Join-Path $Stage $dll) -Force }
    }

    # Qt 5.15 官方 Windows 构建不从 PATH/系统目录自动补齐 OpenSSL，HTTPS 运行时
    # 动态加载 libssl-1_1-x64.dll / libcrypto-1_1-x64.dll；缺了它远程图片下载会
    # 报 "TLS initialization failed"，预览只剩占位。随包放到 exe 同级目录。
    $opensslDir = Join-Path $PSScriptRoot "openssl\x64"
    foreach ($dll in @("libssl-1_1-x64.dll", "libcrypto-1_1-x64.dll")) {
        $src = Join-Path $opensslDir $dll
        if (-not (Test-Path $src)) {
            throw "找不到 Qt5 HTTPS 依赖的 OpenSSL 运行库：$src"
        }
        Copy-Item $src (Join-Path $Stage $dll) -Force
    }
}