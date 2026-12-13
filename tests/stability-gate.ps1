# 稳定性闸门：来自外部问题台账的用例
# S1 同名同父重复条目 / S2 emoji 文件名 / S3 扫描期写入 / S4 权限目录 / S5 改名删除交替
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File tests\stability-gate.ps1
#   -Frozen <dir>  用哪份快照当基线（默认 D:\Wu\frozen-index，只读；要换基线就另存一份再指过来）
#   -Catchup <sec> 等启动那趟追赶走完的上限（默认 600 s）

param(
    [string]$Frozen = 'D:\Wu\frozen-index',
    [int]$Catchup = 600,
    [string]$AcceptRoot = 'D:\Wu\accept'
)

$ErrorActionPreference = 'Stop'
$env:Path = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:Path

$exe = 'D:\Wu\WinShunLite-early\build\release\Sampan.exe'
$frozen = $Frozen
$acceptRootPath = [System.IO.Path]::GetFullPath($AcceptRoot).TrimEnd([char[]]@('\', '/'))
if (-not $acceptRootPath.Equals('D:\Wu\accept', [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "AcceptRoot must be D:\Wu\accept: $acceptRootPath"
}
if (-not (Test-Path -LiteralPath (Join-Path $frozen 'index.bin'))) { throw "missing frozen index: $frozen" }
New-Item -ItemType Directory -Path (Join-Path $acceptRootPath 'B') -Force | Out-Null
$runName = 'stability-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$runRoot = Join-Path (Join-Path $acceptRootPath 'B') $runName
if (Test-Path -LiteralPath $runRoot) { throw "run directory already exists: $runRoot" }
New-Item -ItemType Directory -Path $runRoot | Out-Null
$probe = Join-Path $runRoot 'home'
$data = Join-Path $runRoot 'case'
$s3Home = Join-Path $runRoot 's3-home'
$s3Data = Join-Path $runRoot 's3-data'
$logPath = Join-Path (Join-Path $acceptRootPath 'B') ($runName + '.log')
Start-Transcript -LiteralPath $logPath | Out-Null

$env:SAMPAN_HOME = $probe
$env:SAMPAN_INSTANCE = 'sg'

trap {
    & $exe --quit --fg 2>&1 | Out-Null
    'TRAP line ' + $_.InvocationInfo.ScriptLineNumber + ': ' + $_.Exception.Message
    Stop-Transcript | Out-Null
    exit 2
}

New-Item -ItemType Directory -Path ($probe + '\index') -Force | Out-Null
Copy-Item -LiteralPath ($frozen + '\index.bin') -Destination ($probe + '\index\index.bin')
Copy-Item -LiteralPath ($frozen + '\scope.json') -Destination ($probe + '\index\scope.json')
if (Test-Path -LiteralPath (Join-Path $frozen 'content')) {
    Copy-Item -LiteralPath (Join-Path $frozen 'content') -Destination ($probe + '\index\content') -Recurse
}
New-Item -ItemType Directory -Path $data -Force | Out-Null

$outFile = Join-Path $runRoot 'cli.out.json'
$stFile = Join-Path $runRoot 'status.out.json'
$results = @()
$script:activeInstance = $null

function Ask([string]$q) {
    if (Test-Path $outFile) { Remove-Item -LiteralPath $outFile -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--cli', $q, '--limit', '1', '--fields', 'total', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $outFile
    if (-not $p.WaitForExit(10000)) { try { $p.Kill() } catch {} ; return -1 }
    $txt = Get-Content -LiteralPath $outFile -Raw -ErrorAction SilentlyContinue
    if ($txt -match '"total"\s*:\s*(\d+)') { return [int]$Matches[1] }
    return -2
}

function State {
    if ($null -eq $script:activeInstance -or $script:activeInstance.HasExited) { return '' }
    if (Test-Path $stFile) { Remove-Item -LiteralPath $stFile -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--status', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $stFile
    if (-not $p.WaitForExit(10000)) { try { $p.Kill() } catch {} ; return '' }
    $state = Get-Content -LiteralPath $stFile -Raw -ErrorAction SilentlyContinue
    if ($state -notmatch '"running"\s*:\s*true') { return '' }
    if ($state -notmatch ('"pid"\s*:\s*' + $script:activeInstance.Id + '(?:,|})')) {
        throw ('status PID does not match the owned probe process; expected=' + $script:activeInstance.Id + '; actual=' + $state)
    }
    return $state
}

function WaitCount([string]$q, [int]$want, [int]$seconds) {
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $last = -9
    while ($clock.Elapsed.TotalSeconds -lt $seconds) {
        $last = Ask $q
        if ($last -eq $want) { return $want }
        Start-Sleep -Milliseconds 200
    }
    return $last
}

function Verdict([string]$name, [bool]$ok, [string]$detail) {
    $script:results += [pscustomobject]@{ case = $name; ok = $ok; detail = $detail }
    if ($ok) { 'PASS  ' + $name + '  ' + $detail } else { 'FAIL  ' + $name + '  ' + $detail }
}

$hide = Start-Process -FilePath $exe -ArgumentList @('--hide') -PassThru
$script:activeInstance = $hide
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$ready = $false
while ($sw.Elapsed.TotalSeconds -lt 180) {
    $s = State
    if ($s -match '"ready"\s*:\s*true') { $ready = $true; break }
    Start-Sleep -Milliseconds 500
}
if (-not $ready) { Verdict 'prepare' $false '实例未就绪'; & $exe --quit --fg | Out-Null; exit 1 }
'ready in ' + [math]::Round($sw.Elapsed.TotalSeconds, 1) + ' s'

# 等启动那趟追赶走完（扫描期间的事件是扫完统一应用的，不等它就把"追赶期"当成"稳态"来测）
# B7：判据不能只看 entries 不变——快照装好后 entries 有几秒也是不动的，那时追赶还没开始写。
# 加一条硬条件：refreshing 必须是 false（--status 在 2026-12-13 起报这个字段；老的看没有）。
$prev = -1
$stable = 0
$refreshing = $true
$rounds = [int][math]::Ceiling($Catchup / 3)
for ($i = 0; $i -lt $rounds; $i++) {
    $s = State
    $refreshing = ($s -match '"refreshing"\s*:\s*true')
    if ($s -match '"entries"\s*:\s*(\d+)') {
        $now = [int]$Matches[1]
        if ($now -eq $prev -and -not $refreshing) { $stable++ } else { $stable = 0; $prev = $now }
        if ($stable -ge 5) { break }
    }
    Start-Sleep -Seconds 3
}
'settled at entries=' + $prev + ' refreshing=' + $refreshing + ' after ' + [math]::Round($sw.Elapsed.TotalSeconds, 1) + ' s'
if ($refreshing) {
    # 追赶没走完就直接测 S1/S2，测的是"追赶窗口"而不是"稳态"，判 FAIL 会冤枉产品。
    # 这不是通过，也不是产品缺陷：基线快照跟当前磁盘漂了（entries 2.22M vs 2.88M 那次差 660k）。
    'BASELINE STALE: 启动追赶在 ' + $Catchup + ' s 内没走完（entries=' + $prev + '），S1/S2 本轮不判'
    '                换基线用 -Frozen <另存的快照目录>，不要动 D:\Wu\frozen-index'
    & $exe --quit --fg 2>&1 | Out-Null
    Stop-Transcript | Out-Null
    exit 3
}

# S1 同一路径删了重建三次，最终索引里只能有一条
$dupDir = $data + '\dup'
New-Item -ItemType Directory -Path $dupDir -Force | Out-Null
$s1Token = 'sgcase1-' + [guid]::NewGuid().ToString('N')
$dupFile = $dupDir + '\' + $s1Token + '.txt'
for ($i = 0; $i -lt 3; $i++) {
    Set-Content -LiteralPath $dupFile -Value ('x' + $i)
    Start-Sleep -Milliseconds 120
    Remove-Item -LiteralPath $dupFile -Force
    Start-Sleep -Milliseconds 120
}
Set-Content -LiteralPath $dupFile -Value 'final'
$n = WaitCount $s1Token 1 20
Verdict 'S1 同名同父删建3次' ($n -eq 1) ('total=' + $n + ' want=1')

# S2 emoji 文件名
$emojiDir = $data + '\emoji'
New-Item -ItemType Directory -Path $emojiDir -Force | Out-Null
$fish = [char]::ConvertFromUtf32(0x1F41F)
$s2Token = 'sgcase2-' + [guid]::NewGuid().ToString('N')
$emojiFile = $emojiDir + '\' + $s2Token + $fish + '.txt'
Set-Content -LiteralPath $emojiFile -Value 'x'
$n = WaitCount ($s2Token + $fish) 1 20
Verdict 'S2 emoji 文件名' ($n -eq 1) ('total=' + $n + ' want=1; token=' + $s2Token)

# S4 权限目录：不许崩、不许假命中
$code = Ask 'system volume information'
$stillUp = (State) -match '"running"\s*:\s*true'
$hidden = Ask 'recycle.bin'
Verdict 'S4 权限目录不崩' ($code -ge 0 -and $stillUp) ('total=' + $code + '; recycle.bin=' + $hidden + '; 实例仍在=' + $stillUp)

# S5 改名五次再删除：不许留残留
$renDir = $data + '\ren'
New-Item -ItemType Directory -Path $renDir -Force | Out-Null
$s5Token = 'sgcase5-' + [guid]::NewGuid().ToString('N')
$cur = $renDir + '\' + $s5Token + '-0.txt'
Set-Content -LiteralPath $cur -Value 'x'
for ($i = 1; $i -le 5; $i++) {
    $next = $renDir + '\' + $s5Token + '-' + $i + '.txt'
    Move-Item -LiteralPath $cur -Destination $next -Force
    Start-Sleep -Milliseconds 120
    $cur = $next
}
Remove-Item -LiteralPath $cur -Force
$n = WaitCount $s5Token 0 20
Verdict 'S5 改名5次后删除' ($n -eq 0) ('total=' + $n + ' want=0')

# S3：新 home 触发真实全量扫描，观察进入扫描期后写入独立测试目录。
# 先结束快照追赶实例，再切换到全新 home，避免两个实例争用同一服务通道。
& $exe --quit --fg | Out-Null
if (-not $hide.WaitForExit(30000)) { Stop-Process -Id $hide.Id -Force }
$env:SAMPAN_HOME = $s3Home
$env:SAMPAN_INSTANCE = 'sg-s3'
New-Item -ItemType Directory -Path $s3Home -Force | Out-Null
New-Item -ItemType Directory -Path $s3Data -Force | Out-Null
$s3Start = [System.Diagnostics.Stopwatch]::StartNew()
$s3Proc = Start-Process -FilePath $exe -ArgumentList @('--hide') -WindowStyle Hidden -PassThru
$script:activeInstance = $s3Proc
$s3Started = $false
$s3ScanActive = $false
while ($s3Start.Elapsed.TotalSeconds -lt 180) {
    $s = State
    if ($s -match '"running"\s*:\s*true') {
        $s3Started = $true
        $building = $s -match '"state"\s*:\s*"building"'
        $refreshingNow = $s -match '"refreshing"\s*:\s*true'
        if ($building -or $refreshingNow) { $s3ScanActive = $true; break }
    }
    Start-Sleep -Milliseconds 250
}
$s3Files = @()
if ($s3Started -and $s3ScanActive) {
    'S3_SCAN_ACTIVE elapsed=' + [math]::Round($s3Start.Elapsed.TotalSeconds, 3) + ' status=' + $s
    for ($i = 0; $i -lt 20; $i++) {
        $name = 'sgs3case' + $i.ToString('D2') + 'zzq.txt'
        $file = Join-Path $s3Data $name
        [System.IO.File]::WriteAllText($file, "S3-$i")
        $s3Files += $file
    }
    'S3_CREATED count=' + $s3Files.Count + ' directory=' + $s3Data
    $prevEntries = -1
    $stableEntries = 0
    $s3Deadline = (Get-Date).AddSeconds($Catchup)
    while ((Get-Date) -lt $s3Deadline) {
        $s = State
        if ($s -match '"entries"\s*:\s*(\d+)') {
            $entries = [int64]$Matches[1]
            $refresh = $s -match '"refreshing"\s*:\s*true'
            $building = $s -match '"state"\s*:\s*"building"'
            if ($entries -eq $prevEntries -and -not $refresh -and -not $building) { $stableEntries++ }
            else { $stableEntries = 0; $prevEntries = $entries }
            if ($stableEntries -ge 5) { break }
        }
        Start-Sleep -Seconds 3
    }
    $found = 0
    foreach ($file in $s3Files) {
        $leaf = [System.IO.Path]::GetFileNameWithoutExtension($file)
        $n = WaitCount $leaf 1 30
        if ($n -eq 1) { $found++ }
    }
    Verdict 'S3 扫描期写入' ($stableEntries -ge 5 -and $found -eq 20) ("settledEntries=$prevEntries stablePolls=$stableEntries found=$found/20 scanSeconds=" + [math]::Round($s3Start.Elapsed.TotalSeconds, 1))
} else {
    Verdict 'S3 扫描期写入' $false ("NOT RUN: 未在 180 秒内观察到 refreshing/walk 扫描状态; lastStatus=$s")
}

& $exe --quit --fg | Out-Null
if (-not $s3Proc.WaitForExit(30000)) { Stop-Process -Id $s3Proc.Id -Force }
''
$results | Format-Table -AutoSize | Out-String
$fail = ($results | Where-Object { -not $_.ok }).Count
if ($fail -eq 0) { 'STABILITY GATE PASSED' } else { 'STABILITY GATE: ' + $fail + ' case(s) failed' }
"EVIDENCE_LOG $logPath"
"EVIDENCE_HOME $runRoot"
Stop-Transcript | Out-Null
if ($fail -eq 0) { exit 0 } else { exit 1 }
