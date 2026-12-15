param(
    [int]$Count = 300,
    [string]$OutputRoot = ''
)
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$taskRoot = Join-Path $repo 'build\ai-search\real-library'
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $taskRoot 'pg19-sample'
}
$taskRootFull = [IO.Path]::GetFullPath($taskRoot).TrimEnd('\') + '\'
$outputFull = [IO.Path]::GetFullPath($OutputRoot)
if (-not $outputFull.StartsWith($taskRootFull, [StringComparison]::OrdinalIgnoreCase)) {
    throw "OutputRoot must stay under $taskRootFull"
}
if ($Count -lt 50 -or $Count -gt 1000) {
    throw 'Count must be between 50 and 1000.'
}
if (Test-Path -LiteralPath $outputFull) {
    $item = Get-Item -LiteralPath $outputFull -Force
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw 'OutputRoot must not be a directory link.'
    }
    if (Get-ChildItem -LiteralPath $outputFull -Force | Select-Object -First 1) {
        throw "OutputRoot must be new or empty: $outputFull"
    }
} else {
    New-Item -ItemType Directory -Path $outputFull | Out-Null
}

$metadataPath = Join-Path $taskRoot 'pg19-metadata.csv'
if (-not (Test-Path -LiteralPath $metadataPath)) {
    New-Item -ItemType Directory -Force -Path $taskRoot | Out-Null
    Invoke-WebRequest -Uri 'https://raw.githubusercontent.com/google-deepmind/pg19/master/metadata.csv' -OutFile $metadataPath -TimeoutSec 60
}
$metadata = Import-Csv -LiteralPath $metadataPath -Header @('ebook_id', 'title', 'publication_year', 'ebook_url') | Where-Object { $_.ebook_id -match '^\d+$' -and [int]$_.publication_year -le 1918 }
if ($metadata.Count -lt $Count) {
    throw "PG-19 metadata contains only $($metadata.Count) eligible entries."
}
$random = [Random]::new(1919 + $Count)
$candidates = @($metadata | Sort-Object { $random.Next() })
$booksDir = Join-Path $outputFull 'books'
New-Item -ItemType Directory -Path $booksDir | Out-Null
$manifest = [Collections.Generic.List[object]]::new()
$totalBytes = [int64]0
$words = [int64]0
$attempts = 0

foreach ($book in $candidates) {
    if ($manifest.Count -ge $Count) { break }
    $attempts++
    $id = [int]$book.ebook_id
    $uri = "https://gutenberg.pglaf.org/cache/epub/$id/pg$id.txt"
    $dest = Join-Path $booksDir ("{0:D6}.txt" -f $id)
    try {
        Invoke-WebRequest -Uri $uri -OutFile $dest -TimeoutSec 45
        $length = (Get-Item -LiteralPath $dest).Length
        if ($length -lt 20000) {
            Remove-Item -LiteralPath $dest -Force
            continue
        }
        $text = [IO.File]::ReadAllText($dest)
        $wordCount = [regex]::Matches($text, '\b[\p{L}\p{N}][\p{L}\p{N}''-]*\b').Count
        if ($wordCount -lt 3000) {
            Remove-Item -LiteralPath $dest -Force
            continue
        }
        $totalBytes += $length
        $words += $wordCount
        $manifest.Add([pscustomobject]@{ ebook_id = $id; title = $book.title; publication_year = [int]$book.publication_year; bytes = $length; words = $wordCount; source = $uri; local_path = $dest })
        Start-Sleep -Milliseconds 150
    } catch {
        if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Force }
    }
    if (($attempts % 100) -eq 0) { Write-Progress -Activity 'Downloading PG-19 validation books' -Status "$($manifest.Count) / $Count books; $attempts candidates" -PercentComplete ([math]::Min(99, 100 * $manifest.Count / $Count)) }
}
Write-Progress -Activity 'Downloading PG-19 validation books' -Completed
if ($manifest.Count -lt $Count) {
    throw "Downloaded only $($manifest.Count) of $Count books after $attempts candidates."
}
$manifestPath = Join-Path $outputFull 'manifest.csv'
$manifest | Export-Csv -LiteralPath $manifestPath -NoTypeInformation -Encoding utf8
$result = [pscustomobject]@{ dataset = 'PG-19 sample; Gutenberg eBook texts selected from metadata'; requested_books = $Count; downloaded_books = $manifest.Count; candidates_tried = $attempts; total_bytes = $totalBytes; total_words = $words; manifest = $manifestPath; corpus = $booksDir; source_metadata = $metadataPath }
$result | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $outputFull 'summary.json') -Encoding utf8
$result | Format-List
