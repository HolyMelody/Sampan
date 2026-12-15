[CmdletBinding()]
param([switch]$Mcp)
$ErrorActionPreference='Stop'
if(!$env:SAMPAN_HOME){$env:SAMPAN_HOME=Join-Path $PSScriptRoot 'data'}
if(!$env:SAMPAN_INSTANCE){$env:SAMPAN_INSTANCE='ai'}
if($Mcp){& "$PSScriptRoot/SampanMcp.exe";exit $LASTEXITCODE}
Start-Process -FilePath "$PSScriptRoot/Sampan.exe" -WorkingDirectory $PSScriptRoot
