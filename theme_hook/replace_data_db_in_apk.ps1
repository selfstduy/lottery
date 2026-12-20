# Usage: .\replace_data_db_in_apk.ps1

param()

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$backup = Join-Path $root 'data.db.backup'
$apkPath = Join-Path $root 'list\runtime.apk'
$staging = Join-Path $env:TEMP ("cq_apk_upd_" + [guid]::NewGuid().ToString())

if (-not (Test-Path $backup)) {
    throw "Missing backup file: $backup"
}
if (-not (Test-Path $apkPath)) {
    throw "Missing apk file: $apkPath"
}

New-Item -ItemType Directory -Path $staging -Force | Out-Null
try {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($apkPath, $staging) 

    Copy-Item $backup (Join-Path $staging 'data.db') -Force
    Write-Host "+ data.db <= $backup"

    $tempZip = Join-Path $env:TEMP ("cq_apk_" + [guid]::NewGuid().ToString() + '.zip')
    if (Test-Path $tempZip) { Remove-Item $tempZip -Force }
    if (Test-Path $apkPath) { Remove-Item $apkPath -Force }

    Compress-Archive -Path (Get-ChildItem $staging | ForEach-Object { $_.FullName }) `
        -DestinationPath $tempZip -Force
    Move-Item -LiteralPath $tempZip -Destination $apkPath -Force

    Write-Host "Updated: $apkPath"
}
finally {
    if (Test-Path $staging) { Remove-Item $staging -Recurse -Force }
}
