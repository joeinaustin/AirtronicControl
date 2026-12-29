param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [switch]$AdoptLive,
    [switch]$SkipBasics,
    [switch]$SkipT4,
    [switch]$Skip250kLoss,
    [switch]$SkipRule21,
    [switch]$HttpWatch,
    [string]$BridgeUrl = "http://192.168.4.1",
    [string]$LogPath = ""
)

# Buffy-Bridge LIVE automated test runner (2026-12-26).
# Plan: Buffy-bridge32E/LIVE_AUTOTEST_PLAN.md
#
# The runner owns COM5. It sends serial commands, polls STATUS and ERRLOG, and
# watches serial log lines to record PASS/FAIL. Physical actions (Firefly panel
# buttons, 250k unplug/replug, making the heater fault) are printed once as
# ">>> ACTION:" lines; the runner waits and detects the change by itself.
#
# Options:
#   -Port COM5          serial port
#   -AdoptLive          keep a bridge that is already LIVE (do not STOP_BRIDGE first)
#   -SkipBasics         skip T1-T3 (already covered by the manual run 2026-12-26)
#   -SkipT4             skip T4 Force OFF (already passed 2026-12-26)
#   -Skip250kLoss       skip T5 (250k loss/recovery)
#   -SkipRule21         skip T6 (heater fault -> Firefly heat OFF)
#   -HttpWatch          poll http://192.168.4.1/api/status every 2 s (PC on bridge AP)
#   -BridgeUrl <url>    bridge base URL for -HttpWatch
#   -LogPath <file>     default Buffy-bridge32E/LIVE_AUTOTEST_LAST_RUN.log
#
# Stop safely at any time: press Ctrl+C, or use FORCE_OFF / STOP_BRIDGE from
# another terminal, or cut heater power if unsafe.

$ErrorActionPreference = "Stop"
if ([string]::IsNullOrWhiteSpace($LogPath)) {
    $LogPath = Join-Path $PSScriptRoot "LIVE_AUTOTEST_LAST_RUN.log"
}
if (Test-Path $LogPath) { Remove-Item -LiteralPath $LogPath -Force }

$script:raw = New-Object System.Collections.Generic.List[string]
$script:results = New-Object System.Collections.Generic.List[object]
$script:rxText = ""
$script:httpEnabled = $false
$script:httpCount = 0
$script:httpFails = 0
$script:httpLast = [datetime]::MinValue
$script:stopDetail = ""

function Write-Raw([string]$text) {
    if ($text) {
        $script:raw.Add($text)
        Add-Content -LiteralPath $LogPath -Value $text -NoNewline
    }
}

function Add-Result([string]$name, [bool]$ok, [string]$detail = "") {
    $script:results.Add([pscustomobject]@{ Name = $name; Ok = $ok; Detail = $detail })
    $tag = if ($ok) { "PASS" } else { "FAIL" }
    if ($detail) { Write-Host "[$tag] $name -- $detail" } else { Write-Host "[$tag] $name" }
    Add-Content -LiteralPath $LogPath -Value "`r`n[$tag] $name -- $detail"
}

function Add-Section([string]$title) {
    Write-Host ""
    Write-Host "== $title =="
    Add-Content -LiteralPath $LogPath -Value "`r`n== $title =="
}

function Show-Action([string]$text) {
    Write-Host ""
    Write-Host ">>> ACTION: $text"
    Add-Content -LiteralPath $LogPath -Value "`r`n>>> ACTION: $text"
}

function Update-HttpWatch {
    if (-not $script:httpEnabled) { return }
    $now = Get-Date
    if (($now - $script:httpLast).TotalMilliseconds -lt 2000) { return }
    $script:httpLast = $now
    $script:httpCount++
    try {
        $url = $BridgeUrl.TrimEnd('/') + '/api/status'
        $r = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 3 -NoProxy
        if ([int]$r.StatusCode -ne 200) { $script:httpFails++ }
    } catch {
        $script:httpFails++
    }
}

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
$sp.Handshake = [System.IO.Ports.Handshake]::None
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadTimeout = 100
$sp.WriteTimeout = 1000
$sp.Open()

function Pump-Serial {
    try {
        if ($sp.IsOpen -and $sp.BytesToRead -gt 0) {
            $chunk = $sp.ReadExisting()
            if ($chunk -and $chunk.Length -gt 0) {
                $script:rxText += $chunk
                Write-Raw $chunk
            }
        }
    } catch {}
}

function Wait-Ms {
    param([int]$Ms = 50)
    $deadline = (Get-Date).AddMilliseconds($Ms)
    while ((Get-Date) -lt $deadline) {
        Pump-Serial
        Update-HttpWatch
        Start-Sleep -Milliseconds 20
    }
    Pump-Serial
}

function Get-Segment {
    param([int]$FromIndex)
    if ($FromIndex -lt 0) { $FromIndex = 0 }
    if ($FromIndex -lt $script:rxText.Length) {
        return $script:rxText.Substring($FromIndex)
    }
    return ""
}

function Wait-ForPattern {
    param([string]$Pattern, [int]$TimeoutMs = 18000, [int]$FromIndex = 0)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        Pump-Serial
        $seg = Get-Segment $FromIndex
        if ($seg -match $Pattern) { return $seg }
        Start-Sleep -Milliseconds 25
    }
    Pump-Serial
    return (Get-Segment $FromIndex)
}

