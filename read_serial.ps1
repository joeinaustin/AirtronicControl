$sp = New-Object System.IO.Ports.SerialPort COM18,115200
$sp.ReadTimeout = 400
$sp.Open()
Start-Sleep -Milliseconds 1000
$sw = New-Object System.IO.StringWriter
$end = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $end) {
  if ($sp.BytesToRead -gt 0) {
    $d = $sp.ReadExisting()
    if ($d) { $sw.Write($d) }
  }
  Start-Sleep -Milliseconds 100
}
$sp.Close()
$sw.ToString()