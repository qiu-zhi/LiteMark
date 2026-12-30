#Requires -Version 5.1
<#
.SYNOPSIS
    在 GitCode 仓库上创建（或复用）指定 tag 的 Release，并通过 GitCode OBS 上传地址上传 LiteMark 安装包与 SHA256SUMS.txt。

.DESCRIPTION
    GitCode 附件上传流程（与 Gitee multipart 不同）：
      1) GET  /api/v5/repos/:owner/:repo/releases/:tag/upload_url?access_token=...&file_name=...
         返回 { url, headers: { x-obs-meta-project-id, x-obs-acl, x-obs-callback, Content-Type } }
      2) PUT  <url>，携带返回的全部 headers 与文件二进制内容（华为云 OBS 直传）。
      3) 更新 Release 时把 release_status 设为 latest（否则 /releases/latest 查不到该 Release）。

.PARAMETER Repo
    GitCode 仓库路径，格式 owner/repo，例如 u011186532/LiteMark。
.PARAMETER Tag
    Release 标签（如 v0.1.0）。
.PARAMETER FilesDir
    包含安装包（LiteMark-Setup-*.exe / *.apk）的目录；脚本会自动生成 SHA256SUMS.txt 并一并上传。
.PARAMETER TokenFile
    存放 GitCode 私人访问令牌的纯文本文件路径（也可用环境变量 GITCODE_TOKEN）。
#>
param(
    [Parameter(Mandatory = $true)][string]$Repo,
    [Parameter(Mandatory = $true)][string]$Tag,
    [string]$Title = "",
    [string]$Body = "轻墨 LiteMark 更新版本。",
    [Parameter(Mandatory = $true)][string]$FilesDir,
    [string]$TokenFile = ""
)

$ErrorActionPreference = "Stop"
$token = $env:GITCODE_TOKEN
if (-not $token -and $TokenFile -and (Test-Path $TokenFile)) {
    $token = (Get-Content $TokenFile -Raw -Encoding UTF8).Trim()
}
if (-not $token) { throw "未找到 GitCode Token（用 -TokenFile 或环境变量 GITCODE_TOKEN）" }

$api = "https://gitcode.com/api/v5"

function Invoke-GcApi {
    param([string]$Method, [string]$Url, $JsonBody = $null, [hashtable]$FormBody = $null)
    $headers = @{ "Authorization" = "Bearer $token"; "User-Agent" = "LiteMark-Uploader" }
    for ($try = 0; $try -lt 4; ++$try) {
        try {
            $splat = @{ Method = $Method; Uri = $Url; Headers = $headers; TimeoutSec = 30 }
            if ($null -ne $JsonBody) {
                $splat["ContentType"] = "application/json"
                $splat["Body"] = [Text.Encoding]::UTF8.GetBytes(($JsonBody | ConvertTo-Json -Depth 5))
            } elseif ($null -ne $FormBody) {
                $splat["ContentType"] = "application/x-www-form-urlencoded"
                $splat["Body"] = $FormBody
            }
            return Invoke-RestMethod @splat
        } catch {
            $code = 0
            if ($_.Exception.Response) { $code = [int]$_.Exception.Response.StatusCode }
            if ($code -eq 429 -and $try -lt 3) { Start-Sleep -Seconds 6; continue }
            $detail = $_.ErrorDetails.Message
            throw "GitCode API $Method 失败（HTTP $code）：$detail"
        }
    }
}

# 1) 仓库存在性 & 公开状态
try {
    Invoke-GcApi "GET" "$api/repos/$Repo" | Out-Null
} catch {
    $parts = $Repo.Split('/')
    Invoke-GcApi "POST" "$api/user/repos" $null @{ name = $parts[1]; description = "LiteMark Markdown Editor"; private = "false"; auto_init = "true" } | Out-Null
}
Invoke-GcApi "PATCH" "$api/repos/$Repo" $null @{ private = "false"; name = ($Repo.Split('/')[1]) } | Out-Null

# 2) Tag 与 Release（注意 GitCode 的 tag 路径为 /releases/tags/{tag}）
try { Invoke-GcApi "GET" "$api/repos/$Repo/releases/tags/$Tag" | Out-Null }
catch {
    Invoke-GcApi "POST" "$api/repos/$Repo/releases" $null @{ tag_name = $Tag; name = $Tag; body = $Body } | Out-Null
}
if (-not $Title) { $Title = "LiteMark $Tag" }
Invoke-GcApi "PATCH" "$api/repos/$Repo/releases/$Tag" @{ tag_name = $Tag; name = $Title; body = $Body; release_status = "latest" } | Out-Null

# 3) SHA256SUMS 与 OBS 上传
$pkgFiles = Get-ChildItem $FilesDir -File | Where-Object { $_.Extension -in @(".exe", ".apk", ".zip") -and $_.Name -ne "SHA256SUMS.txt" }
$sumLines = @()
foreach ($f in $pkgFiles) {
    $h = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash.ToLowerInvariant()
    $sumLines += "$h  $($f.Name)"
}
$sumsPath = Join-Path $FilesDir "SHA256SUMS.txt"
[System.IO.File]::WriteAllText($sumsPath, ($sumLines -join "`n") + "`n", (New-Object System.Text.UTF8Encoding($false)))

$allFiles = @($pkgFiles) + @(Get-Item $sumsPath)
foreach ($f in $allFiles) {
    Write-Host "==> 上传 $($f.Name) ($([math]::Round($f.Length / 1MB, 1)) MB)" -ForegroundColor Cyan
    Start-Sleep -Seconds 3
    $info = Invoke-GcApi "GET" "$api/repos/$Repo/releases/$Tag/upload_url?access_token=$token&file_name=$([uri]::EscapeDataString($f.Name))"
    $putHeaders = @{}
    foreach ($k in $info.headers.PSObject.Properties.Name) { $putHeaders[$k] = [string]$info.headers.$k }
    $fs = [System.IO.File]::OpenRead($f.FullName)
    try {
        Invoke-WebRequest -Method Put -Uri $info.url -Headers $putHeaders -InFile $f.FullName -TimeoutSec 900 | Out-Null
    } finally {
        $fs.Close()
    }
    Write-Host "    完成"
}
Write-Host "上传完成：https://gitcode.com/$Repo/releases/$Tag" -ForegroundColor Green
