#Requires -Version 5.1
<#
.SYNOPSIS
    构建轻墨 LiteMark 的 Windows 安装包（Qt Installer Framework）。

.DESCRIPTION
    步骤：
      1. 编译 build/LiteMark.exe（可用 -SkipBuild 跳过）
      2. 用 windeployqt 收集 Qt 运行时到 package/build/stage
      3. 组装 QtIFW 工程（config + packages）并同步版本号
      4. binarycreator 生成单文件离线安装包

    打包档位 -Profile：
      qt6（默认）Qt 6 + QtIFW 4.x  → Win10 1809+ / Win11
      qt5        Qt 5.15 + QtIFW 3.x → Win7 SP1+ / Win8 / Win10 / Win11
      （QtIFW 4.x 的 installerbase 静态导入 Win8+ 才有的 GetPointerFrameTouchInfoHistory，
        Win7 上根本启动不了，所以 Win7 必须走 qt5 档位。）

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File package\build-installer.ps1
    powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -SkipBuild
    powershell -ExecutionPolicy Bypass -File package\build-installer.ps1 -Profile qt5
#>
param(
    [string]$Version = "",
    # 打包档位：qt6（Win10/11）| qt5（Win7 及以上的通用包）
    [ValidateSet("qt6", "qt5")]
    [string]$Profile = "qt6",
    # Qt 的 bin 目录（必填，用 -QtBin 指定）
    [string]$QtBin = "",
    # QtIFW 根目录（必填，用 -IfwDir 指定）
    [string]$IfwDir = "",
    [string]$BuildDir = "",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$IsQt5 = ($Profile -eq "qt5")

$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Repo = (Resolve-Path (Join-Path $Here "..")).Path
if (-not $QtBin) {
    throw "缺少 -QtBin：请指定 Qt 的 bin 目录（如 <Qt安装目录>\6.12.0\mingw_64\bin 或 5.15.2\msvc2019_64\bin）"
}
if (-not $IfwDir) {
    throw "缺少 -IfwDir：请指定 Qt Installer Framework 根目录"
}
if (-not $BuildDir) { $BuildDir = Join-Path $Repo $(if ($IsQt5) { "build-qt5" } else { "build" }) }
$BuildDir = (Resolve-Path $BuildDir).Path

if (-not $Version) {
    $cmake = Get-Content (Join-Path $Repo "CMakeLists.txt") -Raw
    if ($cmake -match 'project\(\s*LiteMark\s+VERSION\s+([0-9.]+)') {
        $Version = $Matches[1]
    } else {
        throw "无法从 CMakeLists.txt 读取版本号，请用 -Version 指定"
    }
}

$WindeployQt = Join-Path $QtBin "windeployqt.exe"
$BinaryCreator = Join-Path $IfwDir "bin\binarycreator.exe"
$LRelease = Join-Path $QtBin "lrelease.exe"
foreach ($tool in @($WindeployQt, $BinaryCreator, $LRelease)) {
    if (-not (Test-Path $tool)) { throw "找不到工具：$tool" }
}

$Exe = Join-Path $BuildDir "LiteMark.exe"
if (-not $SkipBuild) {
    Write-Host "==> 编译应用" -ForegroundColor Cyan
    & cmake --build $BuildDir
    if ($LASTEXITCODE -ne 0) { throw "cmake --build 失败" }
}
if (-not (Test-Path $Exe)) { throw "找不到 $Exe，请先编译或用 -SkipBuild 指定正确的 -BuildDir" }

# ---- 1. 收集运行时 ----
$Stage = Join-Path $Here "build\stage"
Write-Host "==> 收集 Qt 运行时到 $Stage" -ForegroundColor Cyan
& (Join-Path $Here "tools\stage-runtime.ps1") -Stage $Stage -Exe $Exe -QtBin $QtBin -QmlDir (Join-Path $Repo "qml")

# ---- 2. 组装 QtIFW 工程 ----
Write-Host "==> 组装安装器工程" -ForegroundColor Cyan
$Ifw = Join-Path $Here "build\ifw"
Remove-Item $Ifw -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $Ifw "config") | Out-Null
New-Item -ItemType Directory -Force (Join-Path $Ifw "packages") | Out-Null
Copy-Item (Join-Path $Here "installer\config\*") (Join-Path $Ifw "config") -Recurse -Force

