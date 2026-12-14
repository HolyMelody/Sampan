# B2/B3 offline audits and C probes against an explicitly identified resident.
# Prepare modes freeze all inputs before execution. No mode starts or stops Sampan.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('PrepareB2', 'PrepareB3', 'PrepareC', 'B2', 'B3', 'C')][string]$Mode,
    [Parameter(Mandatory = $true)][string]$Manifest,
    [string]$Snapshot = 'D:\Wu\v1\index', [string]$Wsab = '', [string]$CandidateFile = '',
    [string[]]$Subtrees = @('D:\Wu\OmniSweep', 'D:\Wu\skills-backup', 'E:\考研', 'C:\Windows\System32', 'D:\Melody'),
    [string]$PipeName = '', [int]$ExpectedPid = 0, [string]$ProbeRoot = '',
    [int]$OfflineTimeoutSeconds = 1800
)
$ErrorActionPreference = 'Stop'
$encoding = [Text.UTF8Encoding]::new($false)
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Wsab) { $Wsab = Join-Path $repo 'build\release\wsab.exe' }
$itemName = $Mode -replace '^Prepare', ''
$area = if ($itemName -eq 'C') { 'C' } else { 'B' }
$acceptRoot = Join-Path 'D:\Wu\accept' $area
$runName = $area + '-' + $Mode + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$runRoot = Join-Path $acceptRoot $runName
$logPath = Join-Path $acceptRoot ($runName + '.log')
[void][IO.Directory]::CreateDirectory($acceptRoot)
if (Test-Path -LiteralPath $runRoot) { throw 'Run path already exists' }
[void][IO.Directory]::CreateDirectory($runRoot)
$exitCode = 2
$script:probeDirectory = $null
$script:probeCreated = $false
$script:ownedFiles = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$script:pipe = $null
$script:requestSequence = 0
$script:manifestHash = $null

