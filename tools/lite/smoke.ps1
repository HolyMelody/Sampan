# One-shot smoke capture of the merged build: empty state, results with icons,
# help page. Three summons, each visible for roughly a second, then the process
# is killed. Nothing is left on screen.
$ErrorActionPreference = 'Stop'
$exe = 'D:\Wu\WinShunLite-phase4\build\lite\WinShunLite.exe'
$shots = 'D:\Book\_tmp\WinShunLite-shots'
$env:WINSHUNLITE_INSTANCE = 'dev'
$env:WINSHUNLITE_HOME = 'D:\Book\_tmp\WinShunLite-devhome'
$env:PATH = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:PATH

Get-Process WinShunLite -ErrorAction SilentlyContinue | Where-Object { $_.Path -like 'D:\Wu\WinShunLite*' } | ForEach-Object {
    $_.Kill(); $_.WaitForExit(2000) | Out-Null
}
Start-Sleep -Milliseconds 400

$p = Start-Process -FilePath $exe -ArgumentList '--show' -PassThru
Start-Sleep -Seconds 5
"pid = $($p.Id)"

& "$shots\shot.ps1" -Out "$shots\p44-empty.png" -ProcessId $p.Id -Margin 40
Start-Sleep -Milliseconds 600
& "$shots\shot.ps1" -Out "$shots\p44-rows.png" -ProcessId $p.Id -Margin 40 -Query 'win'
Start-Sleep -Milliseconds 600
& "$shots\shot.ps1" -Out "$shots\p44-help.png" -ProcessId $p.Id -Margin 40 -Query '{BACKSPACE}{BACKSPACE}{BACKSPACE}?'
Start-Sleep -Milliseconds 600

if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(3000) | Out-Null }
"process gone = $($p.HasExited)"
Get-ChildItem "$shots\p44-*.png" | ForEach-Object { "$($_.Name)  $($_.Length)" }
