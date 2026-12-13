# 测常驻实例的引擎耗时（ms / build_ms / scan_ms），与 wsab 离线口径可比。
#
# 为什么必须加 --fg：不加 --fg 的 ms 含排队等待（给键盘让路、后台工作），
# 不能拿来比速度。加 --fg 才是「一次按键的成本」。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\bench-sampan.ps1
#   powershell ... -Exe D:\Wu\Sampan\Sampan.exe -DataHome D:\Wu\Sampan -Instance fh -Stop
param(
    [string]$Exe = 'D:\Wu\WinShunLite-early\build\release\Sampan.exe',
    [string]$DataHome = 'D:\Wu\Sampan-dev-data',
    [string]$Instance = 'bench',
    [string]$Queries = (Join-Path $PSScriptRoot '..\tests\bench\queries.txt'),
    [int]$Runs = 3,
    [int]$Limit = 200,
    [switch]$Stop
)

$ErrorActionPreference = 'Stop'
$env:SAMPAN_HOME = $DataHome
$env:SAMPAN_INSTANCE = $Instance

if ($Stop) {
    & $Exe --quit 2>&1 | Out-Null
    "quit $Instance"
    return
}

# 没实例就先起一个（--hide 不弹窗），等到 ready
$st = & $Exe --status 2>&1 | Out-String
if ($st -notmatch '"ready"\s*:\s*true') {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Start-Process -FilePath $Exe -ArgumentList '--hide' | Out-Null
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 300
        $st = & $Exe --status 2>&1 | Out-String
        if ($st -match '"ready"\s*:\s*true') { break }
    }
    "started, ready in $([math]::Round($sw.Elapsed.TotalSeconds,2)) s"
}
$st.Trim() | ForEach-Object { "status: $_" }

$lines = [System.IO.File]::ReadAllLines((Resolve-Path $Queries), [System.Text.Encoding]::UTF8)
foreach ($q in $lines) {
    if ($q.Trim().Length -eq 0) { continue }
    $best = $null
    for ($r = 0; $r -lt $Runs; $r++) {
        $out = & $Exe --cli $q --limit $Limit --fields total,ms,build_ms,scan_ms --fg 2>&1 | Out-String
        $j = $null
        try { $j = $out | ConvertFrom-Json } catch { }
        if (-not ($j -and $j.ok)) { "q=[$q] fail: $($out.Trim())"; break }
        if (-not $best -or $j.ms -lt $best.ms) { $best = $j }
    }
    if ($best) {
        "q=[{0}] total={1} ms={2} build={3} scan={4}" -f $q, $best.total,
            [math]::Round($best.ms, 1), [math]::Round($best.build_ms, 1), [math]::Round($best.scan_ms, 1)
    }
}

# 峰值内存也一起报，稳定性专题要用
$p = Get-Process -Name Sampan -ErrorAction SilentlyContinue | Sort-Object StartTime -Descending | Select-Object -First 1
if ($p) {
    "proc $($p.Id): ws=$([math]::Round($p.WorkingSet64/1MB,1))MB priv=$([math]::Round($p.PrivateMemorySize64/1MB,1))MB threads=$($p.Threads.Count) cpu=$([math]::Round($p.CPU,1))s"
}
