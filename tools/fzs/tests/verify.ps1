# verify.ps1 —— fzs 自检脚本
#
# 做三件事：
#   1. 拉起 `fzs.exe selftest`（它会自己把 12 个子命令各跑一遍并校验 JSON 结构）；
#   2. 打印每个子命令的耗时与结论，最后打印 PASS / FAIL；
#   3. 退出码与结论一致（PASS = 0，FAIL = 1，能被 CI 直接当门禁）。
#
# 用法：
#   pwsh -File tools\fzs\tests\verify.ps1
#   pwsh -File tools\fzs\tests\verify.ps1 -ExePath D:\path\to\fzs.exe

param(
    [string]$ExePath = (Join-Path $PSScriptRoot '..\build\fzs.exe'),
    [int]$TimeoutSec = 120
)

$ErrorActionPreference = 'Stop'

function Fail-Exit([string]$message) {
    Write-Host "FAIL  $message"
    exit 1
}

if (-not (Test-Path -LiteralPath $ExePath)) {
    Fail-Exit "找不到 fzs.exe：$ExePath（先跑 cmake --build tools\fzs\build）"
}

$ExePath = (Resolve-Path -LiteralPath $ExePath).Path
$size = (Get-Item -LiteralPath $ExePath).Length

Write-Host ("fzs       : {0}" -f $ExePath)
Write-Host ("体积      : {0} 字节（{1:N2} MiB）" -f $size, ($size / 1MB))
Write-Host ""

# 原生进程的 stdout 按 UTF-8 解码：JSON 里中文是原样输出的，用默认编码读会变成乱码
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $ExePath
$psi.Arguments = 'selftest'
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.StandardOutputEncoding = [System.Text.Encoding]::UTF8
$psi.StandardErrorEncoding = [System.Text.Encoding]::UTF8
$psi.CreateNoWindow = $true

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$proc = [System.Diagnostics.Process]::Start($psi)
if (-not $proc.WaitForExit($TimeoutSec * 1000)) {
    $proc.Kill()
    Fail-Exit "selftest 超过 $TimeoutSec 秒没有结束，已强制终止"
}
$stdout = $proc.StandardOutput.ReadToEnd()
$sw.Stop()

# stderr 只作为诊断信息打印：契约要求 stdout 里不能混日志
$stderr = $proc.StandardError.ReadToEnd().Trim()
if ($stderr) { Write-Host ("stderr    : {0}" -f $stderr) }

$lines = @($stdout -split "`r?`n" | Where-Object { $_.Trim() -ne '' })
if ($lines.Count -ne 1) {
    Fail-Exit ("selftest 应只输出 1 行 JSON，实际 {0} 行" -f $lines.Count)
}

$report = $null
try {
    $report = $lines[0] | ConvertFrom-Json
} catch {
    Fail-Exit ("selftest 输出不是合法 JSON：{0}" -f $_.Exception.Message)
}

if ($null -eq $report -or $null -eq $report.PSObject.Properties['passed']) {
    Fail-Exit "selftest 输出缺少 passed 字段"
}

Write-Host ("子命令       耗时(ms)   结论")
Write-Host ("-----------------------------------")
$failed = 0
foreach ($item in $report.results) {
    $verdict = if ($item.ok) { 'ok' } else { 'FAIL' }
    if (-not $item.ok) { $failed++ }
    Write-Host ("{0,-12} {1,8}   {2}" -f $item.cmd, $item.ms, $verdict)
}

Write-Host ("-----------------------------------")
Write-Host ("通过 {0} / 失败 {1}，selftest 自报耗时 {2} ms，墙钟 {3:N0} ms" -f `
    $report.passed, $report.failed, $report.ms, $sw.Elapsed.TotalMilliseconds)
Write-Host ("")

if ($report.ok -eq $true -and [int]$report.failed -eq 0 -and $failed -eq 0) {
    Write-Host "PASS"
    exit 0
}

Write-Host "FAIL"
exit 1
