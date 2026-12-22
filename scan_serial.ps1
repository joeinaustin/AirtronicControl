# Scan COM17 and COM18 for ESP32 serial output
foreach ($com in @("COM17","COM18")) {
    Write-Host "=== Testing $com ==="
    try {
        $port = New-Object System.IO.Ports.SerialPort $com,115200,None,8,One
        $port.ReadTimeout = 2000
        $port.DtrEnable = $false
        $port.RtsEnable = $false
        $port.Open()
        # DTR reset
        $port.DtrEnable = $true
        Start-Sleep -Milliseconds 200
        $port.DtrEnable = $false
        Start-Sleep -Seconds 2
        $out = ""
        while ($port.BytesToRead -gt 0) {
            $out += $port.ReadExisting()
            Start-Sleep -Milliseconds 200
        }
        if ($out) { Write-Host ("BOOT: [" + $out + "]" ) } else { Write-Host "BOOT: (empty)" }
        
        $port.WriteLine("KILOVER")
        Start-Sleep -Seconds 2
        $resp = ""
        while ($port.BytesToRead -gt 0) {
            $resp += $port.ReadExisting()
            Start-Sleep -Milliseconds 200
        }
        if ($resp) { Write-Host ("RESP: [" + $resp + "]" ) } else { Write-Host "RESP: (empty)" }
        $port.Close()
    } catch {
        $err = $_.Exception.Message
Write-Host ("ERROR on ${com}: " + $err)
    }
}
