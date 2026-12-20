[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\AA.exe'
$bytes = [IO.File]::ReadAllBytes($path)

function Get-U16 { param($a, $o) [BitConverter]::ToUInt16($a, $o) }
function Get-U32 { param($a, $o) [BitConverter]::ToUInt32($a, $o) }

$peOff = Get-U32 $bytes 0x3C
Write-Host ("PE offset: 0x{0:X}" -f $peOff)
$numSec = Get-U16 $bytes ($peOff + 6)
$optHdrSize = Get-U16 $bytes ($peOff + 20)
$optHdr = $peOff + 24
$magic = Get-U16 $bytes $optHdr
Write-Host ("OptHdr magic: 0x{0:X} ({1})" -f $magic, $(if ($magic -eq 0x10b) { 'PE32' } else { 'PE32+' }))
Write-Host ("Sections: {0}" -f $numSec)

$secTable = $optHdr + $optHdrSize
Write-Host '== Sections =='
for ($i = 0; $i -lt $numSec; $i++) {
    $off = $secTable + $i * 40
    $name = [System.Text.Encoding]::ASCII.GetString($bytes, $off, 8).TrimEnd([char]0)
    $vsize = Get-U32 $bytes ($off + 8)
    $vaddr = Get-U32 $bytes ($off + 12)
    $rsize = Get-U32 $bytes ($off + 16)
    $raddr = Get-U32 $bytes ($off + 20)
    $chars = Get-U32 $bytes ($off + 36)
    Write-Host ("  {0,-8} VA=0x{1:X8} VS=0x{2:X8} RA=0x{3:X8} RS=0x{4:X8} chars=0x{5:X8}" -f $name, $vaddr, $vsize, $raddr, $rsize, $chars)
}

# Imports DataDirectory[1]
$ddBase = $optHdr + $(if ($magic -eq 0x10b) { 96 } else { 112 })
$impRva = Get-U32 $bytes ($ddBase + 8)
$impSize = Get-U32 $bytes ($ddBase + 12)
Write-Host ("Imports RVA=0x{0:X} Size=0x{1:X}" -f $impRva, $impSize)

# Helper rva->raw
function RvaToRaw {
    param($rva)
    for ($i = 0; $i -lt $numSec; $i++) {
        $off = $secTable + $i * 40
        $vsize = Get-U32 $bytes ($off + 8)
        $vaddr = Get-U32 $bytes ($off + 12)
        $rsize = Get-U32 $bytes ($off + 16)
        $raddr = Get-U32 $bytes ($off + 20)
        if ($rva -ge $vaddr -and $rva -lt ($vaddr + [Math]::Max($vsize, $rsize))) {
            return $rva - $vaddr + $raddr
        }
    }
    return -1
}

$impRaw = RvaToRaw $impRva
Write-Host ("Imports RAW=0x{0:X}" -f $impRaw)

Write-Host '== Imported DLLs =='
$o = $impRaw
while ($true) {
    $oft  = Get-U32 $bytes $o
    $tds  = Get-U32 $bytes ($o + 4)
    $fwd  = Get-U32 $bytes ($o + 8)
    $name = Get-U32 $bytes ($o + 12)
    $ft   = Get-U32 $bytes ($o + 16)
    if ($oft -eq 0 -and $name -eq 0 -and $ft -eq 0) { break }
    $nameRaw = RvaToRaw $name
    if ($nameRaw -lt 0) { break }
    $end = $nameRaw
    while ($end -lt $bytes.Length -and $bytes[$end] -ne 0) { $end++ }
    $dllName = [System.Text.Encoding]::ASCII.GetString($bytes, $nameRaw, $end - $nameRaw)
    Write-Host ("  {0}" -f $dllName)
    $o += 20
}
