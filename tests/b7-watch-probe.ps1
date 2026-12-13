# B7 监听器静默：同一套 S1/S2 在“追上启动那趟扫描之前”和“稳定之后”各跑一次，
# 每次读 --status 的 watched / fallback / suspended，把“监听在什么条件下静默失效”钉死。
#
# 两个 home 对照：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests\b7-watch-probe.ps1 -HomeDir D:\Wu\b7a -Instance b7a -Label frozen
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests\b7-watch-probe.ps1 -HomeDir D:\Wu\b7b -Instance b7b -Label fresh -Fresh
#
# 只读 D:\Wu\frozen-index（只拷贝，不改）；不碰部署实例（默认 home/实例）。
param(
    [Parameter(Mandatory = $true)][string]$HomeDir,
    [Parameter(Mandatory = $true)][string]$Instance,
    [string]$Label = 'run',
    [switch]$Fresh,
    [string]$Frozen = 'D:\Wu\frozen-index',
    [string]$CaseDir = 'D:\Wu\b7-case',
    [int]$ReadyLimit = 240,
    [int]$SettleLimit = 180
)

$ErrorActionPreference = 'Stop'
$env:Path = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:Path

$exe = 'D:\Wu\WinShunLite-early\build\release\Sampan.exe'
$env:SAMPAN_HOME = $HomeDir
$env:SAMPAN_INSTANCE = $Instance

$timeline = $HomeDir + '-timeline.txt'
$tmp = Join-Path $env:TEMP ($Instance + '-st.txt')

function Status {
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--status', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $tmp
    if (-not $p.WaitForExit(8000)) { try { $p.Kill() } catch { }; return $null }
    $raw = Get-Content -LiteralPath $tmp -Raw -ErrorAction SilentlyContinue
    if (-not $raw) { return $null }
    try { return (ConvertFrom-Json $raw) } catch { return $null }
}

function Line($s) {
    $clock = $script:sw
    $text = 't=' + [math]::Round($clock.Elapsed.TotalSeconds, 1)
    if ($s) {
        $watched = ''
        if ($s.watched) { $watched = ($s.watched -join ',') }
        $fallback = ''
        if ($s.fallback) {
            $fallback = ($s.fallback | ForEach-Object { $_.root + '[held=' + $_.held + '/folders=' + @($_.folders).Count + ']' }) -join ','
        }
        $suspended = ''
        if ($s.suspended) { $suspended = ($s.suspended -join ',') }
        $text += ' state=' + $s.state + ' ready=' + $s.ready + ' entries=' + $s.entries
        $text += ' changes=' + $s.follow_changes
        $text += ' watched=[' + $watched + '] fallback=[' + $fallback + '] suspended=[' + $suspended + ']'
    } else {
        $text += ' status=<no answer>'
    }
    $text
    Add-Content -LiteralPath $script:timeline -Value $text -Encoding UTF8
}

function Ask([string]$q) {
    $out = Join-Path $env:TEMP ($Instance + '-out.txt')
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--cli', $q, '--limit', '1', '--fields', 'total', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $out
    if (-not $p.WaitForExit(10000)) { try { $p.Kill() } catch { }; return -1 }
    $txt = Get-Content -LiteralPath $out -Raw -ErrorAction SilentlyContinue
    if ($txt -match '"total"\s*:\s*(\d+)') { return [int]$Matches[1] }
    return -2
}

function WaitFound([string]$q, [int]$want, [int]$seconds) {
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $last = -9
    while ($clock.Elapsed.TotalSeconds -lt $seconds) {
        $last = Ask $q
        if ($last -eq $want) { return @{ n = $last; ms = [int]$clock.ElapsedMilliseconds } }
        Start-Sleep -Milliseconds 200
    }
    return @{ n = $last; ms = [int]$clock.ElapsedMilliseconds }
}

function Round([string]$tag, [string]$base) {
    # S1：同一路径删了重建三次，最终只能有一条
    $dir = Join-Path $CaseDir ($base + '-dup')
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $file = Join-Path $dir ($base + '.txt')
    for ($i = 0; $i -lt 3; $i++) {
        Set-Content -LiteralPath $file -Value ('x' + $i) -Encoding UTF8
        Start-Sleep -Milliseconds 120
        Remove-Item -LiteralPath $file -Force
        Start-Sleep -Milliseconds 120
    }
    Set-Content -LiteralPath $file -Value 'final' -Encoding UTF8
    Line (Status)
    $r = WaitFound $base 1 20
    $ok1 = ($r.n -eq 1)
    "$tag S1 $base -> total=" + $r.n + ' after ' + $r.ms + ' ms ' + $(if ($ok1) { 'PASS' } else { 'FAIL' })
    Add-Content -LiteralPath $script:timeline -Value ("$tag S1 total=" + $r.n + ' ms=' + $r.ms + ' ' + $(if ($ok1) { 'PASS' } else { 'FAIL' }))

    # S2：emoji 文件名
    $dir2 = Join-Path $CaseDir ($base + '-emoji')
    New-Item -ItemType Directory -Path $dir2 -Force | Out-Null
    $fish = [char]::ConvertFromUtf32(0x1F41F)
    $file2 = Join-Path $dir2 ($base + $fish + '.txt')
    Set-Content -LiteralPath $file2 -Value 'x' -Encoding UTF8
    Line (Status)
    $r2 = WaitFound $base 1 20
    $emoji = Ask $fish
    $ok2 = ($r2.n -eq 1 -and $emoji -ge 1)
    "$tag S2 $base -> total=" + $r2.n + ' after ' + $r2.ms + ' ms; emoji=' + $emoji + ' ' + $(if ($ok2) { 'PASS' } else { 'FAIL' })
    Add-Content -LiteralPath $script:timeline -Value ("$tag S2 total=" + $r2.n + ' ms=' + $r2.ms + ' emoji=' + $emoji + ' ' + $(if ($ok2) { 'PASS' } else { 'FAIL' }))
    return ($ok1 -and $ok2)
}

