$ErrorActionPreference = "Stop"
$path = Join-Path $PSScriptRoot "..\AA.exe"
$fs = [IO.File]::OpenRead($path)
$br = New-Object IO.BinaryReader($fs)
[void]$br.ReadBytes(0x3C)
$fs.Position = 0x3C
$pe = $br.ReadInt32()
$fs.Position = $pe
$sig = $br.ReadUInt32()
if ($sig -ne 0x4550) { throw "bad PE" }
[void]$br.ReadBytes(2) # machine
$numSec = $br.ReadUInt16()
[void]$br.ReadBytes(12)
$sizeOpt = $br.ReadUInt16()
[void]$br.ReadBytes(2) # characteristics
$optStart = $fs.Position
$magic = $br.ReadUInt16()
$isPE32 = ($magic -eq 0x10B)
Write-Host ("PE magic=0x{0:X} sections={1}" -f $magic, $numSec)
if ($isPE32) {
    [void]$br.ReadBytes(26)
    $imageBase = $br.ReadUInt32()
} else {
    [void]$br.ReadBytes(22)
    $imageBase = $br.ReadUInt64()
}
Write-Host ("ImageBase=0x{0:X}" -f $imageBase)
$fs.Position = $optStart + $sizeOpt
$sections = @()
for ($i = 0; $i -lt $numSec; $i++) {
    $nameBytes = $br.ReadBytes(8)
    $name = [Text.Encoding]::ASCII.GetString($nameBytes).Trim([char]0)
    $vsize = $br.ReadUInt32()
    $vaddr = $br.ReadUInt32()
    $rsize = $br.ReadUInt32()
    $raddr = $br.ReadUInt32()
    [void]$br.ReadBytes(16)
    $sections += [pscustomobject]@{Name=$name; VSize=$vsize; VAddr=$vaddr; RSize=$rsize; RAddr=$raddr}
    Write-Host ("{0} VA=0x{1:X8} VS=0x{2:X} RA=0x{3:X8} RS=0x{4:X}" -f $name, $vaddr, $vsize, $raddr, $rsize)
}
function FileToVa([int]$fileOff) {
    foreach ($s in $sections) {
        if ($fileOff -ge $s.RAddr -and $fileOff -lt ($s.RAddr + $s.RSize)) {
            $va = $imageBase + $s.VAddr + ($fileOff - $s.RAddr)
            return $va
        }
    }
    return 0
}
foreach ($off in @(2479519, 2479615, 2376274, 2377509, 2292494, 2472664)) {
    $va = FileToVa $off
    Write-Host ("file@{0} -> VA 0x{1:X8}" -f $off, $va)
}
$br.Close(); $fs.Close()
