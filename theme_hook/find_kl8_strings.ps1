$ErrorActionPreference = "Stop"
$path = Join-Path $PSScriptRoot "..\AA.exe"
$bytes = [IO.File]::ReadAllBytes($path)
$enc = [Text.Encoding]::GetEncoding(936)

# GBK byte patterns (hand-encoded)
$patterns = @(
    @{ Name = "xuan1-danshi"; Bytes = [byte[]](0xD1,0xA1,0xD2,0xBB,0xB5,0xA5,0xCA,0xBD) },
    @{ Name = "xuan2-danshi"; Bytes = [byte[]](0xD1,0xA1,0xB6,0xFE,0xB5,0xA5,0xCA,0xBD) },
    @{ Name = "xuan3-danshi"; Bytes = [byte[]](0xD1,0xA1,0xC8,0xFD,0xB5,0xA5,0xCA,0xBD) },
    @{ Name = "xuan4-danshi"; Bytes = [byte[]](0xD1,0xA1,0xCB,0xC4,0xB5,0xA5,0xCA,0xBD) },
    @{ Name = "xuan5-danshi"; Bytes = [byte[]](0xD1,0xA1,0xCE,0xE5,0xB5,0xA5,0xCA,0xBD) },
    @{ Name = "xuan5-fushi";  Bytes = [byte[]](0xD1,0xA1,0xCE,0xE5,0xB8,0xB4,0xCA,0xBD) },
    @{ Name = "xuan2-fushi";  Bytes = [byte[]](0xD1,0xA1,0xB6,0xFE,0xB8,0xB4,0xCA,0xBD) },
    @{ Name = "xuan5-dantuo"; Bytes = [byte[]](0xD1,0xA1,0xCE,0xE5,0xB5,0xA8,0xCD,0xCF) }
)

function Find-All([byte[]]$hay, [byte[]]$needle) {
    $r = New-Object System.Collections.Generic.List[int]
    $limit = $hay.Length - $needle.Length
    for ($i = 0; $i -le $limit; $i++) {
        $ok = $true
        for ($j = 0; $j -lt $needle.Length; $j++) {
            if ($hay[$i + $j] -ne $needle[$j]) { $ok = $false; break }
        }
        if ($ok) { [void]$r.Add($i) }
    }
    return $r
}

foreach ($p in $patterns) {
    $needle = $p.Bytes
    $hex = ($needle | ForEach-Object { "{0:X2}" -f $_ }) -join " "
    $offs = Find-All $bytes $needle
    Write-Host ("{0} GBK=[{1}] count={2}" -f $p.Name, $hex, $offs.Count)
    foreach ($o in $offs) {
        $start = [Math]::Max(0, $o - 64)
        $end = [Math]::Min($bytes.Length - 1, $o + 80)
        $chunk = $bytes[$start..$end]
        $text = $enc.GetString($chunk) -replace "[^\u0020-\u007E\u4e00-\u9fff]+", "."
        Write-Host ("  file@{0}: {1}" -f $o, $text)
    }
}
