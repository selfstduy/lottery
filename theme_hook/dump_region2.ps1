[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\AA.exe'
$bytes = [IO.File]::ReadAllBytes($path)

function Dump-Region {
    param([byte[]]$Hay, [int]$Start, [int]$Length, [string]$Tag)
    $end = [Math]::Min($Start + $Length, $Hay.Length)
    Write-Host ("=== {0} 0x{1:X}-0x{2:X} ===" -f $Tag, $Start, $end)
    $enc = [System.Text.Encoding]::GetEncoding('GB2312')
    $run = New-Object System.Collections.Generic.List[byte]
    $runStart = 0
    for ($i = $Start; $i -lt $end; $i++) {
        $b = $Hay[$i]
        if (($b -ge 32 -and $b -lt 127) -or ($b -ge 0x80)) {
            if ($run.Count -eq 0) { $runStart = $i }
            $run.Add($b)
        } else {
            if ($run.Count -ge 4) {
                try { Write-Host ("  0x{0:X8}: {1}" -f $runStart, $enc.GetString($run.ToArray())) } catch {}
            }
            $run.Clear()
        }
    }
    if ($run.Count -ge 4) {
        try { Write-Host ("  0x{0:X8}: {1}" -f $runStart, $enc.GetString($run.ToArray())) } catch {}
    }
}

# huoqulishiliebiao.php found at 0x243B98 - dump bigger window before & after
Dump-Region -Hay $bytes -Start 0x243A00 -Length 0x300 -Tag 'huoqulishiliebiao.php region'
# Around the Machine_code area in print endpoint
Dump-Region -Hay $bytes -Start 0x22FC00 -Length 0x600 -Tag 'zuixin_dayin context'
Dump-Region -Hay $bytes -Start 0x22F500 -Length 0x700 -Tag 'before zuixin_dayin'
Dump-Region -Hay $bytes -Start 0x230080 -Length 0x400 -Tag 'after zuixin_dayin'
