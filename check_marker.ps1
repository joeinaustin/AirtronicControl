param(
    [string]$Command = "KILOVER",
    [int]$WaitMs = 20000,
    [string]$Port = "COM18",
    [int]$Baud = 115200
)
$sp = New-Object System.IO.Ports.SerialPort($Port, $Baud)
$sp.Parity = [System.IO.Ports.Parity]::None
$sp.StopBits = [System.IO.Ports.StopBits]::One
$sp.Handshake = [System.IO.Ports.Handshake]::None
$sp.DtrEnable = $true
$sp.RtsEnable = $false
$sp.ReadTimeout = 100
$sp.WriteTimeout = 2000
$sp.Open()
Start-Sleep -Milliseconds 2500
$sp.DtrEnable = $false
Start-Sleep -Milliseconds 300
$sp.DtrEnable = $true
Start-Sleep -Milliseconds 500
$sp.DtrEnable = $false
Start-Sleep -Milliseconds 1500
$out = New-Object System.Collections.Generic.List[string]
$deadline = (Get-Date).AddMilliseconds($WaitMs)
while ($sp.BytesToRead -gt 0) { [void]$sp.ReadExisting() }
try { $sp.WriteLine($Command) } catch {}
while ((Get-Date) -lt $deadline) {
    if ($sp.BytesToRead -gt 0) {
        $chunk = $sp.ReadExisting()
        if ($chunk) { $out.Add($chunk) }
    }
    Start-Sleep -Milliseconds 100
}
$sp.Close()
$text = $out -join ""
$lines = $text -split "`r?`n"
$interesting = $lines | Where-Object { $_ -notmatch 'FOREIGN' }
$interesting | Select-Object -First 60
