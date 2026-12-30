#Requires -Version 5.1
<#
.SYNOPSIS
    LiteMark Android Release 一键打包脚本（编译 -> 依赖裁剪部署 -> Gradle Release -> 签名 -> 严格验收）。

.DESCRIPTION
    正式分发默认要求正式 keystore（绝不用 debug key 冒充正式发布包）：
      1) 参数：-Keystore <path> -Alias <alias> [-StorePass <pw>] [-KeyPass <pw>]
      2) 配置文件：android/keystore.properties（不入库，已在 .gitignore 忽略）：
             storeFile=release.keystore
             keyAlias=litemark
             storePassword=xxxx
             keyPassword=xxxx
         storeFile 支持相对路径（相对 keystore.properties 所在目录解析）。
      3) 环境变量：LITEMARK_ANDROID_KEYSTORE / LITEMARK_ANDROID_KEY_ALIAS /
         LITEMARK_ANDROID_STORE_PASS / LITEMARK_ANDROID_KEY_PASS
         （亦兼容 QT_ANDROID_KEYSTORE_PATH / _ALIAS / _STORE_PASS / _KEY_PASS）。

    若只是本机调试 / 覆盖安装测试（与历史 debug 签名包一致），显式加 -DebugSigning。

    生成正式 keystore 示例（自行妥善保管密码与备份）：
      keytool -genkeypair -v -keystore android\release.keystore -alias litemark ^
        -keyalg RSA -keysize 4096 -validity 10000 -storetype PKCS12

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -DebugSigning
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File package\build-android.ps1 -VersionCode 3 -VersionName 0.1.2
#>
[CmdletBinding()]
param(
    [string]$BuildDir = "",
    [string]$StageDir = "",
    [string]$OutputDir = "",
    [string]$QtAndroidDir = "",
    [string]$QtHostDir = "",
    [string]$AndroidSdk = "",
    [string]$JavaHome = "",
    [string]$Abi = "arm64-v8a",
    [string]$VersionCode = "",
    [string]$VersionName = "",
    [string]$Keystore = "",
    [string]$Alias = "",
    [string]$StorePass = "",
    [string]$KeyPass = "",
    [string]$KeystoreProps = "",
    [switch]$DebugSigning,
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Repo = Split-Path -Parent $Here
if (-not $BuildDir)      { $BuildDir = Join-Path $Repo "build-android" }
if (-not $StageDir)      { $StageDir = Join-Path $BuildDir "android-release-stage" }
if (-not $OutputDir)     { $OutputDir = Join-Path $BuildDir "out" }
if (-not $KeystoreProps) { $KeystoreProps = Join-Path $Repo "android\keystore.properties" }
if (-not $QtAndroidDir) { $QtAndroidDir = $env:LITEMARK_QT_ANDROID_DIR }
if (-not $QtHostDir) { $QtHostDir = $env:LITEMARK_QT_HOST_DIR }
if (-not $QtAndroidDir -or -not (Test-Path $QtAndroidDir)) {
    throw "缺少 Qt for Android 构建目录：请用 -QtAndroidDir 指定（如 <Qt安装目录>\6.12.0\android_arm64_v8a）"
}
if (-not $QtHostDir -or -not (Test-Path $QtHostDir)) {
    throw "缺少 Qt Host 目录：请用 -QtHostDir 指定（如 <Qt安装目录>\6.12.0\mingw_64）"
}

function Resolve-FullPath([string]$p) { return [System.IO.Path]::GetFullPath($p) }
function ConvertTo-Fwd([string]$p) { return ($p -replace '\\', '/') }

# ---------- 1. 定位 SDK / JDK / build-tools ----------
if (-not $AndroidSdk) {
    $candidates = @($env:ANDROID_SDK_ROOT, $env:ANDROID_HOME)
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { $AndroidSdk = $c; break }
    }
}
if (-not $AndroidSdk) {
    $lp = Join-Path $BuildDir "android-build\local.properties"
    if (Test-Path $lp) {
        $line = Get-Content $lp -Encoding UTF8 | Where-Object { $_ -match '^\s*sdk\.dir\s*=' } | Select-Object -First 1
        if ($line) { $AndroidSdk = ($line -replace '^\s*sdk\.dir\s*=\s*', '') -replace '\\:', ':' -replace '\\\\', '\' }
    }
}
if (-not $AndroidSdk) {
    throw "未找到 Android SDK：请设置 ANDROID_SDK_ROOT / ANDROID_HOME，或用 -AndroidSdk 指定"
}
$AndroidSdk = Resolve-FullPath $AndroidSdk
if (-not (Test-Path (Join-Path $AndroidSdk "build-tools"))) {
    throw "Android SDK build-tools 不存在：$AndroidSdk\build-tools（请用 -AndroidSdk 指定正确路径）"
}

$btCandidates = @("37.0.0", "36.0.0", "34.0.0")
$BuildToolsRev = $null
foreach ($v in $btCandidates) {
    $dir = Join-Path $AndroidSdk "build-tools\$v"
    if ((Test-Path (Join-Path $dir "aapt.exe")) -and (Test-Path (Join-Path $dir "apksigner.bat")) -and (Test-Path (Join-Path $dir "zipalign.exe"))) {
        $BuildToolsRev = $v
        break
    }
}
if (-not $BuildToolsRev) {
    throw "未在 $AndroidSdk\build-tools 下找到带 aapt/apksigner/zipalign 的版本（支持 37.0.0 / 36.0.0 / 34.0.0）"
}
$btDir = Join-Path $AndroidSdk "build-tools\$BuildToolsRev"
$aapt = Join-Path $btDir "aapt.exe"
$apksigner = Join-Path $btDir "apksigner.bat"
$zipalign = Join-Path $btDir "zipalign.exe"

if (-not $JavaHome) {
    if ($env:JAVA_HOME -and (Test-Path (Join-Path $env:JAVA_HOME "bin\java.exe"))) {
        $JavaHome = $env:JAVA_HOME
    } else {
        $reg = Get-ItemProperty -Path "HKLM:\SOFTWARE\JavaSoft\JDK" -ErrorAction SilentlyContinue
        if ($reg -and $reg.JavaHome -and (Test-Path (Join-Path $reg.JavaHome "bin\java.exe"))) {
            $JavaHome = $reg.JavaHome
        } else {
            $javaCmd = Get-Command java.exe -ErrorAction SilentlyContinue
            if ($javaCmd) {
                $cand = Split-Path -Parent (Split-Path -Parent $javaCmd.Source)
                if (Test-Path (Join-Path $cand "bin\javac.exe")) { $JavaHome = $cand }
            }
        }
    }
}
if (-not $JavaHome -or -not (Test-Path (Join-Path $JavaHome "bin\java.exe"))) {
    throw "未找到可用 JDK（需要 JDK 17+；请设置 JAVA_HOME 或用 -JavaHome 指定）"
}
$JavaHome = Resolve-FullPath $JavaHome
$env:JAVA_HOME = $JavaHome
$env:PATH = (Join-Path $JavaHome "bin") + ";" + $env:PATH
$env:ANDROID_HOME = $AndroidSdk
$env:ANDROID_SDK_ROOT = $AndroidSdk

# ---------- 2. 版本号与签名配置 ----------
$cacheFile = Join-Path $BuildDir "CMakeCache.txt"
$cmakeProjectVer = ""
$cacheVc = ""
$cacheVn = ""
if (Test-Path $cacheFile) {
    foreach ($line in Get-Content $cacheFile -Encoding UTF8) {
        if ($line -match '^CMAKE_PROJECT_VERSION:STATIC=(.+)$') { $cmakeProjectVer = $Matches[1].Trim() }
        if ($line -match '^LITEMARK_ANDROID_VERSION_CODE:(?:STRING|UNINITIALIZED)=(.+)$') { $cacheVc = $Matches[1].Trim() }
        if ($line -match '^LITEMARK_ANDROID_VERSION_NAME:(?:STRING|UNINITIALIZED)=(.+)$') { $cacheVn = $Matches[1].Trim() }
    }
}
if (-not $cmakeProjectVer) {
    $cm = Get-Content (Join-Path $Repo "CMakeLists.txt") -Raw -Encoding UTF8
    if ($cm -match 'project\s*\(\s*LiteMark\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') { $cmakeProjectVer = $Matches[1] }
}
if (-not $VersionName) {
    if ($env:LITEMARK_ANDROID_VERSION_NAME) { $VersionName = $env:LITEMARK_ANDROID_VERSION_NAME }
    elseif ($cacheVn) { $VersionName = $cacheVn }
    else { $VersionName = $cmakeProjectVer }
}
if (-not $VersionCode) {
    if ($env:LITEMARK_ANDROID_VERSION_CODE) { $VersionCode = $env:LITEMARK_ANDROID_VERSION_CODE }
    elseif ($cacheVc) { $VersionCode = $cacheVc }
    else { $VersionCode = "4" }
}
$vcNum = 0
if (-not [int]::TryParse($VersionCode, [ref]$vcNum) -or $vcNum -lt 1) {
    throw "非法的 Android versionCode：$VersionCode（必须为正整数）"
}

# keystore.properties（不入库）
$propMap = @{}
if (Test-Path $KeystoreProps) {
    $propsDir = Split-Path -Parent (Resolve-FullPath $KeystoreProps)
    foreach ($raw in (Get-Content $KeystoreProps -Encoding UTF8)) {
        $l = $raw.Trim()
        if (-not $l -or $l.StartsWith("#") -or -not $l.Contains("=")) { continue }
        $k, $v = $l.Split('=', 2)
        $propMap[$k.Trim()] = $v.Trim()
    }
    if (-not $Keystore -and $propMap["storeFile"]) {
        $sf = $propMap["storeFile"]
        if (-not [System.IO.Path]::IsPathRooted($sf)) { $sf = Join-Path $propsDir $sf }
        $Keystore = $sf
    }
}
if (-not $Keystore) {
    if ($env:LITEMARK_ANDROID_KEYSTORE) { $Keystore = $env:LITEMARK_ANDROID_KEYSTORE }
    elseif ($env:QT_ANDROID_KEYSTORE_PATH) { $Keystore = $env:QT_ANDROID_KEYSTORE_PATH }
}
if (-not $Alias) {
    if ($propMap["keyAlias"]) { $Alias = $propMap["keyAlias"] }
    elseif ($env:LITEMARK_ANDROID_KEY_ALIAS) { $Alias = $env:LITEMARK_ANDROID_KEY_ALIAS }
    elseif ($env:QT_ANDROID_KEYSTORE_ALIAS) { $Alias = $env:QT_ANDROID_KEYSTORE_ALIAS }
}
if (-not $StorePass) {
    if ($propMap["storePassword"]) { $StorePass = $propMap["storePassword"] }
    elseif ($env:LITEMARK_ANDROID_STORE_PASS) { $StorePass = $env:LITEMARK_ANDROID_STORE_PASS }
    elseif ($env:QT_ANDROID_KEYSTORE_STORE_PASS) { $StorePass = $env:QT_ANDROID_KEYSTORE_STORE_PASS }
}
if (-not $KeyPass) {
    if ($propMap["keyPassword"]) { $KeyPass = $propMap["keyPassword"] }
    elseif ($env:LITEMARK_ANDROID_KEY_PASS) { $KeyPass = $env:LITEMARK_ANDROID_KEY_PASS }
    elseif ($env:QT_ANDROID_KEYSTORE_KEY_PASS) { $KeyPass = $env:QT_ANDROID_KEYSTORE_KEY_PASS }
}

if ($DebugSigning) {
    $Keystore = Join-Path $env:USERPROFILE ".android\debug.keystore"
    $Alias = "androiddebugkey"
    $StorePass = "android"
    $KeyPass = "android"
    if (-not (Test-Path $Keystore)) {
        throw "未找到 debug.keystore（$Keystore）；请先用 Android Studio 或 keytool 生成调试密钥。"
    }
} else {
    if (-not $Keystore -or -not (Test-Path $Keystore)) {
        throw @"
未配置正式 Android 签名 keystore，拒绝默认使用 debug key 打正式包！
请任选一种方式配置后重跑（或者明确加 -DebugSigning 打本机调试包）：
  1) 参数：-Keystore <path> -Alias <alias> -StorePass <pw> [-KeyPass <pw>]
  2) 新建 android\keystore.properties（已被 .gitignore 忽略）：
       storeFile=release.keystore
       keyAlias=litemark
       storePassword=你的库密码
       keyPassword=你的密钥密码
  3) 环境变量：LITEMARK_ANDROID_KEYSTORE / LITEMARK_ANDROID_KEY_ALIAS / LITEMARK_ANDROID_STORE_PASS / LITEMARK_ANDROID_KEY_PASS