function Write-RunLog([string]$Message) {
    $line = [DateTime]::UtcNow.ToString('o') + ' ' + $Message
    [IO.File]::AppendAllText($logPath, $line + [Environment]::NewLine, $encoding)
    Write-Host $line
}
function Get-Sha256([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
function Get-AbsolutePath([string]$Path) { return [IO.Path]::GetFullPath($Path).TrimEnd([char[]]@('\', '/')) }
function Write-NewJson([string]$Path, $Value) {
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
    try {
        $bytes = $encoding.GetBytes(($Value | ConvertTo-Json -Depth 30) + [Environment]::NewLine)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
}
function Add-JsonLine([string]$Path, $Value) {
    [IO.File]::AppendAllText($Path, ($Value | ConvertTo-Json -Compress -Depth 20) + [Environment]::NewLine, $encoding)
}
function ConvertTo-NativeArgument([string]$Value) {
    if ($Value.Length -gt 0 -and $Value -notmatch '[\s"]') { return $Value }
    $builder = [Text.StringBuilder]::new()
    [void]$builder.Append('"')
    $slashes = 0
    foreach ($character in $Value.ToCharArray()) {
        if ($character -eq '\') { $slashes++; continue }
        if ($character -eq '"') {
            [void]$builder.Append(('\' * (2 * $slashes + 1)))
            [void]$builder.Append('"')
            $slashes = 0
            continue
        }
        if ($slashes) { [void]$builder.Append(('\' * $slashes)); $slashes = 0 }
        [void]$builder.Append($character)
    }
    if ($slashes) { [void]$builder.Append(('\' * (2 * $slashes))) }
    [void]$builder.Append('"')
    return $builder.ToString()
}
function Invoke-OfflineQueries([string]$IndexDirectory, [string[]]$Queries, [int]$Limit, [string]$Tag) {
    if ($Limit -lt 1) { throw 'Offline limit must be positive' }
    $queryFile = Join-Path $runRoot ($Tag + '-queries.txt')
    $resultFile = Join-Path $runRoot ($Tag + '-results.txt')
    $stdoutFile = Join-Path $runRoot ($Tag + '-stdout.log')
    $stderrFile = Join-Path $runRoot ($Tag + '-stderr.log')
    [IO.File]::WriteAllLines($queryFile, $Queries, $encoding)
    $arguments = @($IndexDirectory, $queryFile, $resultFile, [string]$Limit, '1')
    $argumentText = ($arguments | ForEach-Object { ConvertTo-NativeArgument $_ }) -join ' '
    Write-RunLog ('COMMAND ' + $Wsab + ' ' + $argumentText)
    $started = [DateTime]::UtcNow.ToString('o')
    $process = Start-Process -FilePath $Wsab -ArgumentList $argumentText -PassThru -WindowStyle Hidden -RedirectStandardOutput $stdoutFile -RedirectStandardError $stderrFile
    $timedOut = -not $process.WaitForExit($OfflineTimeoutSeconds * 1000)
    if ($timedOut) { try { $process.Kill(); $process.WaitForExit() } catch {} }
    $nativeExitCode = if ($timedOut) { -1 } else { $process.ExitCode }
    Write-NewJson (Join-Path $runRoot ($Tag + '-invocation.json')) @{
        File = $Wsab; Arguments = $arguments; StartUtc = $started
        EndUtc = [DateTime]::UtcNow.ToString('o'); ExitCode = $nativeExitCode
        TimedOut = $timedOut; Pid = $process.Id; Stdout = $stdoutFile; Stderr = $stderrFile
    }
    Write-RunLog ('EXIT wsab code=' + $nativeExitCode + ' timeout=' + $timedOut)
    if ($timedOut -or $nativeExitCode -ne 0) { throw 'Offline process failed or timed out' }
    if (-not (Test-Path -LiteralPath $resultFile)) { throw 'Offline result file missing' }
    return $resultFile
}
function Read-OfflineAnswers([string]$Path, [bool]$KeepPaths) {
    $answers = [Collections.Generic.List[object]]::new()
    $current = $null
    foreach ($line in [IO.File]::ReadLines($Path, $encoding)) {
        if ($line.StartsWith('== ')) {
            $current = [pscustomobject]@{ Query = $line.Substring(3); Total = [long]-1; Returned = [long]0; Failed = $false; Paths = [Collections.Generic.List[string]]::new() }
            $answers.Add($current)
        } elseif ($null -eq $current) {
            if ($line) { throw 'Unexpected offline result preamble' }
        } elseif ($line -match '^total (\d+)$') { $current.Total = [long]$Matches[1] }
        elseif ($line -eq '#failed') { $current.Failed = $true }
        elseif ($line -and -not $line.StartsWith('#')) {
            $current.Returned++
            if ($KeepPaths) { $current.Paths.Add($line) }
        }
    }
    return $answers.ToArray()
}
function Get-SnapshotIdentity([string]$Directory) {
    $directoryPath = Get-AbsolutePath $Directory
    $indexPath = Join-Path $directoryPath 'index.bin'
    $scopePath = Join-Path $directoryPath 'scope.json'
    return [pscustomobject]@{
        Directory = $directoryPath; IndexSha256 = Get-Sha256 $indexPath
        IndexBytes = (Get-Item -LiteralPath $indexPath).Length
        ScopeSha256 = $(if (Test-Path -LiteralPath $scopePath) { Get-Sha256 $scopePath } else { $null })
        WsabSha256 = Get-Sha256 $Wsab
    }
}
function Assert-SnapshotIdentity($Identity) {
    if ((Get-Sha256 (Join-Path $Identity.Directory 'index.bin')) -cne $Identity.IndexSha256) { throw 'Snapshot changed since manifest freeze' }
    if ((Get-Sha256 $Wsab) -cne $Identity.WsabSha256) { throw 'wsab changed since manifest freeze' }
    $scopePath = Join-Path $Identity.Directory 'scope.json'
    if ($Identity.ScopeSha256) {
        if ((Get-Sha256 $scopePath) -cne $Identity.ScopeSha256) { throw 'Scope changed since manifest freeze' }
    } elseif (Test-Path -LiteralPath $scopePath) { throw 'Scope appeared after freeze' }
}
function New-Manifest([string]$Item) {
    return [pscustomobject]@{
        Schema = 1; Item = $Item; FrozenUtc = [DateTime]::UtcNow.ToString('o')
        ScriptSha256 = Get-Sha256 $PSCommandPath
        AcceptanceSha256 = Get-Sha256 (Join-Path $PSScriptRoot 'acceptance.md')
        PreparationEvidence = $runRoot
    }
}
function Write-FrozenManifest($Document) {
    $path = Get-AbsolutePath $Manifest
    if (-not $path.StartsWith($acceptRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "Manifest must be under $acceptRoot" }
    if (Test-Path -LiteralPath ($path + '.sha256')) { throw 'Manifest checksum already exists' }
    Write-NewJson $path $Document
    $digest = Get-Sha256 $path
    [IO.File]::WriteAllText($path + '.sha256', $digest + [Environment]::NewLine, $encoding)
    (Get-Item -LiteralPath $path).IsReadOnly = $true
    (Get-Item -LiteralPath ($path + '.sha256')).IsReadOnly = $true
    Write-RunLog ('FROZEN manifest=' + $path + ' sha256=' + $digest)
}
function Read-FrozenManifest {
    $script:manifestHash = Get-Sha256 $Manifest
    $expected = [IO.File]::ReadAllText($Manifest + '.sha256', $encoding).Trim()
    if ($script:manifestHash -cne $expected) { throw 'Manifest SHA256 mismatch' }
    $document = [IO.File]::ReadAllText($Manifest, $encoding) | ConvertFrom-Json
    if ($document.Schema -ne 1 -or $document.Item -cne $Mode) { throw 'Manifest schema or item mismatch' }
    if ((Get-Sha256 $PSCommandPath) -cne $document.ScriptSha256) { throw 'Script changed since manifest freeze' }
    if ((Get-Sha256 (Join-Path $PSScriptRoot 'acceptance.md')) -cne $document.AcceptanceSha256) { throw 'Acceptance thresholds changed since freeze' }
    Copy-Item -LiteralPath $Manifest -Destination (Join-Path $runRoot 'manifest.json')
    Write-RunLog ('MANIFEST sha256=' + $script:manifestHash)
    return $document
}
function Get-CompleteLimit([long]$Total) {
    if ($Total -lt 0 -or $Total -ge [int]::MaxValue) { throw 'Total is outside wsab int limit range' }
    return [int]($Total + 1)
}
function Assert-CompleteAnswer($Answer, [string]$Query, [long]$ExpectedTotal) {
    if ($Answer.Query -cne $Query -or $Answer.Failed -or $Answer.Total -lt 0) { throw 'Offline answer missing or failed' }
    if ($Answer.Total -ne $ExpectedTotal -or $Answer.Returned -ne $Answer.Total) { throw 'Offline full answer is truncated or changed total' }
}

function Prepare-B2 {
    $identity = Get-SnapshotIdentity $Snapshot
    if ($CandidateFile) {
        $candidates = @([IO.File]::ReadAllLines($CandidateFile, $encoding) | Where-Object { $_.Trim() -and -not $_.Trim().StartsWith('#') })
    } else {
        $candidates = @('a','b','c','d','e','f','g','h','i','j','k','l','m','n','o','p','q','r','s','t','u','v','w','x','y','z',
            'ab','ac','ad','al','an','ar','as','at','be','ch','co','de','di','en','er','es','ex','fi','in','io','it','la','le','li','lo',
            'ma','me','mi','mo','na','ne','ng','nt','on','op','or','ou','pa','pe','pl','po','pr','re','ri','ro','se','sh','si','so',
            'st','ta','te','th','ti','to','tr','ts','un','us','ve','vi','wa','wi','xml','json','png','jpg','dll','exe','txt','ini','log','cpp','cache','index','config','test','lib')
    }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($query in $candidates) {
        if (-not $seen.Add($query)) { throw 'B2 candidate queries must be distinct' }
        if ($query -match '[\\/:\r\n]' -or $query.StartsWith('#')) { throw 'B2 candidates must be plain name queries without paths or switches' }
    }
    $file = Invoke-OfflineQueries $identity.Directory $candidates 1 'B2-candidate-counts'
    $counts = @(Read-OfflineAnswers $file $false)
    if ($counts.Count -ne $candidates.Count) { throw 'B2 candidate count pass is incomplete' }
    for ($i = 0; $i -lt $counts.Count; $i++) {
        if ($counts[$i].Failed -or $counts[$i].Total -lt 0 -or $counts[$i].Query -cne $candidates[$i]) { throw 'B2 candidate query failed or reordered' }
    }
    $selection = [Collections.Generic.List[object]]::new()
    $used = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($target in @(10000, 100000, 1000000)) {
        # Candidate order breaks exact ties and is itself frozen in the manifest.
        $available = @($counts | Where-Object { $_.Total -gt 0 -and -not $used.Contains($_.Query) } |
            Sort-Object @{ Expression = { [math]::Abs([math]::Log([double]$_.Total / $target)) } }, @{ Expression = { [array]::IndexOf($candidates, $_.Query) } })
        if ($available.Count -lt 5) { throw 'B2 requires at least 15 distinct positive candidate queries' }
        foreach ($row in $available[0..4]) {
            [void]$used.Add($row.Query)
            $selection.Add([pscustomobject]@{ Target = $target; Query = $row.Query; CountAtFreeze = $row.Total; RatioToTarget = [double]$row.Total / $target })
        }
    }
    $document = New-Manifest 'B2'
    $document | Add-Member -NotePropertyName Snapshot -NotePropertyValue $identity
    $document | Add-Member -NotePropertyName CandidateCounts -NotePropertyValue @($counts | Select-Object Query, Total)
    $document | Add-Member -NotePropertyName Queries -NotePropertyValue $selection.ToArray()
    $document | Add-Member -NotePropertyName SelectionRule -NotePropertyValue 'Targets 10000/100000/1000000 in order. Five unused positive queries minimizing abs(log(total/target)). Candidate order breaks ties. No post-run reselection.'
    $document | Add-Member -NotePropertyName ScaleRule -NotePropertyValue 'Approximately 10000/100000/1000000 as specified in acceptance.md. Ratios are reported. No extra numerical tolerance is invented. Scale adequacy requires review before execution.'
    Assert-SnapshotIdentity $identity
    Write-FrozenManifest $document
}

function Invoke-B2($Document) {
    Assert-SnapshotIdentity $Document.Snapshot
    if (@($Document.Queries).Count -ne 15) { throw 'B2 requires exactly 15 frozen queries' }
    foreach ($target in @(10000, 100000, 1000000)) {
        if (@($Document.Queries | Where-Object { $_.Target -eq $target }).Count -ne 5) { throw 'B2 requires five queries per scale' }
    }
    $summaries = [Collections.Generic.List[object]]::new()
    $failures = 0
    $number = 0
    foreach ($specification in $Document.Queries) {
        $number++
        $tag = 'B2-{0:D2}' -f $number
        $limit = Get-CompleteLimit $specification.CountAtFreeze
        $file = Invoke-OfflineQueries $Document.Snapshot.Directory @($specification.Query) $limit $tag
        $answers = @(Read-OfflineAnswers $file $true)
        if ($answers.Count -ne 1) { throw 'B2 result has wrong number of queries' }
        $answer = $answers[0]
        Assert-CompleteAnswer $answer $specification.Query $specification.CountAtFreeze
        $counts = [Collections.Generic.Dictionary[string, long]]::new([StringComparer]::Ordinal)
        foreach ($path in $answer.Paths) {
            if ($counts.ContainsKey($path)) { $counts[$path]++ } else { $counts.Add($path, 1) }
        }
        $duplicateRows = [long]0
        $duplicateGroups = 0
        $duplicateFile = Join-Path $runRoot ($tag + '-duplicates.jsonl')
        [IO.File]::WriteAllText($duplicateFile, '', $encoding)
        foreach ($pair in $counts.GetEnumerator()) {
            if ($pair.Value -gt 1) {
                $duplicateRows += $pair.Value - 1
                $duplicateGroups++
                Add-JsonLine $duplicateFile @{ Path = $pair.Key; Occurrences = $pair.Value }
            }
        }
        $pass = $duplicateRows -eq 0
        if (-not $pass) { $failures++ }
        $row = @{ Query = $specification.Query; Target = $specification.Target; RatioToTarget = $specification.RatioToTarget
            Total = $answer.Total; Returned = $answer.Returned; DuplicateRows = $duplicateRows; DuplicateGroups = $duplicateGroups
            Verdict = $(if ($pass) { 'PASS' } else { 'FAIL' }) }
        $summaries.Add($row)
        Write-RunLog ($row | ConvertTo-Json -Compress)
    }
    Assert-SnapshotIdentity $Document.Snapshot
    Write-NewJson (Join-Path $runRoot 'summary.json') @{ Item = 'B2'; Queries = $summaries.ToArray(); ScaleRule = $Document.ScaleRule; Verdict = $(if ($failures) { 'FAIL' } else { 'PASS' }) }
    return $(if ($failures) { 1 } else { 0 })
}

function Prepare-B3 {
    $requiredRoots = @('D:\Wu\OmniSweep', 'D:\Wu\skills-backup', 'E:\考研', 'C:\Windows\System32', 'D:\Melody')
    if ($Subtrees.Count -ne 5) { throw 'B3 requires five subtrees in the order listed in acceptance.md' }
    $roots = [Collections.Generic.List[string]]::new()
    $boundaries = [Collections.Generic.List[object]]::new()
    for ($i = 0; $i -lt $Subtrees.Count; $i++) {
        $root = Get-AbsolutePath $Subtrees[$i]
        $required = Get-AbsolutePath $requiredRoots[$i]
        if (-not $root.Equals($required, [StringComparison]::OrdinalIgnoreCase)) {
            if ($i -lt 2 -or -not (Split-Path -Parent $root).Equals($required, [StringComparison]::OrdinalIgnoreCase)) { throw 'A bounded root must be an immediate child of its required root' }
            $children = @(Get-ChildItem -LiteralPath $required -Directory -Force | Select-Object FullName, Attributes)
            $boundaries.Add(@{ Parent = $required; AllImmediateChildren = $children; Selected = $root })
        }
        $item = Get-Item -LiteralPath $root -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'B3 root must be an existing ordinary directory' }
        $roots.Add($root)
    }
    $document = New-Manifest 'B3'
    $document | Add-Member -NotePropertyName Snapshot -NotePropertyValue (Get-SnapshotIdentity $Snapshot)
    $document | Add-Member -NotePropertyName Subtrees -NotePropertyValue $roots.ToArray()
    $document | Add-Member -NotePropertyName Boundaries -NotePropertyValue $boundaries.ToArray()
    $document | Add-Member -NotePropertyName IndexQuery -NotePropertyValue 'regex:".*"'
    $document | Add-Member -NotePropertyName TruthPolicy -NotePropertyValue 'All descendant files/directories, hidden/system included, all extensions. Root itself excluded. Reparse entries included and tagged. Do not descend name-surrogate directory reparse points. Descend other directory reparse points. Every enumeration error prevents PASS. Compare full paths with Ordinal case sensitivity.'
    Write-FrozenManifest $document
}

function Initialize-TruthWalker {
    if ('ProductTruthWalker' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public sealed class ProductTruthEntry {
    public string Path; public uint Attributes; public uint ReparseTag; public bool Directory; public bool Descended;
}
public sealed class ProductTruthError { public string Path; public int Error; public string Operation; }
public sealed class ProductTruthResult {
    public List<ProductTruthEntry> Entries = new List<ProductTruthEntry>();
    public List<ProductTruthError> Errors = new List<ProductTruthError>();
}
public static class ProductTruthWalker {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct FindData {
        public uint Attributes;
        public System.Runtime.InteropServices.ComTypes.FILETIME Created, Accessed, Modified;
        public uint SizeHigh, SizeLow, Reserved0, Reserved1;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=260)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=14)] public string AlternateName;
    }
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr FindFirstFileW(string name, out FindData data);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool FindNextFileW(IntPtr handle, out FindData data);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool FindClose(IntPtr handle);
    static string LongPath(string path) {
        if (path.StartsWith(@"\\?\")) return path;
        return path.StartsWith(@"\\") ? @"\\?\UNC\" + path.Substring(2) : @"\\?\" + path;
    }
    public static ProductTruthResult Run(string root) {
        var result = new ProductTruthResult();
        var pending = new Stack<string>();
        pending.Push(root);
        while (pending.Count > 0) {
            string directory = pending.Pop();
            FindData data;
            IntPtr handle = FindFirstFileW(LongPath(directory) + @"\*", out data);
            if (handle == new IntPtr(-1)) {
                int error = Marshal.GetLastWin32Error();
                // ERROR_FILE_NOT_FOUND is an empty directory, not a missing root.
                if (error != 2 || !System.IO.Directory.Exists(LongPath(directory)))
                    result.Errors.Add(new ProductTruthError {Path=directory, Error=error, Operation="FindFirstFileW"});
                continue;
            }
            try {
                do {
                    if (data.Name == "." || data.Name == "..") continue;
                    string path = directory.TrimEnd('\\') + @"\" + data.Name;
                    bool isDirectory = (data.Attributes & 16) != 0;
                    bool reparse = (data.Attributes & 1024) != 0;
                    bool descend = isDirectory && !(reparse && (data.Reserved0 & 0x20000000) != 0);
                    result.Entries.Add(new ProductTruthEntry {Path=path, Attributes=data.Attributes,
                        ReparseTag=reparse ? data.Reserved0 : 0, Directory=isDirectory, Descended=descend});
                    if (descend) pending.Push(path);
                } while (FindNextFileW(handle, out data));
                int error = Marshal.GetLastWin32Error();
                if (error != 18) result.Errors.Add(new ProductTruthError {Path=directory, Error=error, Operation="FindNextFileW"});
            } finally { FindClose(handle); }
        }
        return result;
    }
}
'@
}

function Invoke-B3($Document) {
    Assert-SnapshotIdentity $Document.Snapshot
    if (@($Document.Subtrees).Count -ne 5 -or $Document.IndexQuery -cne 'regex:".*"') { throw 'B3 frozen scope mismatch' }
    # Supplying real paths to SearchEngine can merge live directory listings.
    # This path-free regex obtains only snapshot names before local filtering.
    $countFile = Invoke-OfflineQueries $Document.Snapshot.Directory @($Document.IndexQuery) 1 'B3-index-count'
    $countAnswers = @(Read-OfflineAnswers $countFile $false)
    if ($countAnswers.Count -ne 1 -or $countAnswers[0].Failed) { throw 'B3 index count failed' }
    $limit = Get-CompleteLimit $countAnswers[0].Total
    $fullFile = Invoke-OfflineQueries $Document.Snapshot.Directory @($Document.IndexQuery) $limit 'B3-index-full'
    $fullAnswers = @(Read-OfflineAnswers $fullFile $true)
    if ($fullAnswers.Count -ne 1) { throw 'B3 index result count mismatch' }
    Assert-CompleteAnswer $fullAnswers[0] $Document.IndexQuery $countAnswers[0].Total
    Initialize-TruthWalker
    $summaries = [Collections.Generic.List[object]]::new()
    $failures = 0
    $number = 0
    foreach ($root in $Document.Subtrees) {
        $number++
        $tag = 'B3-{0:D2}' -f $number
        $truthFile = Join-Path $runRoot ($tag + '-truth.jsonl')
        $indexFile = Join-Path $runRoot ($tag + '-index.txt')
        $errorFile = Join-Path $runRoot ($tag + '-errors.jsonl')
        $reparseFile = Join-Path $runRoot ($tag + '-reparse.jsonl')
        foreach ($file in @($truthFile, $errorFile, $reparseFile)) { [IO.File]::WriteAllText($file, '', $encoding) }
        Write-RunLog ('ENUMERATE ' + $root)
        $truth = [ProductTruthWalker]::Run($root)
        $truthSet = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        $indexSet = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        $indexedPaths = [Collections.Generic.List[string]]::new()
        $reparseCount = 0
        foreach ($entry in $truth.Entries) {
            [void]$truthSet.Add($entry.Path)
            Add-JsonLine $truthFile $entry
            if ($entry.Attributes -band 1024) { Add-JsonLine $reparseFile $entry; $reparseCount++ }
        }
        foreach ($errorEntry in $truth.Errors) { Add-JsonLine $errorFile $errorEntry }
        foreach ($path in $fullAnswers[0].Paths) {
            if ($path.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
                $indexedPaths.Add($path)
                [void]$indexSet.Add($path)
            }
        }
        [IO.File]::WriteAllLines($indexFile, $indexedPaths.ToArray(), $encoding)
        $missing = [Collections.Generic.List[string]]::new()
        $stale = [Collections.Generic.List[string]]::new()
        foreach ($path in $truthSet) { if (-not $indexSet.Contains($path)) { $missing.Add($path) } }
        foreach ($path in $indexSet) { if (-not $truthSet.Contains($path)) { $stale.Add($path) } }
        [IO.File]::WriteAllLines((Join-Path $runRoot ($tag + '-truth-minus-index.txt')), $missing.ToArray(), $encoding)
        [IO.File]::WriteAllLines((Join-Path $runRoot ($tag + '-index-minus-truth.txt')), $stale.ToArray(), $encoding)
        $duplicates = $indexedPaths.Count - $indexSet.Count
        $pass = $truth.Errors.Count -eq 0 -and $missing.Count -eq 0 -and $stale.Count -eq 0 -and $duplicates -eq 0
        if (-not $pass) { $failures++ }
        $row = @{ Root = $root; Truth = $truthSet.Count; Indexed = $indexSet.Count
            Errors = $truth.Errors.Count; Reparse = $reparseCount; TruthMinusIndex = $missing.Count
            IndexMinusTruth = $stale.Count; DuplicateRows = $duplicates; Verdict = $(if ($pass) { 'PASS' } else { 'FAIL' }) }
        $summaries.Add($row)
        Write-RunLog ($row | ConvertTo-Json -Compress)
    }
    Assert-SnapshotIdentity $Document.Snapshot
    Write-NewJson (Join-Path $runRoot 'summary.json') @{ Item = 'B3'; Subtrees = $summaries.ToArray(); Verdict = $(if ($failures) { 'FAIL' } else { 'PASS' }) }
    return $(if ($failures) { 1 } else { 0 })
}

function Get-ResidentIdentity([int]$TargetPid) {
    if ($TargetPid -in @(0, 20608, 13428)) { throw 'An identified isolated resident PID is required' }
    $process = Get-Process -Id $TargetPid
    return [pscustomobject]@{
        Pid = $process.Id; Path = $process.Path; StartUtc = $process.StartTime.ToUniversalTime().ToString('o')
        ExeSha256 = Get-Sha256 $process.Path
    }
}
function Prepare-C {
    if (-not $PipeName -or -not $ProbeRoot) { throw 'PrepareC requires PipeName, ExpectedPid and ProbeRoot' }
    $identity = Get-ResidentIdentity $ExpectedPid
    $root = Get-AbsolutePath $ProbeRoot
    $item = Get-Item -LiteralPath $root -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'ProbeRoot must be an ordinary directory' }
    $document = New-Manifest 'C'
    $document | Add-Member -NotePropertyName Resident -NotePropertyValue $identity
    $document | Add-Member -NotePropertyName PipeName -NotePropertyValue $PipeName
    $document | Add-Member -NotePropertyName ProbeRoot -NotePropertyValue $root
    $document | Add-Member -NotePropertyName ProbeDirectory -NotePropertyValue (Join-Path $root ('sampan-freshness-' + [guid]::NewGuid().ToString('N')))
    $document | Add-Member -NotePropertyName SamplesPerClass -NotePropertyValue 20
    $document | Add-Member -NotePropertyName Thresholds -NotePropertyValue @{ P50 = 2; P95 = 10; Max = 30 }
    $document | Add-Member -NotePropertyName PollMilliseconds -NotePropertyValue 100
    $document | Add-Member -NotePropertyName Quantile -NotePropertyValue 'Nearest rank ceil(p*n), all 20 trials per class. Any setup or operation failure prevents PASS.'
    $document | Add-Member -NotePropertyName ScanPeriodWrites -NotePropertyValue 'NOT RUN here. Attach stability S3 evidence separately.'
    Write-FrozenManifest $document
}
function Invoke-ResidentRequest([hashtable]$Request, [int]$TimeoutMilliseconds) {
    $script:requestSequence++
    $start = [DateTime]::UtcNow.ToString('o')
    $raw = $null
    $failure = $null
    try {
        $raw = Invoke-LitePipeRequest -PipeName $script:pipe -Request $Request -TimeoutMilliseconds $TimeoutMilliseconds
        return ($raw | ConvertFrom-Json)
    } catch {
        $failure = $_.Exception.ToString()
        throw
    } finally {
        Add-JsonLine (Join-Path $runRoot 'requests.jsonl') @{
            Sequence = $script:requestSequence; Pipe = $script:pipe; Request = $Request
            StartUtc = $start; EndUtc = [DateTime]::UtcNow.ToString('o'); Raw = $raw; Error = $failure
        }
    }
}
function Assert-ResidentIdentity($Identity) {
    $process = Get-Process -Id ([int]$Identity.Pid)
    if ($process.Id -in @(20608, 13428) -or $process.Path -ine $Identity.Path -or
        $process.StartTime.ToUniversalTime().ToString('o') -cne $Identity.StartUtc) { throw 'Resident PID identity changed' }
    $status = Invoke-ResidentRequest @{ status = $true } 10000
    if (-not $status.running -or -not $status.ready -or [int]$status.pid -ne [int]$Identity.Pid) { throw 'Pipe returned wrong PID or resident is not ready' }
}
function New-NameState([string]$Path, [int]$Count) {
    return [pscustomobject]@{ Query = '^' + [regex]::Escape([IO.Path]::GetFileName($Path)) + '$'; Content = $false; Path = $Path; Count = $Count }
}
function New-ContentState([string]$Token, [string]$Path, [int]$Count) {
    return [pscustomobject]@{ Query = $Token; Content = $true; Path = $Path; Count = $Count }
}
function Wait-SearchStates([object[]]$States, [Diagnostics.Stopwatch]$Clock) {
    while ($Clock.Elapsed.TotalSeconds -lt 30) {
        $allMatch = $true
        foreach ($state in $States) {
            $remaining = [int][math]::Floor(30000 - $Clock.Elapsed.TotalMilliseconds)
            if ($remaining -le 0) { return $false }
            $request = @{ text = $state.Query; content = $state.Content; regex = (-not $state.Content); limit = 10; fg = $true }
            try {
                $answer = Invoke-ResidentRequest $request ([math]::Min(10000, $remaining))
                $match = $answer.ok -and $answer.completed -and [long]$answer.total -eq $state.Count
                if ($state.Count -eq 1) {
                    $paths = @($answer.results | ForEach-Object { $_.path })
                    $match = $match -and $paths.Count -eq 1 -and [string]::Equals($paths[0], $state.Path, [StringComparison]::OrdinalIgnoreCase)
                }
                if (-not $match) { $allMatch = $false }
            } catch { $allMatch = $false }
        }
        if ($allMatch -and $Clock.Elapsed.TotalSeconds -le 30) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}
function Write-ProbeFile([string]$Path, [string]$Text, [bool]$Create) {
    if ((Split-Path -Parent $Path) -cne $script:probeDirectory) { throw 'Probe path escaped owned directory' }
    if ($Create -and (Test-Path -LiteralPath $Path)) { throw 'Probe file already exists' }
    if (-not $Create) {
        $item = Get-Item -LiteralPath $Path -Force
        if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Probe file changed into directory or link' }
    }
    [void]$script:ownedFiles.Add($Path)
    [IO.File]::WriteAllText($Path, $Text, $encoding)
}
function Invoke-FreshnessTrial([string]$Class, [int]$Trial) {
    $identifier = 'sampanfresh' + [guid]::NewGuid().ToString('N')
    $oldPath = Join-Path $script:probeDirectory ($identifier + 'old.txt')
    $newPath = Join-Path $script:probeDirectory ($identifier + 'new.txt')
    $oldToken = 'oldcontent' + [guid]::NewGuid().ToString('N')
    $newToken = 'newcontent' + [guid]::NewGuid().ToString('N')
    $setup = $false
    $observed = $false
    $failure = $null
    $operationStart = $null
    $clock = $null
    try {
        if ($Class -eq 'create') {
            $setup = Wait-SearchStates @((New-NameState $oldPath 0)) ([Diagnostics.Stopwatch]::StartNew())
        } else {
            Write-ProbeFile $oldPath $oldToken $true
            $baseline = @((New-NameState $oldPath 1))
            if ($Class -eq 'modify-content') { $baseline += (New-ContentState $oldToken $oldPath 1) }
            $setup = Wait-SearchStates $baseline ([Diagnostics.Stopwatch]::StartNew())
        }
        if ($setup) {
            $operationStart = [DateTime]::UtcNow.ToString('o')
            $clock = [Diagnostics.Stopwatch]::StartNew()
            switch ($Class) {
                'create' {
                    Write-ProbeFile $oldPath $newToken $true
                    $expected = @((New-NameState $oldPath 1))
                }
                'modify-content' {
                    Write-ProbeFile $oldPath $newToken $false
                    $expected = @((New-ContentState $newToken $oldPath 1), (New-ContentState $oldToken $oldPath 0))
                }
                'rename' {
                    [void]$script:ownedFiles.Add($newPath)
                    [IO.File]::Move($oldPath, $newPath)
                    $expected = @((New-NameState $oldPath 0), (New-NameState $newPath 1))
                }
                'delete' {
                    [IO.File]::Delete($oldPath)
                    $expected = @((New-NameState $oldPath 0))
                }
            }
            Write-RunLog ('OPERATION class=' + $Class + ' trial=' + $Trial + ' path=' + $oldPath + ' start=' + $operationStart)
            $observed = Wait-SearchStates $expected $clock
        }
    } catch { $failure = $_.Exception.ToString() }
    $seconds = if ($null -ne $clock) { $clock.Elapsed.TotalSeconds } else { $null }
    $pass = $setup -and $observed -and -not $failure -and $seconds -le 30
    return [pscustomobject]@{
        Class = $Class; Trial = $Trial; Setup = $setup; Observed = $observed; Seconds = $seconds
        OldPath = $oldPath; NewPath = $newPath; OldToken = $oldToken; NewToken = $newToken
        OperationStartUtc = $operationStart; EndUtc = [DateTime]::UtcNow.ToString('o')
        Error = $failure; Verdict = $(if ($pass) { 'PASS' } else { 'FAIL' })
    }
}
function Invoke-C($Document) {
    . (Join-Path $PSScriptRoot 'LitePipeClient.ps1')
    if ($Document.SamplesPerClass -ne 20 -or $Document.Thresholds.P50 -ne 2 -or
        $Document.Thresholds.P95 -ne 10 -or $Document.Thresholds.Max -ne 30 -or $Document.PollMilliseconds -ne 100) { throw 'C sample counts or thresholds changed' }
    if ((Get-Sha256 $Document.Resident.Path) -cne $Document.Resident.ExeSha256) { throw 'Resident executable changed since freeze' }
    $script:pipe = $Document.PipeName
    Assert-ResidentIdentity $Document.Resident
    $script:probeDirectory = Get-AbsolutePath $Document.ProbeDirectory
    if ((Split-Path -Parent $script:probeDirectory) -ine $Document.ProbeRoot -or (Test-Path -LiteralPath $script:probeDirectory)) { throw 'Probe directory must be a new immediate child of frozen ProbeRoot' }
    $rootItem = Get-Item -LiteralPath $Document.ProbeRoot -Force
    if (-not $rootItem.PSIsContainer -or ($rootItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'ProbeRoot changed into a link' }
    [void][IO.Directory]::CreateDirectory($script:probeDirectory)
    $script:probeCreated = $true
    $trials = [Collections.Generic.List[object]]::new()
    foreach ($class in @('create', 'modify-content', 'rename', 'delete')) {
        for ($number = 1; $number -le 20; $number++) {
            Assert-ResidentIdentity $Document.Resident
            $trial = Invoke-FreshnessTrial $class $number
            $trials.Add($trial)
            Add-JsonLine (Join-Path $runRoot 'trials.jsonl') $trial
            Write-RunLog ($trial | ConvertTo-Json -Compress)
        }
    }
    $summaries = [Collections.Generic.List[object]]::new()
    $failures = 0
    foreach ($class in @('create', 'modify-content', 'rename', 'delete')) {
        $samples = @($trials | Where-Object { $_.Class -eq $class })
        $successful = @($samples | Where-Object { $_.Verdict -eq 'PASS' }).Count
        $values = @($samples | Where-Object { $null -ne $_.Seconds } | ForEach-Object { [double]$_.Seconds } | Sort-Object)
        $p50 = $null; $p95 = $null; $maximum = $null
        if ($values.Count -eq 20) { $p50 = $values[9]; $p95 = $values[18]; $maximum = $values[19] }
        $pass = $successful -eq 20 -and $null -ne $p50 -and $p50 -le 2 -and $p95 -le 10 -and $maximum -le 30
        if (-not $pass) { $failures++ }
        $summaries.Add(@{ Class = $class; Scheduled = 20; Recorded = $samples.Count; Successful = $successful
            P50 = $p50; P95 = $p95; Max = $maximum; Verdict = $(if ($pass) { 'PASS' } else { 'FAIL' }) })
    }
    Assert-ResidentIdentity $Document.Resident
    Write-NewJson (Join-Path $runRoot 'summary.json') @{ Item = 'C'; Classes = $summaries.ToArray()
        FreshnessVerdict = $(if ($failures) { 'FAIL' } else { 'PASS' })
        ScanPeriodWrites = 'NOT RUN in this tool. Attach stability S3 evidence separately.'
        OverallC = 'NOT RUN until S3 evidence is evaluated' }
    return $(if ($failures) { 1 } else { 0 })
}
function Clear-OwnedProbe {
    if (-not $script:probeCreated) { return }
    # No recursive deletion. Only tracked ordinary files and the empty owned
    # directory are eligible. Evidence and unknown entries are retained.
    foreach ($path in $script:ownedFiles) {
        if (Test-Path -LiteralPath $path) {
            $item = Get-Item -LiteralPath $path -Force
            if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                (Split-Path -Parent $path) -cne $script:probeDirectory) { throw 'Cleanup refused unexpected file or link' }
            [IO.File]::Delete($path)
            Write-RunLog ('CLEANUP file=' + $path)
        }
    }
    $item = Get-Item -LiteralPath $script:probeDirectory -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Cleanup refused linked probe directory' }
    [IO.Directory]::Delete($script:probeDirectory, $false)
    Write-RunLog ('CLEANUP directory=' + $script:probeDirectory)
}

try {
    Write-RunLog ('BEGIN command=' + $MyInvocation.Line + ' mode=' + $Mode + ' evidence=' + $runRoot)
    if ($OfflineTimeoutSeconds -lt 1) { throw 'Offline timeout must be positive' }
    switch ($Mode) {
        'PrepareB2' { Prepare-B2; $exitCode = 0 }
        'PrepareB3' { Prepare-B3; $exitCode = 0 }
        'PrepareC' { Prepare-C; $exitCode = 0 }
        'B2' { $exitCode = Invoke-B2 (Read-FrozenManifest) }
        'B3' { $exitCode = Invoke-B3 (Read-FrozenManifest) }
        'C' { $exitCode = Invoke-C (Read-FrozenManifest) }
    }
    if ($script:manifestHash -and (Get-Sha256 $Manifest) -cne $script:manifestHash) { throw 'Manifest changed during execution' }
} catch {
    Write-RunLog ('FAIL ' + $_.Exception.ToString() + ' stack=' + $_.ScriptStackTrace)
    $exitCode = 2
} finally {
    try { Clear-OwnedProbe } catch { Write-RunLog ('CLEANUP FAIL ' + $_.Exception.ToString()); $exitCode = 2 }
    Write-RunLog ('END exit_code=' + $exitCode + ' evidence=' + $runRoot)
}
exit $exitCode
