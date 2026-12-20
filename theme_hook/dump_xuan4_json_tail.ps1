$bytes = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "..\AA.exe"))
$enc = [Text.Encoding]::GetEncoding(936)
# around xuan4danshi end
$o = 2377480
$chunk = $bytes[$o..($o+80)]
Write-Host $enc.GetString($chunk)
Write-Host (($chunk | ForEach-Object { "{0:X2}" -f $_ }) -join " ")
# bytes after }}} 
$after = 2377555
Write-Host "after xuan4 block:"
Write-Host (($bytes[$after..($after+40)] | ForEach-Object { "{0:X2}" -f $_ }) -join " ")
