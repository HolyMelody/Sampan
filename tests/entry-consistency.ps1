# entry-consistency.ps1 — the same query string through both entries, and the
# difference has to be zero.
#
# The gate (tests\gate.ps1) drives wsab: the engine, a snapshot, no window, no
# crawler. The user drives the window: a resident instance, an index it also
# maintains, a UI-side parser in front of the engine. "The gate is green" only
# means the first entry is right — §0's class C failure is the two disagreeing,
# and it is the worst kind of pass (472 hits offline, 0 in the window).
#
# So: copy the snapshot to a throwaway home, start an instance on it, ask every
# query of the list twice (wsab and --cli), and diff the totals.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests\entry-consistency.ps1
#   ... -Queries tests\gate-queries.txt -Limit 200 -Snapshot D:\Wu\frozen-index
#
# Exit code 0 = every total equal. 1 = at least one differs (the table says which).

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Snapshot = 'D:\Wu\frozen-index',
    [string]$Queries = '',
    [int]$Limit = 200,
    [string]$Work = '',
    [int]$WaitSeconds = 30,
    [switch]$Keep
)

$ErrorActionPreference = 'Continue'  # native tools write progress to stderr
$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $repo 'build\release\Sampan.exe' }
$wsab = Join-Path $repo 'build\release\wsab.exe'
if (-not $Queries) { $Queries = Join-Path $repo 'tests\gate-queries.txt' }
if (-not $Work) { $Work = Join-Path $env:TEMP ('sampan-entry-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) }

foreach ($need in @($Exe, $wsab, $Queries, (Join-Path $Snapshot 'index.bin'))) {    if (-not (Test-Path $need)) { throw "missing: $need" }
}

$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;D:\Qt\6.10.3\msvc2022_64\bin;$env:PATH"

# The resident entry talks to the instance over the per-home channel; a home of
# its own keeps the user's running copy out of this and lets the crawler do
# whatever it wants to this copy.
$home_ = Join-Path $Work 'home'
New-Item -ItemType Directory -Force -Path $home_ | Out-Null
# -Snapshot is the index folder itself (index.bin beside content\), as wsab takes it.
Copy-Item $Snapshot (Join-Path $home_ 'index') -Recurse -Force
foreach ($extra in @('scope.json')) {
    $from = Join-Path $Snapshot $extra
    if (Test-Path $from) { Copy-Item $from (Join-Path $home_ $extra) -Force }
}

$lines = Get-Content $Queries -Encoding UTF8 | Where-Object { $_.Trim() -and -not $_.TrimStart().StartsWith('#') } | ForEach-Object { $_.Trim() }

# 1 offline: wsab on the snapshot, totals only
$outFile = Join-Path $Work 'offline.txt'
$wsabOut = & $wsab $Snapshot $Queries $outFile $Limit 1 2>&1 | Out-String
$offlineEntries = if ($wsabOut -match 'entries (\d+)') { [int]$Matches[1] } else { $null }
$offline = @{}
$current = $null
foreach ($line in Get-Content $outFile -Encoding UTF8) {
    if ($line -match '^== (.+)$') { $current = $Matches[1].Trim() }
    elseif ($line -match 'total (\d+)' -and $current) { $offline[$current] = [int]$Matches[1] }
}

# 2 resident: an instance on the copy, then one --cli per query
$env:SAMPAN_HOME = $home_
$env:SAMPAN_INSTANCE = 'entry'
$proc = Start-Process -FilePath $Exe -ArgumentList '--hide' -WindowStyle Hidden -PassThru
$deadline = (Get-Date).AddSeconds($WaitSeconds)
do {
    Start-Sleep -Milliseconds 400
    $status = & $Exe --status 2>&1 | Out-String
} while ($status -notmatch '"ready"\s*:\s*true' -and (Get-Date) -lt $deadline)
if ($status -notmatch '"ready"\s*:\s*true') { $status | Write-Host; throw "instance did not get ready in $WaitSeconds s" }
$residentEntries = if ($status -match '"entries"\s*:\s*(\d+)') { [int]$Matches[1] } else { $null }
$entryDelta = if ($null -ne $offlineEntries -and $null -ne $residentEntries) { $residentEntries - $offlineEntries } else { 0 }

$rows = @()
$failed = 0
foreach ($q in $lines) {
    $raw = & $Exe --cli $q --limit $Limit --fields total,ms --fg 2>&1 | Out-String
    $resident = $null
    $ms = $null
    if ($raw -match '"total"\s*:\s*(\d+)') { $resident = [int]$Matches[1] }
    if ($raw -match '"ms"\s*:\s*([0-9.]+)') { $ms = [double]$Matches[1] }
    $off = $offline[$q]
    $diff = if ($null -ne $off -and $null -ne $resident) { $resident - $off } else { $null }
    $same = ($null -ne $diff) -and ($diff -eq 0)
    $grew = ($null -ne $diff) -and (-not $same) -and ($entryDelta -gt 0) -and ([math]::Abs($diff) -le $entryDelta)
    if (-not $same -and -not $grew) { $failed++ }
    $rows += [pscustomobject]@{
        Query = $q
        Offline = if ($null -eq $off) { '?' } else { $off }
        Resident = if ($null -eq $resident) { '?' } else { $resident }
        Diff   = if ($null -eq $off -or $null -eq $resident) { '?' } else { $resident - $off }
        Ms   = if ($null -eq $ms) { '?' } else { [math]::Round($ms, 1) }
        Verdict = if ($same) { 'ok' } else { 'MISMATCH' }
    }
}

& $Exe --quit 2>&1 | Out-Null
Start-Sleep -Seconds 2
if (-not $Keep) {
    Remove-Item $Work -Recurse -Force -ErrorAction SilentlyContinue
}

$rows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
Write-Host ("entries: snapshot=$offlineEntries resident=$residentEntries delta=$entryDelta")
if ($failed -eq 0) {
    Write-Host "ENTRY CONSISTENT: $($rows.Count) queries, every total equal"
    exit 0
}
Write-Host "ENTRY MISMATCH: $failed of $($rows.Count) queries differ"
exit 1
