# Dev harness #3: hide between summons so every show() re-samples the backdrop,
# then read the append-only timer log to separate the cold sample from the warm ones.
param([string]$Tag = 'dev', [int]$Shows = 5)

$ErrorActionPreference = 'Stop'
if (-not ('Probe3' -as [type])) {
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Probe3 {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    public static IntPtr Frame(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                var c = new StringBuilder(256); GetClassName(h, c, 256);
                if (c.ToString() == "WinShunLiteFrame") { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
"@
}

$exe = 'D:\Wu\WinShunLite-phase4\build\lite\WinShunLite.exe'
$env:WINSHUNLITE_INSTANCE = $Tag
$env:WINSHUNLITE_HOME = 'D:\Book\_tmp\WinShunLite-devhome'
$env:PATH = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:PATH

$log = Join-Path $env:TEMP 'winshun_glass_ms.txt'
Remove-Item $log -ErrorAction SilentlyContinue

Get-Process WinShunLite -ErrorAction SilentlyContinue | Where-Object { $_.Path -like 'D:\Wu\WinShunLite*' } | ForEach-Object {
    $_.Kill(); $_.WaitForExit(2000) | Out-Null
}
Start-Sleep -Milliseconds 500

$p = Start-Process -FilePath $exe -ArgumentList '--show' -PassThru
Start-Sleep -Seconds 6
$h = [Probe3]::Frame([uint32]$p.Id)
"pid = $($p.Id) hwnd = $h visible=$([Probe3]::IsWindowVisible($h))"
$null = [Probe3]::PostMessage($h, 0x0006, [IntPtr]0, [IntPtr]0)   # WM_ACTIVATE / WA_INACTIVE
Start-Sleep -Milliseconds 600

foreach ($i in 1..$Shows) {
    Start-Process -FilePath $exe -ArgumentList '--show' -Wait | Out-Null
    Start-Sleep -Milliseconds 700
    "  show $i -> visible=$([Probe3]::IsWindowVisible($h))"
    $null = [Probe3]::PostMessage($h, 0x0006, [IntPtr]0, [IntPtr]0)
    Start-Sleep -Milliseconds 500
    "  hide $i -> visible=$([Probe3]::IsWindowVisible($h))"
}

if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(3000) | Out-Null }
"process gone = $($p.HasExited)"
"--- 采样耗时(ms)，第 1 行是冷启动 ---"
if (Test-Path $log) { Get-Content $log } else { 'no samples' }
