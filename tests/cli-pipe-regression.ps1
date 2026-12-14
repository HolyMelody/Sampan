param(
    [string]$Executable = (Join-Path $PSScriptRoot '..\build\release\Sampan.exe'),
    [string]$LogDirectory = 'D:\Wu\accept\D'
)
$ErrorActionPreference = 'Stop'
$Executable = [IO.Path]::GetFullPath($Executable)
$env:Path = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:Path
$null = New-Item -ItemType Directory -Force -Path $LogDirectory
$stamp = (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N').Substring(0,8)
$log = Join-Path $LogDirectory ('D-cli-pipe-' + $stamp + '.log')
$source = @'
using System;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

public sealed class CliPipeResult
{
    public string Scenario;
    public string Instance;
    public string Request;
    public string ServerError;
    public string Stdout;
    public string Stderr;
    public int ExitCode;
    public long DurationMs;
    public bool Killed;
    public bool Passed;
}

public static class CliPipeRegression
{
    public static CliPipeResult Run(string executable, string scenario)
    {
        var result = new CliPipeResult();
        result.Scenario = scenario;
        result.Instance = "pipecheck-" + Guid.NewGuid().ToString("N").Substring(0, 16);
        var server = new NamedPipeServerStream("Sampan." + result.Instance,
            PipeDirection.InOut, 1, PipeTransmissionMode.Byte, PipeOptions.Asynchronous);
        NamedPipeClientStream occupyingClient = null;
        if (scenario == "busy-timeout") {
            Task accepting = server.WaitForConnectionAsync();
            occupyingClient = new NamedPipeClientStream(".", "Sampan." + result.Instance, PipeDirection.InOut);
            occupyingClient.Connect(1000);
            accepting.GetAwaiter().GetResult();
        }
        Task serving = Task.Run(() => {
            try {
                if (scenario == "busy-timeout") {
                    Thread.Sleep(4300);
                    return;
                }
                server.WaitForConnection();
                var request = new MemoryStream();
                int next;
                while ((next = server.ReadByte()) >= 0) {
                    request.WriteByte((byte)next);
                    if (next == 10) break;
                }
                result.Request = Encoding.UTF8.GetString(request.ToArray());
                byte[] reply = Encoding.UTF8.GetBytes("{\"ok\":true,\"probe\":\"" + scenario + "\"}\n");
                if (scenario == "complete-held-open") {
                    server.Write(reply, 0, reply.Length);
                    server.Flush();
                    Thread.Sleep(1600);
                } else if (scenario == "fragmented") {
                    for (int at = 0; at < reply.Length; at += 3) {
                        server.Write(reply, at, Math.Min(3, reply.Length - at));
                        server.Flush();
                        Thread.Sleep(25);
                    }
                    Thread.Sleep(500);
                } else if (scenario == "timeout") {
                    Thread.Sleep(4300);
                } else if (scenario == "partial-timeout") {
                    server.Write(reply, 0, 7);
                    server.Flush();
                    Thread.Sleep(4300);
                } else if (scenario == "disconnect") {
                    server.Disconnect();
                } else {
                    throw new ArgumentException(scenario);
                }
            } catch (Exception e) {
                result.ServerError = e.ToString();
            }
        });
        var start = new ProcessStartInfo(executable, "--status --fg");
        start.UseShellExecute = false;
        start.CreateNoWindow = true;
        start.RedirectStandardOutput = true;
        start.RedirectStandardError = true;
        start.EnvironmentVariables["SAMPAN_INSTANCE"] = result.Instance;
        start.EnvironmentVariables["SAMPAN_HOME"] = Path.Combine(Path.GetTempPath(), result.Instance);
        var clock = Stopwatch.StartNew();
        using (var client = Process.Start(start)) {
            Task<string> stdout = client.StandardOutput.ReadToEndAsync();
            Task<string> stderr = client.StandardError.ReadToEndAsync();
            if (!client.WaitForExit(8000)) {
                result.Killed = true;
                client.Kill();
                client.WaitForExit();
            }
            result.DurationMs = clock.ElapsedMilliseconds;
            result.ExitCode = client.ExitCode;
            result.Stdout = stdout.GetAwaiter().GetResult();
            result.Stderr = stderr.GetAwaiter().GetResult();
        }
        if (!serving.Wait(5500)) {
            result.ServerError = "Server did not finish within its test bound";
            server.Dispose();
            serving.Wait(1000);
        }
        if (occupyingClient != null) occupyingClient.Dispose();
        server.Dispose();
        bool successReply = scenario == "complete-held-open" || scenario == "fragmented";
        result.Passed = !result.Killed && String.IsNullOrEmpty(result.ServerError)
            && (scenario == "busy-timeout" ? result.Request == null : result.Request == "{\"status\":true}\n")
            && (successReply
                ? result.ExitCode == 0 && result.Stdout.Trim() == "{\"ok\":true,\"probe\":\"" + scenario + "\"}"
                : result.ExitCode == 3 && result.Stdout.Contains("\"running\":false"));
        if (scenario == "complete-held-open") result.Passed &= result.DurationMs < 1500;
        if (scenario.EndsWith("timeout")) result.Passed &= result.DurationMs >= 2800 && result.DurationMs < 4500;
        return result;
    }
}
'@
Add-Type -TypeDefinition $source -Language CSharp
$lines = New-Object 'System.Collections.Generic.List[string]'
$lines.Add('UTC ' + [DateTime]::UtcNow.ToString('o'))
$lines.Add('COMMAND ' + $Executable + ' --status --fg')
$lines.Add('EXE_SHA256 ' + (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash)
$lines.Add('SCRIPT_SHA256 ' + (Get-FileHash -LiteralPath $PSCommandPath -Algorithm SHA256).Hash)
$lines.Add('ASAN NOT RUN - executable was not built with AddressSanitizer')
$passed = $true
foreach ($scenario in @('complete-held-open', 'fragmented', 'disconnect', 'timeout', 'partial-timeout', 'busy-timeout')) {
    $result = [CliPipeRegression]::Run($Executable, $scenario)
    $lines.Add(($result | ConvertTo-Json -Depth 4))
    $passed = $passed -and $result.Passed
    [IO.File]::WriteAllLines($log, $lines, (New-Object Text.UTF8Encoding($false)))
    Write-Output ($scenario + ' exit=' + $result.ExitCode + ' ms=' + $result.DurationMs + ' passed=' + $result.Passed)
}
$lines.Add('OVERALL ' + $(if ($passed) { 'PASS' } else { 'FAIL' }))
[IO.File]::WriteAllLines($log, $lines, (New-Object Text.UTF8Encoding($false)))
Write-Output ('LOG ' + $log)
if (-not $passed) { exit 1 }
