[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\data.db'
$bytes = [IO.File]::ReadAllBytes($path)
Write-Host ("Length: {0}" -f $bytes.Length)
$len = [Math]::Min(64, $bytes.Length)
$hex = ($bytes[0..($len-1)] | ForEach-Object { '{0:X2}' -f $_ }) -join ' '
Write-Host ("First {0} bytes hex: {1}" -f $len, $hex)
$ascii = -join ($bytes[0..($len-1)] | ForEach-Object {
    if ($_ -ge 32 -and $_ -lt 127) { [char]$_ } else { '.' }
})
Write-Host ("ASCII head: {0}" -f $ascii)

# If sqlite, dump first 200 chars after offset 0
$tail = -join ($bytes | ForEach-Object {
    if ($_ -ge 32 -and $_ -lt 127) { [char]$_ } else { '.' }
})
$idx = 0
$chunkSize = 256
Write-Host '=== ASCII content (filtered) ==='
$enc = [System.Text.Encoding]::GetEncoding('GB2312')
Write-Host '--- raw ascii printable runs ---'
$run = New-Object System.Collections.Generic.List[byte]
foreach ($b in $bytes) {
    if (($b -ge 32 -and $b -lt 127) -or ($b -ge 0x80)) {
        $run.Add($b)
    } else {
        if ($run.Count -ge 4) {
            try { Write-Host ($enc.GetString($run.ToArray())) } catch {}
        }
        $run.Clear()
    }
}
if ($run.Count -ge 4) {
    try { Write-Host ($enc.GetString($run.ToArray())) } catch {}
}
