function Invoke-LitePipeRequest {
    param(
        [Parameter(Mandatory = $true)][string]$PipeName,
        [Parameter(Mandatory = $true)][hashtable]$Request,
        [int]$TimeoutMilliseconds = 10000
    )

    $pipe = [System.IO.Pipes.NamedPipeClientStream]::new('.', $PipeName, [System.IO.Pipes.PipeDirection]::InOut, [System.IO.Pipes.PipeOptions]::Asynchronous)
    $reader = $null
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $pipe.Connect($TimeoutMilliseconds)
        $encoding = [System.Text.UTF8Encoding]::new($false)
        $payload = $encoding.GetBytes(($Request | ConvertTo-Json -Compress -Depth 10) + [char]10)
        $write = $pipe.WriteAsync($payload, 0, $payload.Length)
        $remaining = [math]::Max(1, $TimeoutMilliseconds - [int]$clock.ElapsedMilliseconds)
        if (-not $write.Wait($remaining)) { throw [System.TimeoutException]::new('Named pipe write timed out') }
        # .NET Framework exposes VoidTaskResult to PowerShell's output stream.
        # Only the JSON reply may leave this function.
        $null = $write.GetAwaiter().GetResult()
        $reader = [System.IO.StreamReader]::new($pipe, $encoding, $false, 4096, $true)
        $read = $reader.ReadLineAsync()
        $remaining = [math]::Max(1, $TimeoutMilliseconds - [int]$clock.ElapsedMilliseconds)
        if (-not $read.Wait($remaining)) { throw [System.TimeoutException]::new('Named pipe response timed out') }
        $line = $read.GetAwaiter().GetResult()
        if ([string]::IsNullOrWhiteSpace($line)) { throw [System.IO.IOException]::new('Named pipe returned an empty response') }
        return $line
    } finally {
        if ($null -ne $reader) { $reader.Dispose() }
        $pipe.Dispose()
    }
}
