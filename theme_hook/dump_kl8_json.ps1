$ErrorActionPreference = "Stop"
$bytes = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot "..\AA.exe"))
$enc = [Text.Encoding]::GetEncoding(936)
$o = 2376274
$end = [Math]::Min($bytes.Length - 1, $o + 2500)
$chunk = $bytes[$o..$end]
$text = $enc.GetString($chunk)
# keep printable + CJK
Write-Host $text

# also search for xuan*danshi keys
$ascii = [Text.Encoding]::ASCII
$keys = @(
    [byte[]][char[]]"xuan4danshi",
    [byte[]][char[]]"xuan5danshi",
    [byte[]][char[]]"xuan1danshi",
    [byte[]][char[]]"danshi"
)
foreach ($k in $keys) {
    $name = $ascii.GetString($k)
    $hits = 0
    for ($i = 0; $i -le $bytes.Length - $k.Length; $i++) {
        $ok = $true
        for ($j = 0; $j -lt $k.Length; $j++) {
            if ($bytes[$i + $j] -ne $k[$j]) { $ok = $false; break }
        }
        if ($ok) {
            $hits++
            if ($hits -le 5) {
                $s = [Math]::Max(0, $i - 20)
                $e = [Math]::Min($bytes.Length - 1, $i + 80)
                Write-Host ("KEY {0} @{1}: {2}" -f $name, $i, $enc.GetString($bytes[$s..$e]))
            }
        }
    }
    Write-Host ("KEY {0} total hits={1}" -f $name, $hits)
}
