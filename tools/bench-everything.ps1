# 用 Everything 官方 SDK 直连它的 IPC，测「一次查询到答案」的墙钟时间。
#
# 为什么不用 es.exe：本机装的是 1.4 便携版，目录里没有 es.exe；SDK 的
# Everything64.dll 走的就是 Everything 自己的 IPC 窗口，是它对外最短的一条路。
# 计时口径：Everything_QueryW(TRUE) 的往返，不含进程启动（进程只起一次）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\bench-everything.ps1
#   powershell ... -Queries D:\Wu\out\queries.txt -Max 200 -Runs 9
param(
    [string]$Queries = (Join-Path $PSScriptRoot '..\tests\bench\queries.txt'),
    [uint32]$Max = 200,
    [int]$Runs = 9,
    [string]$SdkDir = (Join-Path $env:TEMP 'everything-sdk')
)

$ErrorActionPreference = 'Stop'

# 1. 没 SDK 就下（238 KB，官方地址，缓存到临时目录）
$dll = Join-Path $SdkDir 'dll\Everything64.dll'
if (-not (Test-Path $dll)) {
    $zip = Join-Path $env:TEMP 'Everything-SDK.zip'
    if (-not (Test-Path $zip)) {
        Invoke-WebRequest -Uri 'https://www.voidtools.com/Everything-SDK.zip' -OutFile $zip -UseBasicParsing
    }
    Expand-Archive -Path $zip -DestinationPath $SdkDir -Force
}

# 2. Everything 得在跑（GUI 持有 IPC 窗口；只装服务是不够的）
Add-Type @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
public class SampanEvBench {
  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  public static extern IntPtr FindWindow(string cls, string name);
}
"@
if ([SampanEvBench]::FindWindow('EVERYTHING_TASKBAR_NOTIFICATION', $null) -eq [IntPtr]::Zero) {
    $exe = @('C:\Program Files\Everything\Everything.exe', 'E:\Everything\Everything.exe', 'D:\Everything\Everything.exe') |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $exe) { throw 'Everything 没在跑，也找不到 Everything.exe；先手动打开一次。' }
    Start-Process -FilePath $exe | Out-Null
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt 180) {
        Start-Sleep -Milliseconds 500
        if ([SampanEvBench]::FindWindow('EVERYTHING_TASKBAR_NOTIFICATION', $null) -ne [IntPtr]::Zero) { break }
    }
    "started Everything, waited $([math]::Round($sw.Elapsed.TotalSeconds,1)) s"
}

# 3. 计时
$code = @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
public class SampanEvQuery {
  [DllImport("DLLPLACEHOLDER", CharSet = CharSet.Unicode, EntryPoint = "Everything_SetSearchW")]
  public static extern void SetSearch(string s);
  [DllImport("DLLPLACEHOLDER")] public static extern void Everything_SetMax(uint n);
  [DllImport("DLLPLACEHOLDER")] public static extern void Everything_SetRequestFlags(uint f);
  [DllImport("DLLPLACEHOLDER")] public static extern bool Everything_QueryW(bool wait);
  [DllImport("DLLPLACEHOLDER")] public static extern uint Everything_GetNumResults();
  [DllImport("DLLPLACEHOLDER")] public static extern uint Everything_GetTotResults();
  public static string Measure(string q, uint max, int runs) {
    Everything_SetRequestFlags(0);   // 只要名字与路径，和 --fields path,name 同口径
    Everything_SetMax(max);
    SetSearch(q);
    if (!Everything_QueryW(true)) return "q=[" + q + "] ERR";
    uint tot = Everything_GetTotResults(), num = Everything_GetNumResults();
    double[] t = new double[runs];
    for (int i = 0; i < runs; i++) {
      var sw = Stopwatch.StartNew(); Everything_QueryW(true); sw.Stop();
      t[i] = sw.Elapsed.TotalMilliseconds;
    }
    Array.Sort(t);
    return string.Format("q=[{0}] total={1} returned={2} min={3:F1}ms p50={4:F1}ms max={5:F1}ms",
      q, tot, num, t[0], t[runs / 2], t[runs - 1]);
  }
}
"@
$code = $code.Replace('DLLPLACEHOLDER', $dll.Replace('\', '\\'))
Add-Type -TypeDefinition $code

$lines = [System.IO.File]::ReadAllLines((Resolve-Path $Queries), [System.Text.Encoding]::UTF8)
foreach ($q in $lines) {
    if ($q.Trim().Length -gt 0) { [SampanEvQuery]::Measure($q, $Max, $Runs) }
}