# ---- 清场：上一趟实例、旧 home、旧用例 ----
& $exe --quit 2>&1 | Out-Null
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    $s = Status
    if ($s -and -not $s.running) { break }
}
for ($i = 0; $i -lt 8 -and (Test-Path -LiteralPath $HomeDir); $i++) {
    try { Remove-Item -LiteralPath $HomeDir -Recurse -Force -ErrorAction Stop } catch { Start-Sleep -Seconds 1 }
}
if (Test-Path -LiteralPath $CaseDir) { Remove-Item -LiteralPath $CaseDir -Recurse -Force }
New-Item -ItemType Directory -Path $CaseDir -Force | Out-Null
New-Item -ItemType Directory -Path $HomeDir -Force | Out-Null

if (-not $Fresh) {
    New-Item -ItemType Directory -Path (Join-Path $HomeDir 'index') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $Frozen 'index.bin') -Destination (Join-Path $HomeDir 'index\index.bin')
    Copy-Item -LiteralPath (Join-Path $Frozen 'scope.json') -Destination (Join-Path $HomeDir 'index\scope.json')
    Copy-Item -LiteralPath (Join-Path $Frozen 'content') -Destination (Join-Path $HomeDir 'index\content') -Recurse
}

if (Test-Path -LiteralPath $timeline) { Remove-Item -LiteralPath $timeline -Force }
Add-Content -LiteralPath $timeline -Value ('# B7 probe label=' + $Label + ' home=' + $HomeDir + ' instance=' + $Instance + ' fresh=' + [bool]$Fresh) -Encoding UTF8

$script:sw = [System.Diagnostics.Stopwatch]::StartNew()
$script:timeline = $timeline
$hide = Start-Process -FilePath $exe -ArgumentList @('--hide') -PassThru

# 第一次采样：进程在起来，先等到有应答
$s = $null
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    $s = Status
    if ($s -and $s.running) { break }
}
Line $s

# ---- 阶段一：就绪前的扫描窗口 ----
$ready = $false
$readyAt = 0
while ($script:sw.Elapsed.TotalSeconds -lt $ReadyLimit) {
    Start-Sleep -Milliseconds 700
    $s = Status
    Line $s
    if ($s -and $s.ready) { $ready = $true; $readyAt = [math]::Round($script:sw.Elapsed.TotalSeconds, 1); break }
}
'ready=' + $ready + ' at ' + $readyAt + ' s entries=' + $s.entries + ' watched=' + (@($s.watched) -join ',')
Add-Content -LiteralPath $timeline -Value ('# ready=' + $ready + ' at ' + $readyAt + ' s') -Encoding UTF8

# 就绪后立刻跑一轮：这时启动那趟扫描可能还在应用改动（“追上之前”）
$late = 0
$firstOk = $false
if ($ready) {
    $firstOk = Round 'R1' 'b7r1'
    $s = Status
    Line $s
}

# ---- 阶段二：等 entries 稳定（三次采样不变），再跑第二轮 ----
$prev = -1
$stable = 0
$settleAt = 0
while ($script:sw.Elapsed.TotalSeconds -lt ($ReadyLimit + $SettleLimit)) {
    Start-Sleep -Seconds 2
    $s = Status
    Line $s
    if ($s -and $s.entries) {
        $now = [int]$s.entries
        if ($now -eq $prev) { $stable++ } else { $stable = 0; $prev = $now }
        if ($stable -ge 3) { $settleAt = [math]::Round($script:sw.Elapsed.TotalSeconds, 1); break }
    }
}
'settled at ' + $settleAt + ' s entries=' + $prev
Add-Content -LiteralPath $timeline -Value ('# settled at ' + $settleAt + ' s entries=' + $prev) -Encoding UTF8

$secondOk = $false
if ($ready) {
    $secondOk = Round 'R2' 'b7r2'
    $s = Status
    Line $s
}

& $exe --quit 2>&1 | Out-Null
Start-Sleep -Milliseconds 800

''
'==== ' + $Label + ' ===='
'R1 (right after ready): ' + $(if ($firstOk) { 'PASS' } else { 'FAIL' })
'R2 (after settle)     : ' + $(if ($secondOk) { 'PASS' } else { 'FAIL' })
'timeline: ' + $timeline