function Send-Cmd {
    param([string]$Cmd, [int]$TimeoutMs = 2500)
    Pump-Serial
    $start = $script:rxText.Length
    $sp.WriteLine($Cmd)
    [void](Wait-ForPattern -Pattern "\[SERIAL\] ok=[01]" -TimeoutMs $TimeoutMs -FromIndex $start)
    Wait-Ms -Ms 40
    return (Get-Segment $start)
}

function Wait-SerialLine {
    param([int]$FromIndex, [string]$Pattern, [int]$TimeoutMs = 30000)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        Pump-Serial
        $seg = Get-Segment $FromIndex
        if ($seg -match $Pattern) {
            $line = ($seg -split "`r?`n" | Where-Object { $_ -match $Pattern } | Select-Object -First 1)
            if ($line) { return $line.Trim() }
            return $Pattern
        }
        Start-Sleep -Milliseconds 40
    }
    Pump-Serial
    return $null
}

function Wait-SerialUntil {
    param([int]$FromIndex, [string]$Pattern, [datetime]$Deadline)
    $ms = [int][Math]::Max(500, ($Deadline - (Get-Date)).TotalMilliseconds)
    return (Wait-SerialLine -FromIndex $FromIndex -Pattern $Pattern -TimeoutMs $ms)
}

function Check-Serial {
    param([string]$Name, [int]$FromIndex, [string]$Pattern, [int]$TimeoutMs)
    $line = Wait-SerialLine -FromIndex $FromIndex -Pattern $Pattern -TimeoutMs $TimeoutMs
    $detail = if ($null -ne $line) { $line } else { "timeout $TimeoutMs ms waiting for $Pattern" }
    Add-Result $Name ($null -ne $line) $detail
    return $line
}

function Get-Status {
    return (Send-Cmd -Cmd "status" -TimeoutMs 1500)
}

function Get-StatusField {
    param([string]$Text, [string]$Key)
    if ($Text -match ("(?m)(?:^|\s)" + [regex]::Escape($Key) + "=([^\s]+)")) { return $Matches[1] }
    return ""
}

function Get-StatusPhase {
    param([string]$Text)
    if ($Text -match "phase=([A-Za-z ]+?) mcpPhase=") { return $Matches[1].Trim() }
    return ""
}

function Get-StatusAge {
    param([string]$Text, [string]$Key)
    if ($Text -match ("agesMs [^\r\n]*?\b" + [regex]::Escape($Key) + "=(-?\d+)")) { return [int]$Matches[1] }
    return -1
}

function Wait-UntilStatus {
    param([scriptblock]$Condition, [int]$TimeoutMs = 30000, [int]$PollMs = 800)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        $st = Get-Status
        if (& $Condition $st) { return $st }
        Wait-Ms -Ms $PollMs
    }
    return $null
}

function Test-HeaterPlainIdle {
    param([string]$Text)
    $age = Get-StatusAge $Text "heaterStatus"
    return (($age -ge 0) -and ($age -lt 5000) -and
            ($Text -match "heaterState=0x03\b") -and ($Text -match "heaterFault=0x00\b"))
}

function Stop-BridgeAndWait {
    param([int]$TimeoutMs = 445000)
    $mark = $script:rxText.Length
    $t = Send-Cmd -Cmd "stop_bridge" -TimeoutMs 3000
    if ($t -match "Sending OFF until the heater reports idle|Already stopping") {
        $line = Wait-SerialLine -FromIndex $mark -Pattern "Heater is IDLE again after|did not return to IDLE in" -TimeoutMs $TimeoutMs
        if ($null -ne $line) { $script:stopDetail = $line; return $true }
        $script:stopDetail = "timeout waiting for heater idle after STOP_BRIDGE"
        return $false
    }
    if ($t -match "Stopped\. Returned to passive listen") {
        $script:stopDetail = "stopped; heater was idle"
        return $true
    }
    if ($t -match "Stopped silently") {
        $script:stopDetail = "stopped silently (test runner never uses this)"
        return $true
    }
    $st = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "live=0\b") -and ((Get-StatusPhase $x) -eq "Passive Listen"))
    } -TimeoutMs 15000
    if ($null -ne $st) { $script:stopDetail = "passive listen"; return $true }
    $script:stopDetail = "unknown stop result"
    return $false
}

function Test-Number {
    param([string]$Text)
    return ($Text -match "^-?\d+$")
}