生成正式密钥示例：
  keytool -genkeypair -v -keystore android\release.keystore -alias litemark -keyalg RSA -keysize 4096 -validity 10000 -storetype PKCS12
"@
    }
    $Keystore = Resolve-FullPath $Keystore
    $debugKsFull = Resolve-FullPath (Join-Path $env:USERPROFILE ".android\debug.keystore")
    if ($Keystore -ieq $debugKsFull) {
        throw "检测到将 debug.keystore 当作正式签名！请改用独立生成的正式 keystore，或显式加 -DebugSigning。"
    }
    if (-not $Alias) { throw "缺少 keystore alias（用 -Alias 或 keystore.properties 的 keyAlias 指定）" }
    if (-not $StorePass) { throw "缺少 keystore 密码（用 -StorePass 或 keystore.properties 的 storePassword 指定）" }
    if (-not $KeyPass) { $KeyPass = $StorePass }
}

# ---------- 3. 工具路径与输出命名 ----------
$androidDeployQt = Join-Path $QtHostDir "bin\androiddeployqt.exe"
if (-not (Test-Path $androidDeployQt)) {
    $androidDeployQt = Join-Path $QtAndroidDir "bin\androiddeployqt.exe"
}
if (-not (Test-Path $androidDeployQt)) { throw "找不到 androiddeployqt.exe（检查了 $QtHostDir 与 $QtAndroidDir）" }

