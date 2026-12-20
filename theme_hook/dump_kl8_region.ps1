$ErrorActionPreference = "Stop"
$bytes = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "..\AA.exe"))
$enc = [Text.Encoding]::GetEncoding(936)

function Dump-Region([int]$o, [int]$len, [string]$title) {
    Write-Host ("=== {0} file@{1} ===" -f $title, $o)
    $end = [Math]::Min($bytes.Length - 1, $o + $len - 1)
    $chunk = $bytes[$o..$end]
    Write-Host $enc.GetString($chunk)
    Write-Host ""
    $hex = ($chunk[0..([Math]::Min(120, $chunk.Length - 1))] | ForEach-Object { "{0:X2}" -f $_ }) -join " "
    Write-Host $hex
    Write-Host ""
}

Dump-Region 2376200 500 "playing_list template"
Dump-Region 2479480 200 "combo list A"
Dump-Region 2472600 120 "combo list B"
Dump-Region 2292440 120 "master play names"
