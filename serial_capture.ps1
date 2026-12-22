param(
    [string]$Commands = "DEBUG ON`nSTATUS`n",
    [int]$WaitMs = 12000,
    [string]$Port = "COM18",
    [int]$Baud = 115200
)
$sp = [System.IO.Ports.SerialPort]::new($Port, $Baud)
$sp.Parity = [System.IO.Ports.Parity]::None
$sp.StopBits = [System.IO.Ports.StopBits]::One
$sp.Handshake = [System.IO.Ports.Handshake]::None
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadTimeout = 100
$sp.WriteTimeout = 1000
$sp.Open()
Start-Sleep -Milliseconds 800
# force ESP32 reset via DTR/RTS toggle (many ESP32 boards)
try { $sp.DtrEnable = $true; Start-Sleep -Milliseconds 150; $sp.DtrEnable = $false; Start-Sleep -Milliseconds 300 } catch {}
$out = New-Object System.Collections.Generic.List[string]
$deadline = (Get-Date).AddMilliseconds($WaitMs)
# drain first
while ($sp.BytesToRead -gt 0) { [void]$sp.ReadExisting() }
$cmdLines = $Commands -split "`n"
foreach ($c in $cmdLines) {
    if ([string]::IsNullOrWhiteSpace($c)) { continue }
    try { $sp.WriteLine($c) } catch {}
    Start-Sleep -Milliseconds 1200
}
while ((Get-Date) -lt $deadline) {
    if ($sp.BytesToRead -gt 0) {
        $chunk = $sp.ReadExisting()
        if ($chunk) { $out.Add($chunk) }
    }
    Start-Sleep -Milliseconds 100
}
$sp.Close()
$out -join ""