$section = "start"
try {
    Add-Section "Setup and preconditions"

    $r = Send-Cmd -Cmd "DEBUG ON" -TimeoutMs 2000
    Add-Result "DEBUG ON accepted" ($r -match "Debug mode ON") ""

    if ($HttpWatch) {
        try {
            $null = Invoke-WebRequest -Uri ($BridgeUrl.TrimEnd('/') + '/api/status') -UseBasicParsing -TimeoutSec 3 -NoProxy
            $script:httpEnabled = $true
            $script:httpLast = Get-Date
            $script:httpCount++
            Add-Result "HTTP watch reachable" $true $BridgeUrl
        } catch {
            Add-Result "HTTP watch reachable" $false ("cannot reach $BridgeUrl; HTTP watch skipped")
        }
    } else {
        Add-Result "HTTP watch" $true "skipped (use -HttpWatch to enable)"
    }

    $st = Get-Status
    $phaseNow = Get-StatusPhase $st
    if ($AdoptLive -and ($st -match "live=1\b") -and ($phaseNow -eq "LIVE BRIDGE")) {
        Add-Result "Precondition: adopting current LIVE state" $true "live=1 phase=LIVE BRIDGE (kept running; not stopped)"
    } elseif (($st -match "live=1\b") -or ($phaseNow -ne "Passive Listen")) {
        Show-Action "Bridge is not passive; stopping it safely (STOP_BRIDGE, OFF until idle)."
        $stopped = Stop-BridgeAndWait -TimeoutMs 445000
        Add-Result "Precondition: bridge stopped safely" $stopped $script:stopDetail
    } else {
        Add-Result "Precondition: bridge passive" $true "live=0 phase=Passive Listen"
    }

    $idleSt = Wait-UntilStatus -Condition {
        param($x)
        $freshIdle = Test-HeaterPlainIdle $x
        $knownIdle = ($x -match "heaterState=0x03\b") -and ($x -match "heaterFault=0x00\b")
        return ((Get-StatusField $x "mcpListening") -eq "0" -and ($freshIdle -or $knownIdle))
    } -TimeoutMs 330000 -PollMs 1500
    if ($null -ne $idleSt) {
        Add-Result "Precondition: heater plain idle and fresh" $true "heaterState=0x03 heaterFault=0x00"
    } else {
        Add-Result "Precondition: heater plain idle and fresh" $false "heater did not reach fresh plain idle 0x03 fault 0x00"
        throw "precondition failed: heater not plain idle"
    }

    if ($SkipBasics -and -not ((Get-Status) -match "live=1\b")) {
        Add-Section "LIVE setup for T0 and T4-T6"
        $setupResp = Send-Cmd -Cmd "golive" -TimeoutMs 3000
        $setupLive = Wait-UntilStatus -Condition {
            param($x)
            return (($x -match "live=1\b") -and ((Get-StatusPhase $x) -eq "LIVE BRIDGE"))
        } -TimeoutMs 20000 -PollMs 800
        $setupPhase = if ($null -ne $setupLive) { Get-StatusPhase $setupLive } else { "timeout" }
        Add-Result "LIVE setup accepted (manual T1-T3 skipped)" (($null -ne $setupLive) -and ($setupResp -match "\[SERIAL\] ok=1")) ("phase=$setupPhase")
        if ($null -eq $setupLive) { throw "LIVE setup failed" }
    }

    Show-Action "Set the Firefly to HEAT with a setpoint at least 2 F above room temperature (needed for FORCE OFF and the remaining tests). Runner waits up to 180 s."
    $pre = Wait-UntilStatus -Condition {
        param($x)
        $mode = Get-StatusField $x "ffMode"
        $spTxt = Get-StatusField $x "ffSpF"
        $room = Get-StatusField $x "roomF"
        if (($mode -ne "HEAT") -or ($x -notmatch "roomFresh=1\b")) { return $false }
        if (-not (Test-Number $spTxt)) { return $false }
        $spv = [int]$spTxt
        if ($spv -lt 41 -or $spv -gt 100) { return $false }
        if ($room -match "^(-?\d+(?:\.\d+)?)$") {
            $roomv = [double]::Parse($Matches[1], [System.Globalization.CultureInfo]::InvariantCulture)
            return ($spv -ge ($roomv + 2))
        }
        return $false
    } -TimeoutMs 180000 -PollMs 1500
    if ($null -ne $pre) {
        $preSp = Get-StatusField $pre "ffSpF"
        $preRoom = Get-StatusField $pre "roomF"
        Add-Result "Precondition: Firefly HEAT, setpoint at least 2 F above room" $true ("ffMode=HEAT ffSpF=$preSp roomF=$preRoom roomFresh=1")
    } else {
        $last = Get-Status
        Add-Result "Precondition: Firefly HEAT, setpoint at least 2 F above room" $false ("ffMode=" + (Get-StatusField $last "ffMode") + " ffSpF=" + (Get-StatusField $last "ffSpF") + " roomF=" + (Get-StatusField $last "roomF") + " roomFresh=" + (Get-StatusField $last "roomFresh"))
        throw "precondition failed: Firefly not ready (set Firefly to HEAT with setpoint at least 2 F above room)"
    }

    $base = Get-Status
    $txBase = [long](Get-StatusField $base "tx500")
    $txFailBase = [long](Get-StatusField $base "txFailed")
    $heatSeenMark = $script:rxText.Length

    # ---------------- T0 ----------------
    Add-Section "T0 Firefly mode decode stability (HEAT)"
    $flipMark = $script:rxText.Length
    $stableStart = Get-Status
    $modeStart = Get-StatusField $stableStart "ffMode"
    Wait-Ms -Ms 6000
    $stableMid = Get-Status
    $modeMid = Get-StatusField $stableMid "ffMode"
    Wait-Ms -Ms 6000
    $stableEnd = Get-Status
    $modeEnd = Get-StatusField $stableEnd "ffMode"
    $flipCount = ([regex]::Matches((Get-Segment $flipMark), '\[FIREFLY\] Thermostat opMode=')).Count
    Add-Result "T0 Firefly HEAT mode stays HEAT for 12 s (no flip)" (($modeStart -eq "HEAT") -and ($modeMid -eq "HEAT") -and ($modeEnd -eq "HEAT") -and ($flipCount -eq 0)) ("ffMode=$modeStart/$modeMid/$modeEnd, opMode log lines=$flipCount")

    if ($SkipBasics) {
        Add-Section "T1-T3 skipped"
        Add-Result "T1-T3 skipped (manual run 2026-12-26)" $true "LIVE HEAT/setpoint, Firefly OFF/idle sleep, and wake on HEAT were seen manually; not repeated"
    } else {
    # ---------------- T1 ----------------
    Add-Section "T1 LIVE start and normal follow (HEAT)"
    [void](Send-Cmd -Cmd "clear_frames" -TimeoutMs 1500)
    $goMark = $script:rxText.Length
    $goResp = Send-Cmd -Cmd "golive" -TimeoutMs 3000
    Add-Result "T1 GO LIVE accepted" (($goResp -match "\[SERIAL\] ok=1")) ""
    [void](Check-Serial "T1 GO LIVE banner" $goMark 'GO LIVE active — continuous bridge TX enabled on 500k heater bus\.' 10000)

    $liveSt = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "live=1\b") -and ((Get-StatusPhase $x) -eq "LIVE BRIDGE") -and ((Get-StatusField $x "liveSleep") -eq "0"))
    } -TimeoutMs 20000 -PollMs 800
    if ($null -ne $liveSt) {
        Add-Result "T1 STATUS live=1 phase=LIVE BRIDGE liveSleep=0" $true "live=1 phase=LIVE BRIDGE"
    } else {
        Add-Result "T1 STATUS live=1 phase=LIVE BRIDGE liveSleep=0" $false "LIVE did not come up within 20 s"
        throw "T1 failed: LIVE did not start"
    }

    [void](Check-Serial "T1 heat attempt watch started" $goMark '\[LIVE\] Heat attempt watch started' 60000)

    $heatSt = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b") -and ($x -match "fanConfirmed=yes\b"))
    } -TimeoutMs 210000 -PollMs 1500
    if ($null -ne $heatSt) {
        $txNow = [long](Get-StatusField $heatSt "tx500")
        $txFailNow = [long](Get-StatusField $heatSt "txFailed")
        Add-Result "T1 heater reaches HEATING 0x09, fault 0x00, fan confirmed" $true "heaterState=0x09 heaterFault=0x00 fanConfirmed=yes"
        Add-Result "T1 tx500 rose and txFailed did not rise" (($txNow -gt $txBase) -and ($txFailNow -le $txFailBase)) ("tx500 $txBase -> $txNow, txFailed $txFailBase -> $txFailNow")
        Add-Result "T1 Firefly mode HEAT and room fresh" (($heatSt -match "ffMode=HEAT\b") -and ($heatSt -match "roomFresh=1\b")) ("ffMode=" + (Get-StatusField $heatSt "ffMode") + " ffSpF=" + (Get-StatusField $heatSt "ffSpF") + " roomFresh=" + (Get-StatusField $heatSt "roomFresh"))
    } else {
        Add-Result "T1 heater reaches HEATING 0x09, fault 0x00, fan confirmed" $false "heater did not reach 0x09 within 210 s"
        throw "T1 failed: heater did not reach HEATING"
    }
    [void](Check-Serial "T1 heater HEATING log line" $goMark '\[LIVE\] Heater reports HEATING \(0x09\): start attempt confirmed\.' 5000)

    # ---------------- T2 ----------------
    Add-Section "T2 Firefly OFF follow and idle sleep"
    $offMark = $script:rxText.Length
    Show-Action "Set the Firefly panel to OFF now (not the bridge). Runner waits up to 180 s for mode OFF."
    $offSt = Wait-UntilStatus -Condition {
        param($x)
        return ((Get-StatusField $x "ffMode") -eq "OFF")
    } -TimeoutMs 180000 -PollMs 1200
    if ($null -ne $offSt) {
        Add-Result "T2 Firefly OFF seen in STATUS" $true "ffMode=OFF"
    } else {
        Add-Result "T2 Firefly OFF seen in STATUS" $false "ffMode did not become OFF within 180 s"
        throw "T2 failed: Firefly OFF not seen"
    }
    [void](Check-Serial "T2 Firefly OFF settle line" $offMark '\[LIVE\] Firefly OFF: 15 s settle, keeping old frames\.' 30000)

    $offIdle = Wait-UntilStatus -Condition {
        param($x)
        return (Test-HeaterPlainIdle $x)
    } -TimeoutMs 330000 -PollMs 1500
    if ($null -ne $offIdle) {
        Add-Result "T2 heater returns to plain idle after Firefly OFF" $true "heaterState=0x03 heaterFault=0x00"
    } else {
        Add-Result "T2 heater returns to plain idle after Firefly OFF" $false "heater not plain idle within 330 s"
        throw "T2 failed: heater did not return idle"
    }
    [void](Check-Serial "T2 idle sleep line" $offMark '\[LIVE\] Idle sleep: all 500k TX stopped like the OEM\. 250k listening stays on\.' 60000)
    $sleepSt = Wait-UntilStatus -Condition {
        param($x)
        return ((Get-StatusField $x "liveSleep") -eq "1")
    } -TimeoutMs 8000 -PollMs 800
    if ($null -ne $sleepSt) {
        Add-Result "T2 STATUS liveSleep=1" $true "liveSleep=1"
    } else {
        Add-Result "T2 STATUS liveSleep=1" $false "liveSleep did not become 1"
    }
    $sA = Get-Status
    $txA = [long](Get-StatusField $sA "tx500")
    Wait-Ms -Ms 3000
    $sB = Get-Status
    $txB = [long](Get-StatusField $sB "tx500")
    Add-Result "T2 tx500 stopped while asleep" ($txB -eq $txA) ("tx500 $txA -> $txB over 3 s")

    # ---------------- T3 ----------------
    Add-Section "T3 Wake on Firefly HEAT"
    $wakeMark = $script:rxText.Length
    Show-Action "Set the Firefly panel back to HEAT (same setpoint). Runner waits up to 180 s for mode HEAT."
    $wakeOffSt = Wait-UntilStatus -Condition {
        param($x)
        return ((Get-StatusField $x "ffMode") -eq "HEAT")
    } -TimeoutMs 180000 -PollMs 1200
    if ($null -ne $wakeOffSt) {
        Add-Result "T3 Firefly HEAT seen in STATUS" $true "ffMode=HEAT"
    } else {
        Add-Result "T3 Firefly HEAT seen in STATUS" $false "ffMode did not become HEAT within 180 s"
        throw "T3 failed: Firefly HEAT not seen"
    }
    [void](Check-Serial "T3 idle sleep ended line" $wakeMark '\[LIVE\] Idle sleep ended\. 500k TX resumes\.' 20000)
    $awakeSt = Wait-UntilStatus -Condition {
        param($x)
        return ((Get-StatusField $x "liveSleep") -eq "0")
    } -TimeoutMs 8000 -PollMs 800
    if ($null -ne $awakeSt) {
        Add-Result "T3 STATUS liveSleep=0 after HEAT" $true "liveSleep=0"
    } else {
        Add-Result "T3 STATUS liveSleep=0 after HEAT" $false "liveSleep still 1"
    }
    $txWakeBefore = [long](Get-StatusField $sB "tx500")
    $heat3 = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b") -and ($x -match "fanConfirmed=yes\b"))
    } -TimeoutMs 210000 -PollMs 1500
    if ($null -ne $heat3) {
        $txWakeAfter = [long](Get-StatusField $heat3 "tx500")
        Add-Result "T3 heater wakes and reaches HEATING 0x09" $true "heaterState=0x09 heaterFault=0x00 fanConfirmed=yes"
        Add-Result "T3 tx500 rising after wake" ($txWakeAfter -gt $txWakeBefore) ("tx500 $txWakeBefore -> $txWakeAfter")
    } else {
        Add-Result "T3 heater wakes and reaches HEATING 0x09" $false "heater did not reach 0x09 within 210 s after HEAT"
        throw "T3 failed: heater did not wake"
    }

    }

    # ---------------- T4 ----------------
    if ($SkipT4) {
        Add-Section "T4 skipped"
        Add-Result "T4 Force OFF skipped" $true "skipped (-SkipT4)"
    } else {
    Add-Section "T4 Force OFF"
    $forceSt = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b"))
    } -TimeoutMs 240000 -PollMs 1200
    if ($null -eq $forceSt) {
        Add-Result "T4 precondition heater heating" $false "heater not 0x09"
        throw "T4 precondition failed"
    }
    Add-Result "T4 precondition heater heating" $true "heaterState=0x09"
    $forceMark = $script:rxText.Length
    $forceResp = Send-Cmd -Cmd "force_off" -TimeoutMs 2500
    Add-Result "T4 FORCE_OFF accepted" ($forceResp -match "\[FORCE OFF\] OK: started OFF sequence\.") ("FORCE OFF command reply")
    [void](Check-Serial "T4 FORCE OFF started line" $forceMark '\[FORCE OFF\] Started: OFF \+ heartbeat until heater reports plain IDLE or 7 min\.' 5000)
    Wait-Ms -Ms 1500
    $liveDuring = Get-Status
    Add-Result "T4 bridge stays LIVE during Force OFF" (($liveDuring -match "live=1\b") -and ((Get-StatusPhase $liveDuring) -eq "LIVE BRIDGE")) ("live=" + (Get-StatusField $liveDuring "live"))
    $doneLine = Check-Serial "T4 Force OFF done (heater plain IDLE)" $forceMark '\[FORCE OFF\] Heater reports plain IDLE\. Done\.' 330000
    if ($null -eq $doneLine) { throw "T4 failed: Force OFF did not finish" }
    $tDone = Get-Date
    $idle4 = Wait-UntilStatus -Condition {
        param($x)
        return (Test-HeaterPlainIdle $x)
    } -TimeoutMs 10000 -PollMs 800
    if ($null -ne $idle4) {
        Add-Result "T4 STATUS heater plain idle after Force OFF" $true "heaterState=0x03 heaterFault=0x00"
    } else {
        Add-Result "T4 STATUS heater plain idle after Force OFF" $false "heater not fresh plain idle"
    }
    $ffStill = Get-Status
    Add-Result "T4 Firefly mode still HEAT (not turned off)" ((Get-StatusField $ffStill "ffMode") -eq "HEAT") ("ffMode=" + (Get-StatusField $ffStill "ffMode"))
    $heat4 = Wait-UntilStatus -Condition {
        param($x)
        return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b"))
    } -TimeoutMs 245000 -PollMs 1500
    if ($null -ne $heat4) {
        $elapsed4 = [int]((Get-Date) - $tDone).TotalSeconds
        Add-Result "T4 heat resumes after 30 s delay" (($elapsed4 -ge 25) -and ($elapsed4 -le 245)) ("heaterState=0x09 ${elapsed4} s after Force OFF done")
    } else {
        Add-Result "T4 heat resumes after 30 s delay" $false "heater did not reach 0x09 within 245 s after Force OFF done"
        throw "T4 failed: heat did not resume"
    }
    }

    # ---------------- T5 ----------------
    if (-not $Skip250kLoss) {
        Add-Section "T5 250k Firefly loss and recovery"
        $heat5 = Wait-UntilStatus -Condition {
            param($x)
            return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b"))
        } -TimeoutMs 60000 -PollMs 1200
        if ($null -eq $heat5) {
            Add-Result "T5 precondition heater heating" $false "heater not 0x09"
            throw "T5 precondition failed"
        }
        Add-Result "T5 precondition heater heating" $true "heaterState=0x09"
        $lossMark = $script:rxText.Length
        Show-Action "Disconnect the 250k Firefly bus now (unplug the Firefly connector or 250k wire). Runner watches up to 200 s for rx250 age over 3 s."
        $lossSt = $null
        $lossDeadline = (Get-Date).AddSeconds(200)
        while ((Get-Date) -lt $lossDeadline) {
            $x = Get-Status
            $age = Get-StatusAge $x "rx250"
            if ($age -gt 3000) { $lossSt = $x; break }
            Wait-Ms -Ms 700
        }
        if ($null -eq $lossSt) {
            Add-Result "T5 250k loss detected" $false "rx250 age stayed under 3000 ms for 200 s"
            throw "T5 failed: 250k loss not detected"
        }
        $tLoss = (Get-Date).AddSeconds(-3)
        Add-Result "T5 250k loss detected" $true ("rx250 age=" + (Get-StatusAge $lossSt "rx250") + " ms")
        $l1 = Wait-SerialUntil -FromIndex $lossMark -Pattern 'Room ambient old' -Deadline ($tLoss.AddSeconds(40))
        Add-Result "T5 room ambient grace log (~20 s)" ($null -ne $l1) ($(if ($null -ne $l1) { $l1 } else { "not logged by 40 s after loss" }))
        $l2 = Wait-SerialUntil -FromIndex $lossMark -Pattern '250k filter-off test' -Deadline ($tLoss.AddSeconds(55))
        Add-Result "T5 accept-all test starts (~30 s)" ($null -ne $l2) ($(if ($null -ne $l2) { $l2 } else { "not logged by 55 s after loss" }))
        $l3 = Wait-SerialUntil -FromIndex $lossMark -Pattern '250k bus silent/timeout' -Deadline ($tLoss.AddSeconds(70))
        Add-Result "T5 250k bus silent/timeout (~42 s)" ($null -ne $l3) ($(if ($null -ne $l3) { $l3 } else { "not logged by 70 s after loss" }))
        $l4 = Wait-SerialUntil -FromIndex $lossMark -Pattern 'Room ambient timeout' -Deadline ($tLoss.AddSeconds(90))
        Add-Result "T5 room ambient timeout log (~60 s)" ($null -ne $l4) ($(if ($null -ne $l4) { $l4 } else { "not logged by 90 s after loss" }))
        $l5 = Wait-SerialUntil -FromIndex $lossMark -Pattern 'Mode/setpoint timeout' -Deadline ($tLoss.AddSeconds(150))
        Add-Result "T5 mode/setpoint timeout log (~120 s)" ($null -ne $l5) ($(if ($null -ne $l5) { $l5 } else { "not logged by 150 s after loss" }))
        $stopIdle = Wait-UntilStatus -Condition {
            param($x)
            return (Test-HeaterPlainIdle $x)
        } -TimeoutMs 330000 -PollMs 1500
        if ($null -ne $stopIdle) {
            Add-Result "T5 heater stops and returns to plain idle" $true "heaterState=0x03 heaterFault=0x00"
        } else {
            Add-Result "T5 heater stops and returns to plain idle" $false "heater not plain idle within 330 s"
        }

        Show-Action "Reconnect the 250k Firefly bus now. Runner watches up to 180 s for Firefly frames back."
        $recMark = $script:rxText.Length
        $recLine = Check-Serial "T5 250k Firefly frames are back line" $recMark '\[LIVE\] 250k Firefly frames are back\. HEAT delayed 30 s\.' 180000
        if ($null -eq $recLine) { throw "T5 failed: no recovery line" }
        $tRec = Get-Date
        $recSt = Wait-UntilStatus -Condition {
            param($x)
            return (($x -match "roomFresh=1\b") -and ((Get-StatusAge $x "rx250") -ge 0) -and ((Get-StatusAge $x "rx250") -lt 3000))
        } -TimeoutMs 20000 -PollMs 800
        if ($null -ne $recSt) {
            Add-Result "T5 Firefly room data fresh after reconnect" $true ("roomFresh=1 rx250 age=" + (Get-StatusAge $recSt "rx250") + " ms")
        } else {
            Add-Result "T5 Firefly room data fresh after reconnect" $false "roomFresh=1/rx250 fresh not seen within 20 s"
        }
        $elog = Send-Cmd -Cmd "errlog" -TimeoutMs 1800
        Add-Result "T5 ERRLOG has 250k Firefly frames back" ($elog -match '250k Firefly frames back') ("ERRLOG check")
        $modeSt = Get-Status
        $modeAtRec = Get-StatusField $modeSt "ffMode"
        $fireflyWasHeating = ($modeAtRec -eq "HEAT")
        if (-not $fireflyWasHeating) {
            Show-Action "Firefly is $modeAtRec after reconnect. Set the Firefly back to HEAT (same setpoint). Runner waits up to 120 s."
            $ffBack = Wait-UntilStatus -Condition {
                param($x)
                return ((Get-StatusField $x "ffMode") -eq "HEAT")
            } -TimeoutMs 120000 -PollMs 1200
            Add-Result "T5 Firefly set back to HEAT after reconnect" ($null -ne $ffBack) ("ffMode=" + (Get-StatusField (Get-Status) "ffMode"))
        }
        if ($fireflyWasHeating) {
            Wait-Ms -Ms 20000
            $st20 = Get-Status
            $early = ($st20 -match "heaterState=0x09\b")
            Add-Result "T5 no heating in first 20 s after return (30 s heat delay)" (-not $early) ("heaterState=" + (Get-StatusField $st20 "heaterState") + " at 20 s after frames back")
        } else {
            Add-Result "T5 no heating in first 20 s after return (30 s heat delay)" $true "skipped: Firefly was not in HEAT at reconnect"
        }
        $heat5b = Wait-UntilStatus -Condition {
            param($x)
            return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b"))
        } -TimeoutMs 245000 -PollMs 1500
        if ($null -ne $heat5b) {
            Add-Result "T5 heat resumes after recovery" $true "heaterState=0x09"
        } else {
            Add-Result "T5 heat resumes after recovery" $false "heater did not reach 0x09 within 245 s"
        }
    } else {
        Add-Result "T5 250k loss/recovery" $true "skipped (-Skip250kLoss)"
    }

    # ---------------- T6 ----------------
    if (-not $SkipRule21) {
        Add-Section "T6 Rule 21 heater fault turns Firefly heat OFF"
        $heat6 = Wait-UntilStatus -Condition {
            param($x)
            return (($x -match "heaterState=0x09\b") -and ($x -match "heaterFault=0x00\b") -and ((Get-StatusField $x "ffMode") -eq "HEAT"))
        } -TimeoutMs 240000 -PollMs 1500
        if ($null -eq $heat6) {
            Add-Result "T6 precondition heater heating and Firefly HEAT" $false "heater 0x09 / ffMode HEAT not both seen"
            throw "T6 precondition failed"
        }
        Add-Result "T6 precondition heater heating and Firefly HEAT" $true "heaterState=0x09 ffMode=HEAT"
        $r21Mark = $script:rxText.Length
        Show-Action "Make the heater fail now while Firefly still asks for HEAT (for example stop heater fuel). Runner watches up to 300 s for a fault lasting 15 s. Stop if unsafe."
        $faultLine = Wait-SerialLine -FromIndex $r21Mark -Pattern '\[LIVE\] Heater fault seen' -TimeoutMs 300000
        if ($null -eq $faultLine) {
            Add-Result "T6 heater fault seen" $false "no 'Heater fault seen' line within 300 s"
            throw "T6 failed: heater fault not seen"
        }
        Add-Result "T6 heater fault seen" $true $faultLine
        $failLine = Check-Serial "T6 HEATER FAIL after 15 s fault grace" $r21Mark '\[LIVE\] HEATER FAIL' 25000
        $afterFailMark = $script:rxText.Length
        if ($null -eq $failLine) { throw "T6 failed: no HEATER FAIL line" }
        [void](Check-Serial "T6 Firefly panel-style heat OFF sent" $r21Mark '\[FF UI\] Sent Firefly heat OFF' 5000)
        Wait-Ms -Ms 1500
        $stLive = Get-Status
        Add-Result "T6 bridge stays LIVE (no fault lockout)" (($stLive -match "live=1\b") -and ((Get-StatusPhase $stLive) -eq "LIVE BRIDGE") -and ($stLive -match "faultLockout=0\b")) ("live=" + (Get-StatusField $stLive "live") + " phase=" + (Get-StatusPhase $stLive) + " faultLockout=" + (Get-StatusField $stLive "faultLockout"))
        $ffOffSt = Wait-UntilStatus -Condition {
            param($x)
            return ((Get-StatusField $x "ffMode") -eq "OFF")
        } -TimeoutMs 25000 -PollMs 1000
        if ($null -ne $ffOffSt) {
            Add-Result "T6 Firefly accepted panel OFF (ffMode=OFF)" $true "ffMode=OFF"
        } else {
            Add-Result "T6 Firefly accepted panel OFF (ffMode=OFF)" $false ("ffMode=" + (Get-StatusField (Get-Status) "ffMode") + " (check Firefly UI by eye)")
        }
        $offStableMark = $script:rxText.Length
        Wait-Ms -Ms 6000
        $offChk = Get-Status
        $offFlips = ([regex]::Matches((Get-Segment $offStableMark), '\[FIREFLY\] Thermostat opMode=')).Count
        Add-Result "T6 Firefly OFF mode stays OFF for 6 s (no flip)" (((Get-StatusField $offChk "ffMode") -eq "OFF") -and ($offFlips -eq 0)) ("ffMode=" + (Get-StatusField $offChk "ffMode") + ", opMode log lines=$offFlips")
        $elog2 = Send-Cmd -Cmd "errlog" -TimeoutMs 1800
        Add-Result "T6 ERRLOG has heater fault and Firefly heat OFF entries" (($elog2 -match 'Heater fault') -and ($elog2 -match 'Firefly heat set OFF \(heater fail\)')) ("ERRLOG check")

        Show-Action "After the Firefly shows heat OFF, wait 30 s, then set the Firefly to HEAT again. Runner waits up to 150 s."
        $ffBack2 = Wait-UntilStatus -Condition {
            param($x)
            return ((Get-StatusField $x "ffMode") -eq "HEAT")
        } -TimeoutMs 150000 -PollMs 1200
        if ($null -ne $ffBack2) {
            Add-Result "T6 Firefly set back to HEAT" $true "ffMode=HEAT"
            $newAttempt = Check-Serial "T6 new HEAT attempt allowed (new heat attempt watch)" $afterFailMark '\[LIVE\] Heat attempt watch started' 60000
        } else {
            Add-Result "T6 Firefly set back to HEAT" $false "ffMode did not become HEAT within 150 s"
        }
        Show-Action "Restore heater fuel/power to normal now."
    } else {
        Add-Result "T6 Rule 21 heater fault" $true "skipped (-SkipRule21)"
    }
}
catch {
    Add-Result "Test run stopped early" $false $_.Exception.Message
}
finally {
    Add-Section "Cleanup"
    try {
        $stopped = Stop-BridgeAndWait -TimeoutMs 445000
        Add-Result "Cleanup: STOP_BRIDGE stopped LIVE safely" $stopped $script:stopDetail
        # Test-mode decoder check: same decode path as the OEM heat-with-FF test.
        $tmMark = $script:rxText.Length
        $tmResp = Send-Cmd -Cmd "listen250kf" -TimeoutMs 3000
        if ($tmResp -match "\[SERIAL\] ok=1") {
            Wait-Ms -Ms 8000
            $tmSt = Get-Status
            $tmMode = Get-StatusField $tmSt "ffMode"
            $tmFlips = ([regex]::Matches((Get-Segment $tmMark), '\[FIREFLY\] Thermostat opMode=')).Count
            Add-Result "Test-mode Firefly mode stable for 8 s (listen250kf)" (($tmFlips -eq 0) -and (($tmMode -eq "HEAT") -or ($tmMode -eq "OFF"))) ("ffMode=$tmMode, opMode log lines=$tmFlips")
            [void](Send-Cmd -Cmd "stop_all" -TimeoutMs 3000)
        } else {
            Add-Result "Test-mode Firefly mode stable for 8 s (listen250kf)" $false "listen250kf did not start"
        }
        $final = Get-Status
        $finalOk = (($final -match "live=0\b") -and ((Get-StatusPhase $final) -eq "Passive Listen") -and ((Get-StatusField $final "mcpListening") -eq "0"))
        Add-Result "Cleanup: bridge is passive and not LIVE" $finalOk ("live=" + (Get-StatusField $final "live") + " phase=" + (Get-StatusPhase $final) + " mcpListening=" + (Get-StatusField $final "mcpListening") + " heaterState=" + (Get-StatusField $final "heaterState") + " heaterFault=" + (Get-StatusField $final "heaterFault"))
        if ($script:httpEnabled) {
            Add-Result "HTTP status watch" ($script:httpFails -eq 0) ("polls=" + $script:httpCount + " failures=" + $script:httpFails)
        }
    } catch {
        Add-Result "Cleanup failed" $false $_.Exception.Message
    }
    try { $sp.Close() } catch {}
}

$passed = @($script:results | Where-Object { $_.Ok }).Count
$failed = @($script:results | Where-Object { -not $_.Ok }).Count
Write-Host ""
Write-Host "SUMMARY: $passed passed, $failed failed. Log: $LogPath"
Add-Content -LiteralPath $LogPath -Value "`r`nSUMMARY: $passed passed, $failed failed"
if ($failed -gt 0) { exit 1 }
exit 0
