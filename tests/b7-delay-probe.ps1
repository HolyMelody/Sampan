# B7 追问：启动那趟追赶（syncWithDisk / journal replay）进行中新建的文件，
# 是"到头来能搜到"（事件进了日志、扫完回放），还是"再也搜不到"（事件丢了）。
#
# powershell -NoProfile -ExecutionPolicy Bypass -File tests\b7-delay-probe.ps1 -HomeDir D:\Wu\b7c -Instance b7c
param(
    [Parameter(Mandatory = $true)][string]$HomeDir,
    [Parameter(Mandatory = $true)][string]$Instance,
    [string]$Frozen = 'D:\Wu\frozen-index',
    [string]$CaseDir = 'D:\Wu\b7-case',
    [int]$CatchUpLimit = 150,
    [int]$AfterSettle = 90
)

$ErrorActionPreference = 'Stop'
$env:Path = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:Path
$exe = 'D:\Wu\WinShunLite-early\build\release\Sampan.exe'
$env:SAMPAN_HOME = $HomeDir
$env:SAMPAN_INSTANCE = $Instance

$timeline = $HomeDir + '-delay.txt'
$tmp = Join-Path $env:TEMP ($Instance + '-st.txt')

function Status {
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--status', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $tmp
    if (-not $p.WaitForExit(8000)) { try { $p.Kill() } catch { }; return $null }
    $raw = Get-Content -LiteralPath $tmp -Raw -ErrorAction SilentlyContinue
    if (-not $raw) { return $null }
    try { return (ConvertFrom-Json $raw) } catch { return $null }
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

function Say([string]$text) {
    $text = 't=' + [math]::Round($script:sw.Elapsed.TotalSeconds, 1) + ' ' + $text
    $text
    Add-Content -LiteralPath $script:timeline -Value $text -Encoding UTF8
}

& $exe --quit 2>&1 | Out-Null
for ($i = 0; $i -lt 20; $i++) { Start-Sleep -Milliseconds 500; $s = Status; if ($s -and -not $s.running) { break } }
for ($i = 0; $i -lt 8 -and (Test-Path -LiteralPath $HomeDir); $i++) {
    try { Remove-Item -LiteralPath $HomeDir -Recurse -Force -ErrorAction Stop } catch { Start-Sleep -Seconds 1 }
}
if (Test-Path -LiteralPath $CaseDir) { Remove-Item -LiteralPath $CaseDir -Recurse -Force }
New-Item -ItemType Directory -Path $CaseDir -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $HomeDir 'index') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $Frozen 'index.bin') -Destination (Join-Path $HomeDir 'index\index.bin')
Copy-Item -LiteralPath (Join-Path $Frozen 'scope.json') -Destination (Join-Path $HomeDir 'index\scope.json')
Copy-Item -LiteralPath (Join-Path $Frozen 'content') -Destination (Join-Path $HomeDir 'index\content') -Recurse

if (Test-Path -LiteralPath $timeline) { Remove-Item -LiteralPath $timeline -Force }
Add-Content -LiteralPath $timeline -Value ('# delay probe home=' + $HomeDir) -Encoding UTF8

$script:sw = [System.Diagnostics.Stopwatch]::StartNew()
$script:timeline = $timeline
$hide = Start-Process -FilePath $exe -ArgumentList @('--hide') -PassThru

# 基线：快照装好那一刻的条目数
$base = 0
for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 400
    $s = Status
    if ($s -and $s.ready -and $s.entries) { $base = [int]$s.entries; break }
}
Say ('baseline entries=' + $base + ' state=' + $s.state)

# 等追赶真的开始写：entries 涨过基线 500
$began = $false
$clock = [System.Diagnostics.Stopwatch]::StartNew()
while ($clock.Elapsed.TotalSeconds -lt $CatchUpLimit) {
    Start-Sleep -Milliseconds 800
    $s = Status
    if ($s -and $s.entries -and ([int]$s.entries -gt ($base + 500))) { $began = $true; break }
}
Say ('catch-up began=' + $began + ' entries=' + $s.entries + ' state=' + $s.state + ' refreshing=' + $s.refreshing)

# 追赶中新建一个文件，然后一直问
$file = Join-Path $CaseDir 'b7waitzzq.txt'
Set-Content -LiteralPath $file -Value 'x' -Encoding UTF8
$madeAt = [math]::Round($script:sw.Elapsed.TotalSeconds, 1)
Say ('made file at t=' + $madeAt)

$foundAt = 0
$firstAsk = -99
$clock = [System.Diagnostics.Stopwatch]::StartNew()
while ($clock.Elapsed.TotalSeconds -lt ($CatchUpLimit + $AfterSettle)) {
    $n = Ask 'b7waitzzq'
    if ($firstAsk -eq -99) { $firstAsk = $n }
    $s = Status
    if ($n -eq 1 -and $foundAt -eq 0) {
        $foundAt = [math]::Round($script:sw.Elapsed.TotalSeconds, 1)
        Say ('FOUND total=1 at t=' + $foundAt + ' ( ' + [math]::Round($foundAt - $madeAt, 1) + ' s after the file was made, entries=' + $s.entries + ' state=' + $s.state + ' refreshing=' + $s.refreshing + ')')
        break
    }
    if (($clock.Elapsed.TotalSeconds % 6) -lt 1) {
        Say ('query total=' + $n + ' entries=' + $s.entries + ' state=' + $s.state + ' refreshing=' + $s.refreshing + ' watched=' + (@($s.watched) -join ',') + ' fallback=' + (@($s.fallback).Count))
    }
    Start-Sleep -Milliseconds 1500
}

if ($foundAt -eq 0) {
    Say ('NOT FOUND after ' + [math]::Round($clock.Elapsed.TotalSeconds, 1) + ' s; first ask returned ' + $firstAsk + '; entries=' + $s.entries + ' state=' + $s.state)
    # 稳定之后再问一次：扫完回放该把它带回来；再问不到就是真丢了
    $prev = -1
    $stable = 0
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Seconds 2
        $s = Status
        if ($s -and $s.entries) {
            $now = [int]$s.entries
            if ($now -eq $prev) { $stable++ } else { $stable = 0; $prev = $now }
            if ($stable -ge 3) { break }
        }
    }
    $n = Ask 'b7waitzzq'
    Say ('after settle: total=' + $n + ' entries=' + $prev + ' state=' + $s.state + ' refreshing=' + $s.refreshing)
}

& $exe --quit 2>&1 | Out-Null
Start-Sleep -Milliseconds 800
''
'==== delay ===='
'baseline=' + $base + ' began=' + $began + ' madeAt=' + $madeAt + ' foundAt=' + $foundAt
'timeline: ' + $timeline
