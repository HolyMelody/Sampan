[CmdletBinding()]
param([string]$BuildDir='build/ai-search/release',[string]$OutputDir='dist/ai-search/Sampan-AI-preview-x64',[string]$QtDir='D:/Qt/6.10.3/msvc2022_64')
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$build=[IO.Path]::GetFullPath((Join-Path $root $BuildDir))
$out=[IO.Path]::GetFullPath((Join-Path $root $OutputDir))
if(Test-Path -LiteralPath $out){throw "Output exists; choose a fresh directory: $out"}
foreach($name in @('Sampan.exe','SampanMcp.exe','WinShunExtract.exe','pdfium.dll','WinShunOcrSearch.exe','WinShunOcrSearchApp.dll','onnxruntime.dll')){if(!(Test-Path -LiteralPath (Join-Path $build $name))){throw "Missing $name"}}
if(!(Test-Path -LiteralPath (Join-Path $build 'ocr/PP-OCRv6_det_tiny.onnx')) -or !(Test-Path -LiteralPath (Join-Path $build 'ocr/PP-OCRv6_rec_tiny.onnx'))){throw 'OCR model files are missing'}
New-Item -ItemType Directory -Path $out -Force | Out-Null
foreach($name in @('Sampan.exe','SampanMcp.exe','WinShunExtract.exe','pdfium.dll','WinShunOcrSearch.exe','WinShunOcrSearchApp.dll','onnxruntime.dll')){Copy-Item (Join-Path $build $name) $out}
Copy-Item (Join-Path $build 'ocr') $out -Recurse
& "$QtDir/bin/windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw --no-compiler-runtime "$out/Sampan.exe"
if($LASTEXITCODE){throw 'windeployqt failed'}
# OCR runs through a Qt Quick DLL loaded by its protocol stub. Deploy the
# matching Qt and QML runtime beside the shared package binaries.
& "$QtDir/bin/windeployqt.exe" --release --qmldir "$root/src/ocr-search-plugin" --no-translations --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw --no-compiler-runtime --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines,imageformats --exclude-plugins qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql --dir "$out" "$out/WinShunOcrSearchApp.dll"
if($LASTEXITCODE){throw 'windeployqt failed for OCR runtime'}
. "$PSScriptRoot/devshell.ps1"
$crt=Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
if(!$crt){throw 'MSVC application-local CRT not found'}
Copy-Item (Join-Path $crt.FullName '*.dll') $out
$licenses=Join-Path $out 'licenses'
New-Item -ItemType Directory -Path "$licenses/pdfium","$licenses/qt" -Force | Out-Null
Copy-Item "$build/_deps/pdfium-8086/LICENSE" "$licenses/pdfium/LICENSE.txt"
Copy-Item "$build/_deps/pdfium-8086/licenses/*" "$licenses/pdfium"
$ort=Get-ChildItem "$build/_deps" -Directory -Filter "onnxruntime-win-x64-*" | Select-Object -First 1
if(!$ort){throw "ONNX Runtime license directory is missing"}
Copy-Item "$($ort.FullName)/LICENSE" "$licenses/onnxruntime.txt"
Copy-Item "$($ort.FullName)/ThirdPartyNotices.txt" "$licenses/onnxruntime-notices.txt"
Copy-Item "$root/third_party/miniz/LICENSE" "$licenses/miniz.txt"
Copy-Item "$root/third_party/phosphor/LICENSE" "$licenses/phosphor.txt"
Copy-Item "$root/third_party/ppocr/LICENSE" "$licenses/paddleocr.txt"
Copy-Item "$root/third_party/opencc/LICENSE" "$licenses/opencc.txt"
Copy-Item "$root/LICENSE" "$out/LICENSE.txt"
Copy-Item "$root/docs/sampan-ai-search.md" "$out/AI-GUIDE.md"
Copy-Item "$root/scripts/start-sampan.ps1" "$out/Start-Sampan.ps1"
Copy-Item "$root/scripts/start-sampan.cmd" "$out/Start-Sampan.cmd"
$qtLicense=Join-Path $QtDir 'LICENSES'
if(!(Test-Path $qtLicense)){$qtLicense=Join-Path $root 'build/ai-search/qt-licenses'}
if(!(Test-Path $qtLicense)){throw 'Provide official Qt license texts in build/ai-search/qt-licenses'}
Copy-Item "$qtLicense/*" "$licenses/qt"
@'
Qt 6.10.3 Core/Sql are dynamically linked under LGPL-3.0.
Official source: https://download.qt.io/official_releases/qt/6.10/6.10.3/submodules/
You may replace compatible Qt DLLs and plugins. No anti-relinking protection is applied.
MSVC runtime DLLs are redistributed under the Visual Studio license.
PDFium includes third-party notices in licenses/pdfium.
'@ | Set-Content "$licenses/NOTICE.txt" -Encoding utf8
$commit=(& git -C $root rev-parse HEAD).Trim()
@("Source: $commit",'Build: MSVC x64 Release; Qt 6.10.3','Channel: AI preview; no installer or updater') | Set-Content "$out/BUILD.txt" -Encoding utf8
Get-ChildItem $out -File -Recurse | Where-Object Name -ne SHA256SUMS.txt | Sort-Object FullName | ForEach-Object {
$relative=[IO.Path]::GetRelativePath($out,$_.FullName).Replace('\','/')
'{0}  {1}' -f (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant(),$relative
} | Set-Content "$out/SHA256SUMS.txt" -Encoding ascii
$zip="$out.zip"
if(Test-Path -LiteralPath $zip){throw "Archive exists: $zip"}
Compress-Archive -Path "$out/*" -DestinationPath $zip -CompressionLevel Optimal
'{0}  {1}' -f (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant(),([IO.Path]::GetFileName($zip)) | Set-Content "$zip.sha256" -Encoding ascii
Write-Output $zip
