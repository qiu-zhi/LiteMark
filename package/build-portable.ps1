#Requires -Version 5.1
<#
.SYNOPSIS
    生成免安装便携版（zip）。

.DESCRIPTION
    用 windeployqt 收集 Qt 运行时，打包为 LiteMark-Portable-<版本>.zip。
    解压后直接运行 LiteMark.exe；设置仍保存在 %APPDATA%\LiteMark。
    -Profile qt6（默认）= Win10 1809+ / Win11；-Profile qt5 = Win7 SP1+ 通用包。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File package\build-portable.ps1
    powershell -ExecutionPolicy Bypass -File package\build-portable.ps1 -Profile qt5
#>
param(
    [string]$Version = "",
    [ValidateSet("qt6", "qt5")]
    [string]$Profile = "qt6",
    # 留空 = 按 Profile 用默认值；也可显式传 -QtBin / -BuildDir 覆盖
    [string]$QtBin = "",
    [string]$BuildDir = "",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$IsQt5 = ($Profile -eq "qt5")

$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Repo = (Resolve-Path (Join-Path $Here "..")).Path
if (-not $QtBin) {
    $QtBin = if ($IsQt5) { "D:\Qt\5.15.2\msvc2019_64\bin" }
             else        { "D:\Qt6-12\6.12.0\mingw_64\bin" }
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
if (-not (Test-Path $WindeployQt)) { throw "找不到 windeployqt：$WindeployQt" }

$Exe = Join-Path $BuildDir "LiteMark.exe"
if (-not $SkipBuild) {
    Write-Host "==> 编译应用" -ForegroundColor Cyan
    & cmake --build $BuildDir
    if ($LASTEXITCODE -ne 0) { throw "cmake --build 失败" }
}
if (-not (Test-Path $Exe)) { throw "找不到 $Exe" }

$Stage = Join-Path $Here "build\portable\LiteMark-$Version"
Write-Host "==> 收集 Qt 运行时到 $Stage" -ForegroundColor Cyan
& (Join-Path $Here "tools\stage-runtime.ps1") -Stage $Stage -Exe $Exe -QtBin $QtBin -QmlDir (Join-Path $Repo "qml")

# .md 文件类型图标：便携版里“注册关联”时用它，和安装版保持一致
Copy-Item (Join-Path $Here "assets\markdown.ico") (Join-Path $Stage "LiteMark.md.ico") -Force

$OutDir = Join-Path $Here "build\out"
New-Item -ItemType Directory -Force $OutDir | Out-Null
$Out = Join-Path $OutDir $(if ($IsQt5) { "LiteMark-Portable-$Version-win7.zip" }
                           else        { "LiteMark-Portable-$Version.zip" })
Remove-Item $Out -Force -ErrorAction SilentlyContinue
Compress-Archive -Path (Join-Path $Stage "*") -DestinationPath $Out -CompressionLevel Optimal

$size = [math]::Round((Get-Item $Out).Length / 1MB, 1)
Write-Host "完成：$Out（$size MB）" -ForegroundColor Green
