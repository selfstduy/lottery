[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\AA.exe'
$bytes = [IO.File]::ReadAllBytes($path)

function Find-Bytes {
    param([byte[]]$Hay, [byte[]]$Needle, [string]$Tag)
    $nlen = $Needle.Length
    if ($nlen -eq 0) { return }
    $count = 0
    $i = 0
    while ($i -le ($Hay.Length - $nlen)) {
        $match = $true
        for ($k = 0; $k -lt $nlen; $k++) {
            if ($Hay[$i + $k] -ne $Needle[$k]) { $match = $false; break }
        }
        if ($match) {
            # Show 32 byte context as ascii
            $start = [Math]::Max(0, $i - 8)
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

$asciiNeedles = @(
    'GetAdaptersInfo',
    'GetMacAddress',
    'NetbiosSendBufferSize',
    'Netbios',
    'GetVolumeInformation',
    'http://',
    'https://',
    '.php',
    '.asp',
    '.com/',
    'machine',
    'mac=',
    'jiqi',
    'reg=',
    'check',
    'GetAdapter',
    'jqm=',
    'Md5',
    'MD5',
    'POST ',
    'GET ',
    'User-Agent'
)

foreach ($s in $asciiNeedles) {
    $n = [System.Text.Encoding]::ASCII.GetBytes($s)
    Find-Bytes -Hay $bytes -Needle $n -Tag ("ascii:" + $s)
    Write-Host ''
}