# QtIFW 3.x（Win7 档位）不认识 <WizardShowPageList>（4.x 的配置项），写了 binarycreator 会直接报错
if ($IsQt5) {
    $cfgPath = Join-Path $Ifw "config\config.xml"
    $cfgText = [System.IO.File]::ReadAllText($cfgPath, [System.Text.Encoding]::UTF8)
    $cfgText = $cfgText -replace '(?s)[ \t]*<WizardShowPageList>.*?</WizardShowPageList>[ \t]*\r?\n', ''
    [System.IO.File]::WriteAllText($cfgPath, $cfgText, (New-Object System.Text.UTF8Encoding($false)))
}
Copy-Item (Join-Path $Here "installer\packages\*") (Join-Path $Ifw "packages") -Recurse -Force

# ---- 2.5 安装器翻译：.ts → .qm ----
# QtIFW 按 QLocale::uiLanguages() 的首个语言标签前缀匹配 meta 目录里的 qm 文件名：
#   Qt 5：zh-CN / zh-TW / zh-HK / en-US
#   Qt 6：zh-Hans-CN / zh-Hant-TW / zh-Hant-HK / en-Latn-US
# 简体中文是源语言，不需要 qm（匹配不到时自动回退中文）。繁体需要同时提供
# zh-Hant.qm（Qt 6 / 繁中通用）和 zh-TW/zh-HK/zh-MO.qm（Qt 5 地区名）别名。
$MetaDir = Join-Path $Ifw "packages\app.litemark.LiteMark\meta"
$TransDir = Join-Path $Here "installer\translations"
function Compile-InstallerTranslation([string]$tsName, [string]$qmName) {
    $src = Join-Path $TransDir $tsName
    $dst = Join-Path $MetaDir $qmName
    & $LRelease -silent $src -qm $dst
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $dst)) {
        throw "安装器翻译失败：$tsName → $qmName"
    }
}
Compile-InstallerTranslation "en.ts" "en.qm"
Compile-InstallerTranslation "zh_TW.ts" "zh-Hant.qm"
foreach ($alias in @("zh-TW.qm", "zh-HK.qm", "zh-MO.qm")) {
    Copy-Item (Join-Path $MetaDir "zh-Hant.qm") (Join-Path $MetaDir $alias) -Force
}

foreach ($asset in @("app.ico", "app.png", "tick.png")) {
    $src = Join-Path $Here "assets\$asset"
    if (-not (Test-Path $src)) { throw "缺少素材：$src（先运行 python package\tools\make-assets.py）" }
    Copy-Item $src (Join-Path $Ifw "config\$asset") -Force
}
$Data = Join-Path $Ifw "packages\app.litemark.LiteMark\data"
Remove-Item $Data -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item $Stage $Data -Recurse -Force

# .md 文件在资源管理器里用的图标（注册成 DefaultIcon，装到安装目录里随卸载一起删）
$mdIcon = Join-Path $Here "assets\markdown.ico"
if (-not (Test-Path $mdIcon)) { throw "缺少素材：$mdIcon（先运行 python package\tools\make-file-icon.py）" }
Copy-Item $mdIcon (Join-Path $Data "LiteMark.md.ico") -Force