if (-not (Test-Path $BuildDir)) {
    throw "CMake 构建目录不存在：$BuildDir（请先配置 Qt6 Android 构建目录，或用 -BuildDir 指定）"
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
$signSuffix = if ($DebugSigning) { "-debugsigned" } else { "" }
$outApk = Join-Path (Resolve-FullPath $OutputDir) "LiteMark-$VersionName-$Abi$signSuffix.apk"

Write-Host "==> LiteMark Android Release 打包配置"
Write-Host "    SDK           : $AndroidSdk (build-tools $BuildToolsRev)"
Write-Host "    JDK           : $JavaHome"
Write-Host "    ABI           : $Abi"
Write-Host "    版本          : versionName=$VersionName  versionCode=$VersionCode"
Write-Host "    签名          : $(if ($DebugSigning) { 'DEBUG 测试签名（-DebugSigning，仅用于本机测试/覆盖 debug 包）' } else { '正式签名 ' + $Keystore + ' (alias=' + $Alias + ')' })"
Write-Host "    输出 APK      : $outApk"

# ---------- 4. 编译 C++ 目标（自动触发 CMake 重配，使 OpenSSL / versionCode 生效） ----------
if (-not $SkipBuild) {
    Write-Host "==> 编译 Android 原生库 LiteMark"
    $env:LITEMARK_ANDROID_VERSION_CODE = $VersionCode
    $env:LITEMARK_ANDROID_VERSION_NAME = $VersionName
    & cmake --build $BuildDir --target LiteMark --parallel
    if ($LASTEXITCODE -ne 0) { throw "Android C++ 编译失败（exit=$LASTEXITCODE）" }
}

$appSo = Join-Path $BuildDir "libLiteMark_${Abi}.so"
if (-not (Test-Path $appSo)) { throw "找不到编译产物 $appSo" }
$srcJson = Join-Path $BuildDir "android-LiteMark-deployment-settings.json"
if (-not (Test-Path $srcJson)) { throw "找不到部署清单 $srcJson" }

# ---------- 5. 过滤部署 JSON（防止陈旧目录与调试插件污染包体） ----------
$j = Get-Content $srcJson -Raw -Encoding UTF8 | ConvertFrom-Json
$qmlRootDir = Resolve-FullPath (Join-Path $BuildDir "LiteMark\qml")
if (-not (Test-Path (Join-Path $qmlRootDir "Main.qml"))) {
    throw "编译产物 QML 目录缺少 Main.qml：$qmlRootDir"
}
$j.'qml-root-path' = @(ConvertTo-Fwd $qmlRootDir)
$buildDirFwd = ConvertTo-Fwd (Resolve-FullPath $BuildDir)
$j.'qml-import-paths' = "$buildDirFwd,$buildDirFwd/LiteMark"
$j.'android-version-code' = [string]$VersionCode
$j.'android-version-name' = [string]$VersionName
$j.'sdk' = ConvertTo-Fwd $AndroidSdk
$j.'sdkBuildToolsRevision' = $BuildToolsRev

if ($j.'android-deploy-plugins') {
    $plugins = [string]$j.'android-deploy-plugins' -split ';'
    $kept = @($plugins | Where-Object { $_ -and $_.Trim() -ne "" -and $_ -notmatch 'qmldbg_' })
    $j.'android-deploy-plugins' = ($kept -join ';')
}

# OpenSSL 3 动态库：必须与 qopensslbackend 一起进 APK，否则 HTTPS 全部不可用
$osslRoot = $env:OPENSSL_ROOT_DIR
if (-not $osslRoot) { $osslRoot = Join-Path $AndroidSdk "android_openssl\ssl_3" }
$osslDir = Join-Path $osslRoot $Abi
$osslCrypto = ConvertTo-Fwd (Join-Path $osslDir "libcrypto_3.so")
$osslSsl = ConvertTo-Fwd (Join-Path $osslDir "libssl_3.so")
if (-not (Test-Path $osslCrypto) -or -not (Test-Path $osslSsl)) {
    throw "找不到 OpenSSL 3 库：$osslDir\libssl_3.so 与 libcrypto_3.so（可通过 OPENSSL_ROOT_DIR 指定 android_openssl/ssl_3 目录）"
}
$extraList = New-Object System.Collections.Generic.List[string]
if ($j.PSObject.Properties.Name -contains 'android-extra-libs' -and $j.'android-extra-libs') {
    $rawExtra = $j.'android-extra-libs'
    if ($rawExtra -is [System.Array]) { $parts = $rawExtra } else { $parts = ([string]$rawExtra) -split '[,;]' }
    foreach ($p in $parts) {
        $p = ([string]$p).Trim()
        if ($p -and -not $extraList.Contains($p)) { $extraList.Add($p) }
    }
}
foreach ($p in @($osslCrypto, $osslSsl)) {
    if (-not $extraList.Contains($p)) { $extraList.Add($p) }
}
# 注意：Qt androiddeployqt 读取的是英文逗号分隔字符串（不是 JSON 数组）
$j | Add-Member -NotePropertyName 'android-extra-libs' -NotePropertyValue ($extraList -join ',') -Force

$filteredJson = Join-Path $BuildDir "android-LiteMark-deployment-release.json"
$jsonText = $j | ConvertTo-Json -Depth 20
[System.IO.File]::WriteAllText($filteredJson, $jsonText, (New-Object System.Text.UTF8Encoding($false)))
Write-Host "==> 部署清单已过滤：qml-root-path=$qmlRootDir；已剔除 qmldbg_*；android-extra-libs 已包含 OpenSSL 3"

# ---------- 6. 干净 stage 目录（预放最新应用 .so） ----------
$stageFull = Resolve-FullPath $StageDir
$buildFull = Resolve-FullPath $BuildDir
if ($stageFull -eq $buildFull -or $stageFull -eq (Resolve-FullPath $Repo)) {
    throw "非法的 StageDir（不能等于构建根目录或仓库根目录）：$stageFull"
}
if (Test-Path $stageFull) { Remove-Item -LiteralPath $stageFull -Recurse -Force }
New-Item -ItemType Directory -Path (Join-Path $stageFull "libs\$Abi") -Force | Out-Null
Copy-Item -LiteralPath $appSo -Destination (Join-Path $stageFull "libs\$Abi\libLiteMark_${Abi}.so") -Force

# ---------- 7. 运行 androiddeployqt（非 aux、非 no-build：保留 createRCC + assembleRelease + zipalign + apksigner） ----------
Write-Host "==> 运行 androiddeployqt（createRCC + Gradle assembleRelease + 签名）"
# 预置 gradle.properties 禁用 Gradle 常驻 daemon（模板 mtime 早于现在，copyFileIfNewer 不会覆盖它，
# 随后 buildAndroidProject 的 mergeGradleProperties 会保留这些键并追加其余属性）。
# 禁用 daemon 可避免常驻 Java 进程继承 stdout/stderr 管道句柄导致 PowerShell 管道永不 EOF。
$tplGradleProps = Join-Path $QtAndroidDir "src\3rdparty\gradle\gradle.properties"
$stageGradleProps = Join-Path $stageFull "gradle.properties"
if (Test-Path $tplGradleProps) {
    Copy-Item -LiteralPath $tplGradleProps -Destination $stageGradleProps -Force
    Add-Content -Path $stageGradleProps -Value "`norg.gradle.daemon=false" -Encoding ASCII
}

$adqArgs = @(
    "--input", $filteredJson,
    "--output", $stageFull,
    "--apk", $outApk,
    "--release",
    "--sign"
)
# 通过 Qt 官方环境变量传签名与密码，避免密码出现在命令行参数或批处理转义中
$ksEnvNames = @(
    "QT_ANDROID_KEYSTORE_PATH", "QT_ANDROID_KEYSTORE_ALIAS",
    "QT_ANDROID_KEYSTORE_STORE_PASS", "QT_ANDROID_KEYSTORE_KEY_PASS"
)
$savedKsEnv = @{}
foreach ($n in $ksEnvNames) { $savedKsEnv[$n] = [Environment]::GetEnvironmentVariable($n, "Process") }
$savedGradleOpts = [Environment]::GetEnvironmentVariable("GRADLE_OPTS", "Process")
$adqLog = Join-Path $BuildDir "android-release-deploy.log"
try {
    $env:QT_ANDROID_KEYSTORE_PATH = $Keystore
    $env:QT_ANDROID_KEYSTORE_ALIAS = $Alias
    $env:QT_ANDROID_KEYSTORE_STORE_PASS = $StorePass
    $env:QT_ANDROID_KEYSTORE_KEY_PASS = $KeyPass
    $env:GRADLE_OPTS = ("-Dorg.gradle.daemon=false " + $savedGradleOpts).Trim()
    # Windows PowerShell 5 在 $ErrorActionPreference=Stop 下会把原生命令写到 stderr 的
    # 普通警告（如 javac 的 deprecation 提示）当成终止错误，导致 Gradle 跑到一半被打断；
    # 这里恢复 Continue，真正的失败只认退出码。
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $androidDeployQt @adqArgs *> $adqLog
        $adqExit = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
    }
} finally {
    foreach ($n in $ksEnvNames) { [Environment]::SetEnvironmentVariable($n, $savedKsEnv[$n], "Process") }
    [Environment]::SetEnvironmentVariable("GRADLE_OPTS", $savedGradleOpts, "Process")
}
$logLines = @(Get-Content $adqLog -Encoding UTF8 -ErrorAction SilentlyContinue)
if ($adqExit -ne 0) {
    $logLines | Select-Object -Last 80 | ForEach-Object { Write-Host $_ }
    throw "androiddeployqt 打包失败（exit=$adqExit，日志：$adqLog）"
}
# 仅打印关键阶段日志，避免整屏重复
$logLines | Where-Object { $_ -match '^(> Task|BUILD |Verifies|Verified|Number of|Android package built|Using package)' } | ForEach-Object { Write-Host $_ }
if (-not (Test-Path $outApk)) { throw "androiddeployqt 返回成功，但输出 APK 不存在：$outApk" }

