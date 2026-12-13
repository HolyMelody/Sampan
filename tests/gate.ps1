# The search gate, on one fixed snapshot.
#
#   .\tests\gate.ps1                 # check the search against the golden
#   .\tests\gate.ps1 -Update         # re-record the golden (only when results are meant to change)
#   .\tests\gate.ps1 -Runs 5 -Limit 200
#
# Why a fixed snapshot: `total` is a count over the index, and the index grows
# while the box is used. Run against the live index and every second run fails
# on paths that were added in between (measured: 48 lines). So the gate runs
# `wsab` on a copy of `index.bin` + `scope.json` that is never written to, and
# `wsab` loads it with `Options::snapshotOnly` so nothing walks the disks and
# adds what was created since the copy (see 4.5 of docs/专题/本地文件搜索.md).
#
# The snapshot lives outside the repo (105 MB): D:\Wu\frozen-index by default.
# Make one from a dev index with the program stopped:
#   robocopy D:\Wu\Sampan-dev-data\index D:\Wu\frozen-index /E
param(
    [string]$Index = 'D:\Wu\frozen-index',
    [string]$Golden = (Join-Path $PSScriptRoot 'gate-golden.txt'),
    [string]$Queries = (Join-Path $PSScriptRoot 'gate-queries.txt'),
    [int]$Limit = 200,
    [int]$Runs = 3,
    [switch]$Update
)

$ErrorActionPreference = 'Stop'

$wsab = Join-Path $PSScriptRoot '..\build\release\wsab.exe'
if (-not (Test-Path -LiteralPath $wsab)) {
    throw "no wsab.exe at $wsab — build it first: cmake --build build\release --target wsab"
}
if (-not (Test-Path -LiteralPath (Join-Path $Index 'index.bin'))) {
    throw "no index.bin in $Index — the gate needs a frozen snapshot (see the comment at the top of this file)"
}
# Qt's DLLs, so wsab starts from a plain shell.
$env:PATH = "C:\Windows\System32;C:\Windows;D:\Qt\6.10.3\msvc2022_64\bin;$env:PATH"

$out = Join-Path ([System.IO.Path]::GetTempPath()) 'sampan-gate.txt'
$arguments = @($Index, $Queries, $out, $Limit, $Runs)
if (-not $Update) {
    $arguments += @('--check', $Golden, '--strict-total')
}

& $wsab @arguments
$code = $LASTEXITCODE

if ($Update) {
    if ($code -ne 0) { throw "wsab failed ($code): the golden was not written" }
    Copy-Item -LiteralPath $out -Destination $Golden -Force
    Write-Host "golden written: $Golden (limit $Limit, $Runs runs, snapshot $Index)"
    exit 0
}

# The times are not part of the pass: they move with the machine. Printed so a
# slow run is seen even when the paths match.
Select-String -Path $out -Pattern '^== |^#ms ' | ForEach-Object {
    if ($_.Line -like '== *') { Write-Host $_.Line } else { Write-Host "   $($_.Line)" }
}
if ($code -eq 0) { Write-Host "GATE PASSED" } else { Write-Host "GATE FAILED ($code)" }
exit $code
