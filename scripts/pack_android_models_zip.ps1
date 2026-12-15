$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$ModelsDir = Join-Path $RepoRoot "models"
$OutZip = Join-Path $RepoRoot "open_voice_models_pack.zip"

if (!(Test-Path $ModelsDir)) {
    throw "Models directory not found at $ModelsDir. Run scripts/download_models.sh (or place shruti/, gemma/, phonon-40m-hi/ inside models/) first."
}

if (Test-Path $OutZip) { Remove-Item -Force $OutZip }
Write-Host "Packing $ModelsDir -> $OutZip ..."
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($ModelsDir, $OutZip, [System.IO.Compression.CompressionLevel]::Optimal, $false)

$fi = Get-Item $OutZip
Write-Host ("Created: {0} ({1:N2} MB)" -f $fi.FullName, ($fi.Length / 1MB))
Write-Host "Copy open_voice_models_pack.zip to your phone and tap 'Import Models or Custom .gguf (.zip / .gguf)' inside the app."
