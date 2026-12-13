# Compare snapshot-only and resident CLI totals for the same query corpus.
# Every total must be exactly equal. Index growth is recorded as context and
# never excuses a mismatch. All native processes have explicit timeouts.
[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Snapshot = 'D:\Wu\frozen-index',
    [string]$Queries = '',
    [int]$Limit = 200,
    [string]$Work = '',
    [int]$WaitSeconds = 600,
    [int]$CommandTimeoutSeconds = 45,
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $repo 'build\release\Sampan.exe' }
$wsab = Join-Path $repo 'build\release\wsab.exe'
if (-not $Queries) { $Queries = Join-Path $PSScriptRoot 'gate-queries.txt' }
if (-not $Work) { $Work = Join-Path 'D:\Wu\accept\B' ('entry-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N')) }
$Work = [IO.Path]::GetFullPath($Work)
$allowedRoot = [IO.Path]::GetFullPath('D:\Wu\accept\B').TrimEnd('\') + '\'
if (-not $Work.StartsWith($allowedRoot, [StringComparison]::OrdinalIgnoreCase)) { throw "Work must be a unique child of D:\Wu\accept\B, got $Work" }
foreach ($need in @($Exe, $wsab, $Queries, (Join-Path $Snapshot 'index.bin'))) {
    if (-not (Test-Path -LiteralPath $need)) { throw "missing required path: $need" }
}
if ($Limit -lt 1 -or $WaitSeconds -lt 1 -or $CommandTimeoutSeconds -lt 1) { throw 'timeouts and limit must be positive' }
$queryLines = New-Object 'System.Collections.Generic.List[string]'
foreach ($line in [IO.File]::ReadAllLines($Queries, [Text.Encoding]::UTF8)) {
    $trimmed = $line.Trim()
    if ($trimmed -and -not $trimmed.StartsWith('#') -and -not $queryLines.Contains($trimmed)) { $queryLines.Add($trimmed) }
}
foreach ($extra in @('C:\Users\xyh\', 'D:\Wu\', 'C:\Windows\', 'Program Files', 'System32', 'AppData', 'Documents', '中文', '采购', 'txt', '.exe', 'docx')) {
    if (-not $queryLines.Contains($extra)) { $queryLines.Add($extra) }
}
if ($queryLines.Count -lt 20) { throw "query corpus has $($queryLines.Count) queries, requires at least 20" }

New-Item -ItemType Directory -Path $Work -Force | Out-Null
$homePath = Join-Path $Work 'home'
$outPath = Join-Path $Work 'logs'
New-Item -ItemType Directory -Path $outPath -Force | Out-Null
$combinedQueries = Join-Path $Work 'queries.txt'
[IO.File]::WriteAllLines($combinedQueries, $queryLines.ToArray(), (New-Object Text.UTF8Encoding($false)))
$env:Path = "$env:SystemRoot\System32;$env:SystemRoot;D:\Qt\6.10.3\msvc2022_64\bin;$env:Path"
$oldHome = $env:SAMPAN_HOME
$oldInstance = $env:SAMPAN_INSTANCE
$env:SAMPAN_HOME = $homePath
$env:SAMPAN_INSTANCE = 'entry-' + [guid]::NewGuid().ToString('N').Substring(0, 12)
$proc = $null
$ownedPids = @{}
$beforePids = @{}
Get-CimInstance Win32_Process -Filter "Name='Sampan.exe'" | ForEach-Object { $beforePids[$_.ProcessId] = $true }
$resultCode = 2

function ConvertTo-WindowsArgument([string]$Value) {
    if ($Value -notmatch '[\s\"]') { return $Value }
    $builder = New-Object System.Text.StringBuilder
    [void]$builder.Append('"')
    $slashes = 0
    foreach ($character in $Value.ToCharArray()) {
        if ($character -eq '\') { ++$slashes; continue }
        if ($character -eq '"') {
            [void]$builder.Append('\' * (2 * $slashes + 1))
            [void]$builder.Append('"')
            $slashes = 0
            continue
        }
        if ($slashes) { [void]$builder.Append('\' * $slashes); $slashes = 0 }
        [void]$builder.Append($character)
    }
    if ($slashes) { [void]$builder.Append('\' * (2 * $slashes)) }
    [void]$builder.Append('"')
    return $builder.ToString()
}

function Invoke-CapturedProcess([string]$FilePath, [string[]]$ArgumentList, [string]$Name, [int]$TimeoutSeconds) {
    $stdout = Join-Path $outPath ($Name + '.stdout.log')
    $stderr = Join-Path $outPath ($Name + '.stderr.log')
    $quotedArguments = foreach ($argument in $ArgumentList) { ConvertTo-WindowsArgument $argument }
    $started = Start-Process -FilePath $FilePath -ArgumentList ($quotedArguments -join ' ') -PassThru -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    if (-not $started.WaitForExit($TimeoutSeconds * 1000)) {
        try { $started.Kill() } catch {}
        return [pscustomobject]@{ TimedOut = $true; ExitCode = -1; Stdout = ''; Stderr = '' }
    }
    $started.WaitForExit()
    [pscustomobject]@{ TimedOut = $false; ExitCode = $started.ExitCode; Stdout = [IO.File]::ReadAllText($stdout); Stderr = [IO.File]::ReadAllText($stderr) }
}

try {
    # This destination is unique to this invocation. Keep the copied snapshot
    # beside the log so the resident and offline runs share identical bytes.
    New-Item -ItemType Directory -Path (Join-Path $homePath 'index') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $Snapshot 'index.bin') -Destination (Join-Path $homePath 'index\index.bin')
    foreach ($name in @('scope.json', 'content')) {
        $source = Join-Path $Snapshot $name
        if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination (Join-Path $homePath ('index\' + $name)) -Recurse -Force }
    }
    $offlineFile = Join-Path $outPath 'offline-results.txt'
    $offlineRun = Invoke-CapturedProcess $wsab @($Snapshot, $combinedQueries, $offlineFile, [string]$Limit, '1') 'offline' 180
    if ($offlineRun.TimedOut) { throw 'wsab timed out after 180 seconds' }
    if ($offlineRun.ExitCode -ne 0) { throw "wsab exited $($offlineRun.ExitCode): $($offlineRun.Stderr)" }
    if (-not (Test-Path -LiteralPath $offlineFile)) { throw 'wsab did not create its results file' }
    [IO.File]::WriteAllText((Join-Path $outPath 'offline-run.log'), $offlineRun.Stdout + $offlineRun.Stderr, (New-Object Text.UTF8Encoding($false)))

    $offline = @{}
    $current = $null
    foreach ($line in [IO.File]::ReadAllLines($offlineFile, [Text.Encoding]::UTF8)) {
        if ($line.StartsWith('== ')) { $current = $line.Substring(3); continue }
        if ($current -and $line -match '^total (\d+)$') { $offline[$current] = [long]$Matches[1] }
    }
    foreach ($q in $queryLines) { if (-not $offline.ContainsKey($q)) { throw "offline result missing query [$q]" } }

    $proc = Start-Process -FilePath $Exe -ArgumentList @('--hide') -PassThru -WindowStyle Hidden
    $ownedPids[$proc.Id] = $true
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $status = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($proc.HasExited) { throw "resident exited early with code $($proc.ExitCode)" }
        $remaining = [Math]::Max(1, [int][Math]::Ceiling(($deadline - [DateTime]::UtcNow).TotalSeconds))
        $pollTimeout = [Math]::Min($CommandTimeoutSeconds, $remaining)
        $sample = Invoke-CapturedProcess $Exe @('--status', '--fg') ('status-' + [guid]::NewGuid().ToString('N')) $pollTimeout
        if (-not $sample.TimedOut -and $sample.ExitCode -eq 0 -and $sample.Stdout -match '"ready"\s*:\s*true') { $status = $sample.Stdout; break }
        Start-Sleep -Milliseconds 500
    }
    if (-not $status) { throw "resident did not become ready within $WaitSeconds seconds" }
    $residentEntries = if ($status -match '"entries"\s*:\s*(\d+)') { [long]$Matches[1] } else { $null }
    if ($null -eq $residentEntries) { throw 'resident status omitted entries' }

    $rows = New-Object 'System.Collections.Generic.List[object]'
    $failed = 0
    $i = 0
    foreach ($q in $queryLines) {
        ++$i
        $name = 'cli-{0:D2}' -f $i
        $sample = Invoke-CapturedProcess $Exe @('--cli', $q, '--limit', [string]$Limit, '--fields', 'total,ms', '--fg') $name $CommandTimeoutSeconds
        $resident = $null
        $ms = $null
        if (-not $sample.TimedOut -and $sample.ExitCode -eq 0 -and $sample.Stdout -match '"total"\s*:\s*(\d+)') { $resident = [long]$Matches[1] }
        if ($sample.Stdout -match '"ms"\s*:\s*([0-9.]+)') { $ms = [double]$Matches[1] }
        $off = [long]$offline[$q]
        $same = ($null -ne $resident) -and ($resident -eq $off)
        if (-not $same) { ++$failed }
        $rows.Add([pscustomobject]@{ Query=$q; Offline=$off; Resident=$(if($null -eq $resident){'NOT RUN'}else{$resident}); Diff=$(if($null -eq $resident){'NOT RUN'}else{$resident-$off}); Ms=$(if($null -eq $ms){'NOT RUN'}else{[Math]::Round($ms,1)}); Verdict=$(if($same){'PASS'}elseif($sample.TimedOut){'TIMEOUT'}else{'FAIL'}); Detail=$(if($sample.TimedOut){'timed out'}elseif($sample.ExitCode -ne 0){'exit '+$sample.ExitCode}else{'completed'}) })
    }
    $table = $rows | Format-Table -AutoSize | Out-String -Width 260
    $report = @('Snapshot '+$Snapshot, 'Work '+$Work, 'Resident PID '+$proc.Id, 'Resident entries '+$residentEntries, 'Queries '+$rows.Count, $table)
    $reportPath = Join-Path $outPath 'entry-consistency-summary.log'
    [IO.File]::WriteAllText($reportPath, ($report -join [Environment]::NewLine), (New-Object Text.UTF8Encoding($false)))
    Write-Host $table
    Write-Host "resident entries=$residentEntries; exact-match failures=$failed/$($rows.Count); logs=$outPath"
    if ($failed -eq 0) { Write-Host 'ENTRY CONSISTENT: every total equal'; $resultCode = 0 } else { Write-Host "ENTRY MISMATCH: $failed of $($rows.Count) totals differ or timed out"; $resultCode = 1 }
} catch {
    $message = 'ERROR ' + $_.Exception.Message
    Write-Error $message
    try { [IO.File]::WriteAllText((Join-Path $outPath 'entry-consistency-error.log'), $message + [Environment]::NewLine + $_.ScriptStackTrace, (New-Object Text.UTF8Encoding($false))) } catch {}
    $resultCode = 2
} finally {
    if ($null -ne $proc -and -not $proc.HasExited) {
        $quit = Invoke-CapturedProcess $Exe @('--quit', '--fg') 'quit' $CommandTimeoutSeconds
        if (-not $proc.WaitForExit($CommandTimeoutSeconds * 1000)) {
            try { $proc.Kill() } catch {}
            try { [IO.File]::AppendAllText((Join-Path $outPath 'cleanup.log'), "forced stop pid=$($proc.Id) after quit timeout" + [Environment]::NewLine) } catch {}
        }
    }
    # Only terminate Sampan processes created by this invocation, never a
    # deployment instance or any pre-existing user process.
    foreach ($pidValue in $ownedPids.Keys) {
        $left = Get-Process -Id $pidValue -ErrorAction SilentlyContinue
        if ($left) { Stop-Process -Id $pidValue -Force -ErrorAction SilentlyContinue }
    }
    Get-CimInstance Win32_Process -Filter "Name='Sampan.exe'" | Where-Object {
        $_.ProcessId -ne 20608 -and -not $beforePids.ContainsKey($_.ProcessId) -and $_.ExecutablePath -eq $Exe
    } | ForEach-Object {
        try { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue } catch {}
        try { [IO.File]::AppendAllText((Join-Path $outPath 'cleanup.log'), "stopped probe child pid=$($_.ProcessId)" + [Environment]::NewLine) } catch {}
    }
    $env:SAMPAN_HOME = $oldHome
    $env:SAMPAN_INSTANCE = $oldInstance
    if (Test-Path -LiteralPath $homePath) {
        Remove-Item -LiteralPath $homePath -Recurse -Force
    }
    if (-not $Keep -and (Test-Path -LiteralPath $Work)) {
        # Logs live in the requested acceptance tree, which is retained.
        $archive = Join-Path 'D:\Wu\accept\B' ('entry-logs-' + [IO.Path]::GetFileName($Work))
        if (Test-Path -LiteralPath $archive) { throw "refusing to overwrite existing log archive $archive" }
        if (Test-Path -LiteralPath $outPath) { Move-Item -LiteralPath $outPath -Destination $archive }
        Remove-Item -LiteralPath $Work -Recurse -Force
    }
}
exit $resultCode