# ---------- 8. 产物严格验收（Manifest、版本、权限、.so 白名单、签名证书） ----------
Write-Host "==> 验收 APK 内容"
$manifestRaw = Get-Content (Join-Path $stageFull "AndroidManifest.xml") -Raw -Encoding UTF8
$manifestXml = [regex]::Replace($manifestRaw, '<!--[\s\S]*?-->', '')
foreach ($bad in @("RECORD_AUDIO", "android.permission.CAMERA", "BROWSABLE", "%%")) {
    if ($manifestXml.Contains($bad)) { throw "AndroidManifest.xml 包含不应出现的标记/权限：$bad" }
}
$rcFiles = @(Get-ChildItem (Join-Path $stageFull "assets") -Filter "*.rcc" -ErrorAction SilentlyContinue)
if ($rcFiles.Count -lt 1) { Write-Warning "stage assets 下未发现独立 .rcc（应用 QML 已编译进主库资源时属正常）" }

$verifyOut = & $apksigner verify --verbose --print-certs $outApk 2>&1
if ($LASTEXITCODE -ne 0) { throw "apksigner 签名校验失败：`n$($verifyOut -join "`n")" }
$certDn = ""
$certSha = ""
foreach ($l in $verifyOut) {
    if (-not $certDn -and $l -match 'certificate DN:\s*(.+?)\s*$') { $certDn = $Matches[1] }
    if (-not $certSha -and $l -match 'certificate SHA-256 digest:\s*([0-9a-fA-F:]+)') { $certSha = ($Matches[1] -replace '[:\s]', '').ToLowerInvariant() }
}
if (-not $certDn -or -not $certSha) {
    throw "未能从 apksigner 输出解析出证书 DN 或 SHA-256：`n$($verifyOut -join "`n")"
}
if (-not $DebugSigning -and $certDn -match 'Android Debug') {
    throw "正式签名模式下检测到证书是 Android Debug 证书：$certDn"
}
if ($DebugSigning) {
    $knownDebugSha = "1e4509c19728ce31df63a052c68d7bda0e641c3312c6cb62ac690049ed4cea3f"
    if ($certSha -ne $knownDebugSha) {
        Write-Warning "debug.keystore 证书指纹 ($certSha) 与历史 debug 包 ($knownDebugSha) 不同，覆盖安装旧包可能报签名冲突！"
    }
}

