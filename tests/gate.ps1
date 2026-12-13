# Search regression gate against a fixed, read-only snapshot.
# The semantic golden records each query's total, returned-row count, ordered
# result digest, and case-sensitive path-set digest. Timings and scan diagnostics
# are written to a separate per-run performance log and never affect PASS.
# Re-recording is intentionally manual: compare the complete diff and an
# independent result-count source before editing gate-golden.txt.
param(
    [string]$Index = 'D:\Wu\frozen-index',
    [string]$Golden = (Join-Path $PSScriptRoot 'gate-golden.txt'),
    [string]$PerfGolden = (Join-Path $PSScriptRoot 'gate-perf-golden.txt'),
    [string]$Queries = (Join-Path $PSScriptRoot 'gate-queries.txt'),
    [string]$LogDirectory = 'D:\Wu\accept\B',
    [int]$Limit = 200,
    [int]$Runs = 3
)

$ErrorActionPreference = 'Stop'
$wsab = Join-Path $PSScriptRoot '..\build\release\wsab.exe'
if (-not (Test-Path -LiteralPath $wsab)) { throw "no wsab.exe at $wsab — build it first" }
if (-not (Test-Path -LiteralPath (Join-Path $Index 'index.bin'))) { throw "no index.bin in $Index" }
if (-not (Test-Path -LiteralPath $Golden)) { throw "no semantic golden at $Golden" }
$env:PATH = "C:\Windows\System32;C:\Windows;D:\Qt\6.10.3\msvc2022_64\bin;$env:PATH"
New-Item -ItemType Directory -Path $LogDirectory -Force | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$raw = Join-Path $LogDirectory "gate-$stamp-results.txt"
$perf = Join-Path $LogDirectory "gate-$stamp-perf.log"
$runlog = Join-Path $LogDirectory "gate-$stamp-run.log"

& $wsab $Index $Queries $raw $Limit $Runs 2>&1 | Out-File -LiteralPath $runlog -Encoding utf8
$code = $LASTEXITCODE
if ($code -ne 0) { throw "wsab failed ($code); see $runlog" }
if (-not (Test-Path -LiteralPath $raw)) { throw "wsab did not write results; see $runlog" }

$lines = [System.IO.File]::ReadAllLines($raw, [System.Text.Encoding]::UTF8)
$semantic = New-Object 'System.Collections.Generic.List[string]'
$performance = New-Object 'System.Collections.Generic.List[string]'
$semantic.Add('# Sampan semantic golden v2')
$semantic.Add("# limit=$Limit; stores ordered-result and case-sensitive hit-set SHA-256 digests; duplicate rows retained")
$performance.Add("# Run $stamp; machine-local measurements, informational only")
$query = $null
$total = $null
$paths = New-Object 'System.Collections.Generic.List[string]'
$finishQuery = {
    if ($null -eq $query) { return }
    if ($null -eq $total) { throw "missing total for query [$query]" }
    $ordered = $paths.ToArray()
    $set = $ordered.Clone()
    [Array]::Sort($set, [System.StringComparer]::Ordinal)
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $orderedDigest = ([BitConverter]::ToString($sha.ComputeHash($encoding.GetBytes([string]::Join("`n", $ordered))))).Replace('-', '').ToLowerInvariant()
        $setDigest = ([BitConverter]::ToString($sha.ComputeHash($encoding.GetBytes([string]::Join("`n", $set))))).Replace('-', '').ToLowerInvariant()
    } finally { $sha.Dispose() }
    $semantic.Add("== $query")
    $semantic.Add("total $total")
    $semantic.Add("returned $($ordered.Length)")
    $semantic.Add("paths-ordered-sha256 $orderedDigest")
    $semantic.Add("paths-set-sha256 $setDigest")
}
foreach ($line in $lines) {
    if ($line.StartsWith('== ')) {
        & $finishQuery
        $query = $line.Substring(3)
        $total = $null
        $paths.Clear()
        $performance.Add($line)
        continue
    }
    if ($line -match '^total (\d+)$') { $total = $Matches[1]; continue }
    if ($line.StartsWith('#')) { $performance.Add($line); continue }
    if (-not [string]::IsNullOrEmpty($line)) { $paths.Add($line) }
}
& $finishQuery

$utf8 = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($perf, ($performance -join "`r`n") + "`r`n", $utf8)
$actualText = ($semantic -join "`r`n") + "`r`n"
$expectedText = [System.IO.File]::ReadAllText($Golden, [System.Text.Encoding]::UTF8) -replace "`r?`n", "`r`n"
$expectedLines = $expectedText.TrimEnd("`r`n").Split(@("`r`n"), [System.StringSplitOptions]::None)
$actualLines = $actualText.TrimEnd("`r`n").Split(@("`r`n"), [System.StringSplitOptions]::None)
$diff = New-Object 'System.Collections.Generic.List[string]'
$common = [Math]::Min($expectedLines.Length, $actualLines.Length)
for ($i = 0; $i -lt $common; $i++) {
    if ($expectedLines[$i] -cne $actualLines[$i]) { $diff.Add("line $($i + 1): expected=[$($expectedLines[$i])] actual=[$($actualLines[$i])]") }
}
if ($expectedLines.Length -ne $actualLines.Length) { $diff.Add("line-count expected=$($expectedLines.Length) actual=$($actualLines.Length)") }
[System.IO.File]::WriteAllText($raw, $actualText, $utf8)
if ($diff.Count) {
    [System.IO.File]::WriteAllLines((Join-Path $LogDirectory "gate-$stamp-diff.log"), $diff, $utf8)
    Write-Host "GATE FAILED: $($diff.Count) semantic difference(s)"
    $diff | Select-Object -First 20 | ForEach-Object { Write-Host $_ }
    Write-Host "Raw results: $raw"
    Write-Host "Performance log: $perf"
    exit 1
}
Write-Host 'GATE PASSED: semantic totals and path sets match'
Write-Host "Raw results: $raw"
Write-Host "Performance log: $perf"
exit 0
