[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\AA.exe'
$bytes = [IO.File]::ReadAllBytes($path)

function Find-AsciiAll {
    param([byte[]]$Hay, [string]$Needle, [string]$Tag)
    $n = [System.Text.Encoding]::ASCII.GetBytes($Needle)
    $nlen = $n.Length
    $i = 0
    $count = 0
    while ($i -le ($Hay.Length - $nlen)) {
        $match = $true
        for ($k = 0; $k -lt $nlen; $k++) {
            if ($Hay[$i + $k] -ne $n[$k]) { $match = $false; break }
        }
        if ($match) {
            $start = [Math]::Max(0, $i - 12)
            $endRaw = [Math]::Min($Hay.Length - 1, $i + $nlen + 32)
            $ctx = -join ($Hay[$start..$endRaw] | ForEach-Object {
                if ($_ -ge 32 -and $_ -lt 127) { [char]$_ } else { '.' }
            })
            Write-Host ("[{0}] 0x{1:X}  {2}" -f $Tag, $i, $ctx)
            $count++
            $i += $nlen
        } else {
            $i++
        }
    }
    Write-Host ("[{0}] total: {1}" -f $Tag, $count)
}

$needles = @(
    'Machine_code',
    'jiqima',
    'jqm',
    'PhysicalAddress',
    'AdapterName',
    'Description',
    'mac_address',
    'MAC=',
    'banben',
    'global_type',
    'secret',
    '43.137.17.57',
    'register.php',
    'zhuce.php',
    'Mozilla/4.0',
    '/zuixin_',
    '/zhanghao_',
    'wb__',
    '_register',
    'MacAddr',
    'GUID',
    'Volume'
)

foreach ($s in $needles) {
    Find-AsciiAll -Hay $bytes -Needle $s -Tag $s
    Write-Host ''
}
