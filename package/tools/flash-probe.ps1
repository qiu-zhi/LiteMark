<#
.SYNOPSIS
    启动瞬间：记录安装器窗口句柄变化 + 所有新进程的父进程链。
#>
param(
    [string]$Exe = "",
    [int]$Milliseconds = 6000
)

$Repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Exe) {
    $cand = Get-ChildItem (Join-Path $Repo "package\build\out") -Filter "LiteMark-Setup-*.exe" `
        -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $cand) { throw "未找到安装包：请先打包或用 -Exe 指定" }
    $Exe = $cand.FullName
}

$before = @{}
foreach ($p in [System.Diagnostics.Process]::GetProcesses()) { $before[$p.Id] = $true }

$proc = Start-Process -FilePath $Exe -PassThru
$targetPid = $proc.Id
Write-Output ("installer pid = {0}" -f $targetPid)

$events = @()
$lastHwnd = [IntPtr]::Zero
$known = @{}
$sw = [System.Diagnostics.Stopwatch]::StartNew()

while ($sw.ElapsedMilliseconds -lt $Milliseconds) {
    $t = $sw.ElapsedMilliseconds

    # 1) 安装器自己的窗口句柄变化
    try {
        $proc.Refresh()
        $h = $proc.MainWindowHandle
        if ($h -ne $lastHwnd) {
            $events += [pscustomobject]@{ t = $t; kind = "window"; detail = ("hwnd {0} title '{1}'" -f $h, $proc.MainWindowTitle) }
            $lastHwnd = $h
        }
    } catch { }

    # 2) 新进程 + 父进程链
    foreach ($p in [System.Diagnostics.Process]::GetProcesses()) {
        if ($before.ContainsKey($p.Id) -or $known.ContainsKey($p.Id)) { continue }
        $known[$p.Id] = $true
        $parent = $null
        try { $parent = (Get-CimInstance Win32_Process -Filter "ProcessId=$($p.Id)" -ErrorAction SilentlyContinue).ParentProcessId } catch { }
        $parentName = ""
        if ($parent) {
            try { $parentName = (Get-Process -Id $parent -ErrorAction SilentlyContinue).ProcessName } catch { }
        }
        $events += [pscustomobject]@{ t = $t; kind = "proc"; detail = ("{0} (pid {1}) <- parent {2}" -f $p.ProcessName, $p.Id, $parentName) }
    }

    Start-Sleep -Milliseconds 15
}

$proc.Refresh()
if (-not $proc.HasExited) {
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $proc.CloseMainWindow() | Out-Null; Start-Sleep -Milliseconds 600 }
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}

$events | Format-Table -AutoSize