$badging = & $aapt dump badging $outApk 2>&1
$pkgLine = $badging | Where-Object { $_ -like 'package:*' } | Select-Object -First 1
if ($pkgLine -notmatch "versionCode='([^']+)'" -or $Matches[1] -ne [string]$VersionCode) {
    throw "APK versionCode 与预期 $VersionCode 不符：$pkgLine"
}
if ($pkgLine -notmatch "versionName='([^']+)'" -or $Matches[1] -ne $VersionName) {
    throw "APK versionName 与预期 $VersionName 不符：$pkgLine"
}
if ($pkgLine -notmatch "name='app\.litemark\.LiteMark'") {
    throw "APK 包名不符：$pkgLine"
}

$perms = @($badging | Where-Object { $_ -like 'uses-permission:*' } | ForEach-Object {
    if ($_ -match "name='([^']+)'") { $Matches[1] }
})
foreach ($forbid in @("android.permission.CAMERA", "android.permission.RECORD_AUDIO", "android.permission.READ_CONTACTS", "android.permission.ACCESS_FINE_LOCATION")) {
    if ($perms -contains $forbid) { throw "APK 包含多余敏感权限：$forbid" }
}
if ($perms -notcontains "android.permission.INTERNET") { throw "APK 缺少 INTERNET 权限" }

