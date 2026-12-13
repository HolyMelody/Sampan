# 稳定性闸门：来自外部问题台账的用例
# S1 同名同父重复条目 / S2 emoji 文件名 / S3 扫描期写入（待做）/ S4 权限目录 / S5 改名删除交替
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File tests\stability-gate.ps1

$ErrorActionPreference = 'Stop'
$env:Path = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:Path

$exe = 'D:\Wu\WinShunLite-early\build\release\Sampan.exe'
$frozen = 'D:\Wu\frozen-index'
$probe = 'D:\Wu\probe-sg'
$data = 'D:\Wu\sg-case'

$env:SAMPAN_HOME = $probe
$env:SAMPAN_INSTANCE = 'sg'

trap {
    & $exe --quit 2>&1 | Out-Null
    'TRAP line ' + $_.InvocationInfo.ScriptLineNumber + ': ' + $_.Exception.Message
    exit 2
}

# 上一次跑挂掉时留下的实例会占着 index 目录，先请它退出
& $exe --quit 2>&1 | Out-Null
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    $line = & $exe --status --fg 2>&1 | Out-String
    if ($line -match '"running"\s*:\s*false') { break }
}
for ($i = 0; $i -lt 8 -and (Test-Path $probe); $i++) {
    try { Remove-Item -LiteralPath $probe -Recurse -Force -ErrorAction Stop } catch { Start-Sleep -Seconds 1 }
}

New-Item -ItemType Directory -Path ($probe + '\index') -Force | Out-Null
Copy-Item -LiteralPath ($frozen + '\index.bin') -Destination ($probe + '\index\index.bin')
Copy-Item -LiteralPath ($frozen + '\scope.json') -Destination ($probe + '\index\scope.json')
Copy-Item -LiteralPath ($frozen + '\content') -Destination ($probe + '\index\content') -Recurse
if (Test-Path $data) { Remove-Item -LiteralPath $data -Recurse -Force }
New-Item -ItemType Directory -Path $data -Force | Out-Null

$outFile = Join-Path -Path $env:TEMP -ChildPath 'sg-out.txt'
$stFile = Join-Path -Path $env:TEMP -ChildPath 'sg-st.txt'
$results = @()

function Ask([string]$q) {
    if (Test-Path $outFile) { Remove-Item -LiteralPath $outFile -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--cli', $q, '--limit', '1', '--fields', 'total', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $outFile
    if (-not $p.WaitForExit(10000)) { try { $p.Kill() } catch {} ; return -1 }
    $txt = Get-Content -LiteralPath $outFile -Raw -ErrorAction SilentlyContinue
    if ($txt -match '"total"\s*:\s*(\d+)') { return [int]$Matches[1] }
    return -2
}

function State {
    if (Test-Path $stFile) { Remove-Item -LiteralPath $stFile -Force }
    $p = Start-Process -FilePath $exe -ArgumentList @('--status', '--fg') -NoNewWindow -PassThru -RedirectStandardOutput $stFile
    if (-not $p.WaitForExit(10000)) { try { $p.Kill() } catch {} ; return '' }
    return (Get-Content -LiteralPath $stFile -Raw -ErrorAction SilentlyContinue)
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
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$ready = $false
while ($sw.Elapsed.TotalSeconds -lt 180) {
    $s = State
    if ($s -match '"ready"\s*:\s*true') { $ready = $true; break }
    Start-Sleep -Milliseconds 500
}
if (-not $ready) { Verdict 'prepare' $false '实例未就绪'; & $exe --quit | Out-Null; exit 1 }
'ready in ' + [math]::Round($sw.Elapsed.TotalSeconds, 1) + ' s'

# 等启动扫描走完（扫描期间的事件是扫完统一应用的，不等它就把"追赶期"当成"稳态"来测）
$prev = -1
$stable = 0
for ($i = 0; $i -lt 40; $i++) {
    $s = State
    if ($s -match '"entries"\s*:\s*(\d+)') {
        $now = [int]$Matches[1]
        if ($now -eq $prev) { $stable++ } else { $stable = 0; $prev = $now }
        if ($stable -ge 5) { break }
    }
    Start-Sleep -Seconds 3
}
'settled at entries=' + $prev + ' after ' + [math]::Round($sw.Elapsed.TotalSeconds, 1) + ' s'

# S1 同一路径删了重建三次，最终索引里只能有一条
$dupDir = $data + '\dup'
New-Item -ItemType Directory -Path $dupDir -Force | Out-Null
$dupFile = $dupDir + '\sgcase1zzq.txt'
for ($i = 0; $i -lt 3; $i++) {
    Set-Content -LiteralPath $dupFile -Value ('x' + $i)
    Start-Sleep -Milliseconds 120
    Remove-Item -LiteralPath $dupFile -Force
    Start-Sleep -Milliseconds 120
}
Set-Content -LiteralPath $dupFile -Value 'final'
$n = WaitCount 'sgcase1zzq' 1 20
Verdict 'S1 同名同父删建3次' ($n -eq 1) ('total=' + $n + ' want=1')

# S2 emoji 文件名
$emojiDir = $data + '\emoji'
New-Item -ItemType Directory -Path $emojiDir -Force | Out-Null
$fish = [char]::ConvertFromUtf32(0x1F41F)
$emojiFile = $emojiDir + '\sgcase2zzq' + $fish + '.txt'
Set-Content -LiteralPath $emojiFile -Value 'x'
$n = WaitCount 'sgcase2zzq' 1 20
$emojiCount = Ask $fish
Verdict 'S2 emoji 文件名' ($n -eq 1 -and $emojiCount -ge 1) ('total=' + $n + ' want=1; 搜 emoji 命中=' + $emojiCount)

# S4 权限目录：不许崩、不许假命中
$code = Ask 'system volume information'
$stillUp = (State) -match '"running"\s*:\s*true'
$hidden = Ask 'recycle.bin'
Verdict 'S4 权限目录不崩' ($code -ge 0 -and $stillUp) ('total=' + $code + '; recycle.bin=' + $hidden + '; 实例仍在=' + $stillUp)

# S5 改名五次再删除：不许留残留
$renDir = $data + '\ren'
New-Item -ItemType Directory -Path $renDir -Force | Out-Null
$cur = $renDir + '\sgcase5zzq-0.txt'
Set-Content -LiteralPath $cur -Value 'x'
for ($i = 1; $i -le 5; $i++) {
    $next = $renDir + '\sgcase5zzq-' + $i + '.txt'
    Move-Item -LiteralPath $cur -Destination $next -Force
    Start-Sleep -Milliseconds 120
    $cur = $next
}
Remove-Item -LiteralPath $cur -Force
$n = WaitCount 'sgcase5zzq' 0 20
Verdict 'S5 改名5次后删除' ($n -eq 0) ('total=' + $n + ' want=0')

# S3 扫描期写入：需要一次正在进行的建索引（新建 home 或选目录），本轮不跑
Verdict 'S3 扫描期写入' $false '未跑：要单独的建索引窗口，留待下一轮'

& $exe --quit | Out-Null
''
$results | Format-Table -AutoSize | Out-String
$fail = ($results | Where-Object { -not $_.ok }).Count
if ($fail -eq 0) { 'STABILITY GATE PASSED' } else { 'STABILITY GATE: ' + $fail + ' case(s) failed' }
