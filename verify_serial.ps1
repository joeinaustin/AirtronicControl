$port = New-Object System.IO.Ports.SerialPort "COM18",115200,None,8,One
$port.ReadTimeout = 100
$port.Open()
while ($true) {
    try {
        while ($port.BytesToRead -gt 0) {
            $line = $port.ReadExisting()
            if ($line) { Write-Host -NoNewline $line }
        }
    } catch {}
    Start-Sleep -Milliseconds 50
}