$entries = @(& $aapt list $outApk 2>&1)
$soFiles = @($entries | Where-Object { $_ -like "lib/$Abi/*.so" })
if ($soFiles -notcontains "lib/$Abi/libssl_3.so" -or $soFiles -notcontains "lib/$Abi/libcrypto_3.so") {
    throw "APK 内缺少 OpenSSL 3 动态库（libssl_3.so / libcrypto_3.so）！"
}
if ($soFiles -notcontains "lib/$Abi/libLiteMark_$Abi.so") {
    throw "APK 内缺少主程序库 libLiteMark_$Abi.so！"
}
foreach ($pat in @('qmldbg_', 'QtMultimedia', 'Qt6Multimedia', 'Quick3DUtils', 'Qt6Quick3D', 'Qt6LabsPlatform', 'labsplatform')) {
    $hit = @($soFiles | Where-Object { $_ -like "*$pat*" })
    if ($hit.Count -gt 0) { throw "APK 包体裁剪未生效，仍包含 $pat：$($hit -join ', ')" }
}
if (-not (@($soFiles | Where-Object { $_ -like '*FolderListModel*' }).Count -gt 0)) {
    Write-Warning "未在 APK 中找到 FolderListModel（若 QtQuick.Dialogs 需要它，请检查依赖扫描）"
}
if (-not (@($soFiles | Where-Object { $_ -like '*qtvirtualkeyboardplugin*' }).Count -gt 0)) {
    Write-Warning "未在 APK 中找到 qtvirtualkeyboardplugin"
}

$sizeMb = [math]::Round((Get-Item $outApk).Length / 1MB, 2)
Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host "Android 打包与验收通过！" -ForegroundColor Green
Write-Host "  APK        : $outApk ($sizeMb MB)"
Write-Host "  包信息     : $pkgLine"
Write-Host "  证书 DN    : $certDn"
Write-Host "  证书 SHA256: $certSha"
Write-Host "  .so 数量   : $($soFiles.Count)（含 libssl_3.so / libcrypto_3.so，无 qmldbg/Multimedia/Quick3D/LabsPlatform）"
Write-Host "  权限列表   : $($perms -join ', ')"
Write-Host "============================================================" -ForegroundColor Green
if ($DebugSigning) {
    Write-Host "提示：这是 debug 证书签名的测试包，仅用于本机测试；正式分发请配置 keystore 后不带 -DebugSigning 重跑。" -ForegroundColor Yellow
}
