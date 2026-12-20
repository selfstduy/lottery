[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$ExePath = 'H:\C++_vsc\Printer\AA.exe'

$bytes = [IO.File]::ReadAllBytes($ExePath)

function Find-AllOccurrences {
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
            Write-Host ("[{0}] offset 0x{1:X}" -f $Tag, $i)
            $count++
            $i += $nlen
        } else {
            $i++
        }
    }
    Write-Host ("[{0}] total: {1}" -f $Tag, $count)
}

$encGbk  = [System.Text.Encoding]::GetEncoding('GB2312')
$encUni  = [System.Text.Encoding]::Unicode
$encUtf8 = [System.Text.Encoding]::UTF8

# Build search strings purely from char codes (no literal CJK in the .ps1 source)
$tests = @(
    @{ Name = 'jiqima_buexists'; Codes = @(0x673A, 0x5668, 0x7801, 0x4E0D, 0x5B58, 0x5728) },
    @{ Name = 'jiqima';          Codes = @(0x673A, 0x5668, 0x7801) },
    @{ Name = 'dayinlishi';      Codes = @(0x6253, 0x5370, 0x5386, 0x53F2) },
    @{ Name = 'lishi';           Codes = @(0x5386, 0x53F2) },
    @{ Name = 'kaihaohao';       Codes = @(0x5F00, 0x5956, 0x53F7) },                  # kaijiang
    @{ Name = 'register';        Codes = @(0x6CE8, 0x518C) },                          # zhuce
    @{ Name = 'login';           Codes = @(0x767B, 0x5F55) }                           # denglu
)

foreach ($t in $tests) {
    $sb = New-Object System.Text.StringBuilder
    foreach ($c in $t.Codes) { [void]$sb.Append([char]$c) }
    $txt = $sb.ToString()

    $nGbk  = $encGbk.GetBytes($txt)
    $nUni  = $encUni.GetBytes($txt)
    $nUtf8 = $encUtf8.GetBytes($txt)

    Write-Host ("=== {0} ({1} chars) ===" -f $t.Name, $txt.Length)
    Write-Host ("  GBK:     " + (($nGbk  | ForEach-Object { '{0:X2}' -f $_ }) -join ' '))
    Write-Host ("  UTF16LE: " + (($nUni  | ForEach-Object { '{0:X2}' -f $_ }) -join ' '))
    Write-Host ("  UTF8:    " + (($nUtf8 | ForEach-Object { '{0:X2}' -f $_ }) -join ' '))

    Find-AllOccurrences -Hay $bytes -Needle $nGbk  -Tag ("{0}/GBK"     -f $t.Name)
    Find-AllOccurrences -Hay $bytes -Needle $nUni  -Tag ("{0}/UTF16LE" -f $t.Name)
    Find-AllOccurrences -Hay $bytes -Needle $nUtf8 -Tag ("{0}/UTF8"    -f $t.Name)
    Write-Host ''
}