# 安装包自带文件清单：安装收尾的 LiteMark.exe --post-install 按它清理另一档位
# （Qt6 ↔ Qt5）覆盖安装时残留的旧运行库和 QML 插件，避免混装导致启动失败。
$DataFull = (Resolve-Path $Data).Path
$manifestFiles = @(Get-ChildItem $Data -Recurse -File | ForEach-Object {
    $_.FullName.Substring($DataFull.Length + 1).Replace('\', '/')
})
$manifestFiles += "runtime-manifest.txt"
$manifestText = (($manifestFiles | Sort-Object -Unique) -join "`n") + "`n"
[System.IO.File]::WriteAllText((Join-Path $Data "runtime-manifest.txt"), $manifestText,
    (New-Object System.Text.UTF8Encoding($false)))

# ---- 3. 同步版本号 / 安装体积 ----
# 安装摘要页显示“需要多少空间”，这个数字打包时就定了，直接算进 .ui/.qs 里，
# 免得脚本运行时再遍历一遍目录。
$InstallBytes = (Get-ChildItem $Stage -Recurse -File | Measure-Object -Property Length -Sum).Sum
$InstallMb = $InstallBytes / 1MB
$InstallSize = if ($InstallMb -ge 1024) { "{0:N2} GB" -f ($InstallMb / 1024) } else { "{0:N2} MB" -f $InstallMb }

$Date = Get-Date -Format "yyyy-MM-dd"
# 两个档位共用同一套安装目录、安装标记和快捷方式名（LiteMark），不再加任何档位后缀。
Get-ChildItem $Ifw -Recurse -File | Where-Object { $_.Extension -in '.xml', '.qs', '.ui' } | ForEach-Object {
    $original = Get-Content $_.FullName -Raw -Encoding UTF8
    $text = $original
    $text = $text -replace '@VERSION@', $Version
    $text = $text -replace '@DATE@', $Date
    $text = $text -replace '@INSTALLSIZE@', $InstallSize
    $text = $text -replace '<Version>[^<]*</Version>', "<Version>$Version</Version>"
    $text = $text -replace '<ReleaseDate>[^<]*</ReleaseDate>', "<ReleaseDate>$Date</ReleaseDate>"
    if ($text -ne $original) {
        [System.IO.File]::WriteAllText($_.FullName, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

# ---- 4. 生成安装包 ----
$OutDir = Join-Path $Here "build\out"
New-Item -ItemType Directory -Force $OutDir | Out-Null
# 两个档位产物分开命名，方便同时保留 Win7 通用包和 Win10/11 包
$Out = Join-Path $OutDir $(if ($IsQt5) { "LiteMark-Setup-$Version-win7.exe" }
                           else        { "LiteMark-Setup-$Version.exe" })
Write-Host "==> 生成 $Out" -ForegroundColor Cyan
& $BinaryCreator --offline-only -c (Join-Path $Ifw "config\config.xml") -p (Join-Path $Ifw "packages") $Out
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $Out)) { throw "binarycreator 失败" }

# ---- 5. 把 PE 子系统从「控制台」改成「图形」 ----
# binarycreator 产出的安装包是 console 子系统（它是给 installerbase 加的壳），
# 双击时 Windows 会先开一个黑色控制台窗口，QtIFW 很快把它藏起来 —— 这就是
# 启动瞬间一闪而过的黑框。改 PE 头里的 Subsystem 字段（3 → 2）即可，不影响功能。
Write-Host "==> 修正子系统为 GUI（消除启动黑框）" -ForegroundColor Cyan
$bytes = [System.IO.File]::ReadAllBytes($Out)
$pe = [BitConverter]::ToInt32($bytes, 0x3C)
if ($bytes[$pe] -ne 0x50 -or $bytes[$pe + 1] -ne 0x45) { throw "不是有效的 PE 文件：$Out" }
# Subsystem 在 OptionalHeader 起始 + 68。PE32 的 BaseOfData 与 PE32+ 的
# 8 字节 ImageBase 相互抵消，32/64 位都是这个偏移。
$magic = [BitConverter]::ToUInt16($bytes, $pe + 24)
if ($magic -ne 0x10b -and $magic -ne 0x20b) { throw "无法识别 PE OptionalHeader：$Out" }
$subsystemOffset = $pe + 24 + 68
if ($bytes[$subsystemOffset] -ne 2) {
    $bytes[$subsystemOffset] = 2
    $bytes[$subsystemOffset + 1] = 0
    [System.IO.File]::WriteAllBytes($Out, $bytes)
}

$size = [math]::Round((Get-Item $Out).Length / 1MB, 1)
Write-Host "完成：$Out（$size MB）" -ForegroundColor Green
