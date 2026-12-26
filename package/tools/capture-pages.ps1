<#
.SYNOPSIS
    把安装向导逐页截图，用来核对界面（只截图，不会真的安装）。

.DESCRIPTION
    启动安装包 → 置顶 → 每页截一张 → 按 Enter 翻页 → 抓完直接关窗口。
    截图落在 build\shots\pageN.png；对照完删掉即可（build\ 已被 .gitignore 忽略）。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File package\tools\capture-pages.ps1
    powershell -ExecutionPolicy Bypass -File package\tools\capture-pages.ps1 -Pages 3
#>
param(
    [string]$Exe = "",
    [string]$OutDir = "",
    [int]$Pages = 3
)

$Repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Exe) {
    $cand = Get-ChildItem (Join-Path $Repo "package\build\out") -Filter "LiteMark-Setup-*.exe" `
        -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $cand) { throw "未找到安装包：请先打包或用 -Exe 指定" }
    $Exe = $cand.FullName
}
if (-not $OutDir) { $OutDir = Join-Path $Repo "package\build\shots" }

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class W {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@

New-Item -ItemType Directory -Force $OutDir | Out-Null
Get-ChildItem $OutDir -Filter *.png -ErrorAction SilentlyContinue | Remove-Item -Force

$p = Start-Process -FilePath $Exe -PassThru
Start-Sleep -Seconds 7

$hwnd = [IntPtr]::Zero
for ($i = 0; $i -lt 20; $i++) {
    $hwnd = $p.MainWindowHandle
    if ($hwnd -ne [IntPtr]::Zero) { break }
    $p.Refresh(); Start-Sleep -Milliseconds 500
}
if ($hwnd -eq [IntPtr]::Zero) { throw "找不到安装器窗口" }

[W]::ShowWindow($hwnd, 9) | Out-Null
[W]::SetWindowPos($hwnd, [IntPtr](-1), 0, 0, 0, 0, 0x0003) | Out-Null
[W]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 800

for ($n = 1; $n -le $Pages; $n++) {
    $r = New-Object W+RECT
    [W]::GetWindowRect($hwnd, [ref]$r) | Out-Null
    $w = $r.R - $r.L; $h = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
    $path = Join-Path $OutDir ("page{0}.png" -f $n)
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Output ("page{0}: {1}  ({2}x{3} @ {4},{5})" -f $n, $path, $w, $h, $r.L, $r.T)
    if ($n -lt $Pages) {
        [W]::SetForegroundWindow($hwnd) | Out-Null
        Start-Sleep -Milliseconds 300
        # 直接给窗口投 Enter：SetForegroundWindow 不一定给得了键盘焦点
        [W]::PostMessage($hwnd, 0x0100, [IntPtr]13, [IntPtr]0x001C0001) | Out-Null
        Start-Sleep -Milliseconds 80
        [W]::PostMessage($hwnd, 0x0101, [IntPtr]13, [IntPtr]0xC01C0001) | Out-Null
        Start-Sleep -Milliseconds 2500
    }
}

# 直接关掉，不进入安装
[W]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 2
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
Write-Output "closed"
