param(
    [switch]$Build,
    [switch]$Core,
    [switch]$Paging,
    [switch]$Gui
)

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
Set-Location -LiteralPath $repo
$output = Join-Path $repo 'build/paging-gui'
$results = [Collections.Generic.List[object]]::new()
$env:PATH = 'D:/Qt/6.10.3/msvc2022_64/bin;' + $env:PATH

function Invoke-FocusedCase([string]$Target, [string]$Case) {
    $exe = Join-Path $output ($Target + '.exe')
    if (-not (Test-Path -LiteralPath $exe)) { throw ('Missing built target: ' + $exe) }
    $label = if ($Case) { $Target + '-' + $Case } else { $Target }
    $log = Join-Path $output ('han-final-' + $label + '.txt')
    Write-Output ('Running ' + $label)
    if ($Case) { & $exe $Case -o ($log + ',txt') }
    else { & $exe -o ($log + ',txt') }
    $code = $LASTEXITCODE
    $results.Add([pscustomobject]@{ target=$Target; case=$Case; exit=$code; log=$log })
    Get-Content -LiteralPath $log -Tail 4
}

if ($Build) {
    Write-Output 'Entering MSVC development environment'
    . (Join-Path $repo 'scripts/devshell.ps1')
    Write-Output 'Building focused targets with one job'
    & cmake --build $output --target WinShunLite tst_core tst_searchpresentation tst_namepaging tst_litepaging --parallel 1 2>&1 |
        Tee-Object -FilePath (Join-Path $output 'han-coordinated-build.log')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if ($Core) {
    foreach ($case in @('simplifiedTraditionalBookNames','pinyinSearch','exactName','matcherRanking','matcherTermsInFolders')) {
        Invoke-FocusedCase 'tst_core' $case
    }
}
if ($Paging) {
    Invoke-FocusedCase 'tst_searchpresentation' ''
    Invoke-FocusedCase 'tst_namepaging' ''
}
if ($Gui) {
    Invoke-FocusedCase 'tst_litepaging' 'simplifiedAndTraditionalBookNamesReachRealWindow'
}
$report = [pscustomobject]@{ generatedUtc=[DateTime]::UtcNow.ToString('o'); results=@($results.ToArray()) }
if ($results.Count -gt 0) {
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output 'han-focused-results.json') -Encoding utf8NoBOM
}
if (@($results | Where-Object exit -NE 0).Count -gt 0) { exit 1 }
exit 0
