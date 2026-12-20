# Pack runtime files into list/runtime.apk (zip format).
# Usage: .\pack_list.ps1
param()

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$listDir = Join-Path $root 'list'
$runtimeSrc = Join-Path $PSScriptRoot 'runtime'
$apkPath = Join-Path $listDir 'runtime.apk'
$staging = Join-Path $env:TEMP ("cq_stage_" + [guid]::NewGuid().ToString())

function Resolve-SourcePath {
    param([string]$Name, [string[]]$Candidates)
    foreach ($candidate in $Candidates) {
        if (Test-Path $candidate) { return $candidate }
    }
    throw "Missing required source for ${Name}. Checked:`n$($Candidates -join "`n")"
}

New-Item -ItemType Directory -Path $staging -Force | Out-Null
try {
    $files = @(
        @{
            Name = 'AA.exe'
            Src = Resolve-SourcePath 'AA.exe' @(
                (Join-Path $root 'AA.exe')
                (Join-Path $listDir 'AA.exe')
            )
        },
        @{
            Name = 'libzint.dll'
            Src = Resolve-SourcePath 'libzint.dll' @(
                (Join-Path $root 'libzint.dll')
            )
        },
        @{
            Name = 'data.db'
            Src = Resolve-SourcePath 'data.db' @(
                (Join-Path $root 'data.db')
                (Join-Path $listDir 'data.db')
            )
        },
        @{
            Name = 'redirect_to_mock_setup.bat'
            Src = Resolve-SourcePath 'redirect_to_mock_setup.bat' @(
                (Join-Path $runtimeSrc 'redirect_to_mock_setup.bat')
                (Join-Path $listDir 'redirect_to_mock_setup.bat')
            )
        },
        @{
            Name = 'redirect_to_mock_undo.bat'
            Src = Resolve-SourcePath 'redirect_to_mock_undo.bat' @(
                (Join-Path $runtimeSrc 'redirect_to_mock_undo.bat')
                (Join-Path $listDir 'redirect_to_mock_undo.bat')
            )
        }
    )

    foreach ($item in $files) {
        $size = (Get-Item $item.Src).Length
        if ($item.Name -eq 'libzint.dll' -and $size -lt 100000) {
            throw "Invalid libzint.dll at $($item.Src) ($size bytes)"
        }
        Copy-Item $item.Src (Join-Path $staging $item.Name) -Force
        Write-Host "+ $($item.Name) <= $($item.Src)"
    }

    $tempZip = Join-Path $env:TEMP ("cq_pack_" + [guid]::NewGuid().ToString() + '.zip')
    if (Test-Path $tempZip) { Remove-Item $tempZip -Force }
    if (Test-Path $apkPath) { Remove-Item $apkPath -Force }

    Compress-Archive -Path (Get-ChildItem $staging | ForEach-Object { $_.FullName }) `
        -DestinationPath $tempZip -Force
    Move-Item -LiteralPath $tempZip -Destination $apkPath -Force
    Write-Host "Packed: $apkPath"
}
finally {
    if (Test-Path $staging) { Remove-Item $staging -Recurse -Force }
}

$plainNames = @('AA.exe', 'libzint.dll', 'data.db', 'redirect_to_mock_setup.bat', 'redirect_to_mock_undo.bat')
foreach ($name in $plainNames) {
    $path = Join-Path $listDir $name
    if (Test-Path $path) {
        Remove-Item $path -Force
        Write-Host "Removed plain file: list\$name"
    }
}
