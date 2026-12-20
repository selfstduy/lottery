[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$path = 'H:\C++_vsc\Printer\AA.exe'
$bytes = [IO.File]::ReadAllBytes($path)

# Helper: dump printable runs in a range
function Dump-Region {
    param([byte[]]$Hay, [int]$Start, [int]$Length, [string]$Tag)
    $end = [Math]::Min($Start + $Length, $Hay.Length)
    Write-Host ("=== {0} 0x{1:X}-0x{2:X} ===" -f $Tag, $Start, $end)
    $enc = [System.Text.Encoding]::GetEncoding('GB2312')
    $run = New-Object System.Collections.Generic.List[byte]
    for ($i = $Start; $i -lt $end; $i++) {
        $b = $Hay[$i]
        if (($b -ge 32 -and $b -lt 127) -or ($b -ge 0x80)) {
            $run.Add($b)
        } else {
            if ($run.Count -ge 4) {
                try { Write-Host ("  " + $enc.GetString($run.ToArray())) } catch {}
            }
            $run.Clear()
        }
    }
    if ($run.Count -ge 4) {
        try { Write-Host ("  " + $enc.GetString($run.ToArray())) } catch {}
    }
}

# Around the .php endpoints discovered
Dump-Region -Hay $bytes -Start 0x230400 -Length 0x1100 -Tag 'around update / user-agent'
Dump-Region -Hay $bytes -Start 0x22FC00 -Length 0x600  -Tag 'dayin/print POST'
Dump-Region -Hay $bytes -Start 0x243800 -Length 0x2000 -Tag 'history endpoints'
