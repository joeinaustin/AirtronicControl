param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [switch]$SkipMcpTest,
    [switch]$IncludeTx,
    [switch]$ClearErrLog,
    [switch]$TestErrLogReboot,
    [string]$LogPath = ""
)

# Buffy-Bridge v6 serial test runner (updated 2026-12-25, review item 20).
#   -All serial data is collected into one log while waiting; lines are not discarded.
#   -With -IncludeTx, checks that tx500 rose and that no-ACK was reported (no heater).
#   -Waits for passive/idle before cleanup reset and before errlog reboot reset.
#   -Errlog reboot test runs before -ClearErrLog, so both options work together.
#
# Default run: no CAN TX. Safe with no bus connected.
#   -IncludeTx       : also run the 500k TX probe commands (expect no ACK with no heater).
#   -SkipMcpTest     : skip the 15 s MCP2515 self-test.
#   -ClearErrLog     : clear the saved error log, then check it is empty.
#   -TestErrLogReboot: reset the board after tests idle and check the log count survives.
#
# All commands answer with a final "[SERIAL] ok=1" or "[SERIAL] ok=0" line.

$ErrorActionPreference = "Stop"
if ([string]::IsNullOrWhiteSpace($LogPath)) {
    $LogPath = Join-Path $PSScriptRoot "SERIAL_TEST_LAST_RUN.log"
}
if (Test-Path $LogPath) { Remove-Item -LiteralPath $LogPath -Force }

$script:raw = New-Object System.Collections.Generic.List[string]
$script:results = New-Object System.Collections.Generic.List[object]
$script:rxText = ""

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
}

function Add-Section([string]$title) {
    Write-Host ""
    Write-Host "== $title =="
}

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
$sp.Handshake = [System.IO.Ports.Handshake]::None
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadTimeout = 100
$sp.WriteTimeout = 1000
$sp.Open()

# Read whatever is waiting without throwing bytes away. Every chunk goes into
# one growing receive string and the log file.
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
    param(
        [string]$Pattern,
        [int]$TimeoutMs = 18000,
        [int]$FromIndex = 0
    )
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
    param(
        [string]$Cmd,
        [int]$TimeoutMs = 2500
    )
    Pump-Serial
    $start = $script:rxText.Length
    $sp.WriteLine($Cmd)
    [void](Wait-ForPattern -Pattern "\[SERIAL\] ok=[01]" -TimeoutMs $TimeoutMs -FromIndex $start)
    Wait-Ms -Ms 50
    return (Get-Segment $start)
}

function Get-Line {
    param([string]$Text, [string]$Pattern)
    $line = ($Text -split "`r?`n" | Where-Object { $_ -match $Pattern } | Select-Object -First 1)
    if ($null -eq $line) {
        $line = ($Text -replace "`r?`n", " ").Trim()
        if ($line.Length -gt 140) { $line = $line.Substring(0, 140) }
    }
    return $line.Trim()
}

function Test-Cmd {
    param(
        [string]$Name,
        [string]$Cmd,
        [string]$Pattern,
        [bool]$ExpectOk = $true,
        [int]$TimeoutMs = 2500
    )
    $t = Send-Cmd -Cmd $Cmd -TimeoutMs $TimeoutMs
    $okWord = if ($ExpectOk) { "\[SERIAL\] ok=1" } else { "\[SERIAL\] ok=0" }
    $ok = ($t -match $Pattern) -and ($t -match $okWord)
    $detail = Get-Line -Text $t -Pattern $Pattern
    Add-Result $Name $ok $detail
    return $t
}

function Get-Status {
    return Send-Cmd -Cmd "status" -TimeoutMs 1500
}

function Test-Status {
    param(
        [string]$Name,
        [string]$Pattern,
        [string]$StatusText = ""
    )
    if ([string]::IsNullOrEmpty($StatusText)) { $StatusText = Get-Status }
    $ok = ($StatusText -match $Pattern) -and ($StatusText -match "\[SERIAL\] ok=1")
    Add-Result $Name $ok (Get-Line -Text $StatusText -Pattern $Pattern)
}

function Wait-ForIdle {
    param([int]$TimeoutMs = 12000)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    $last = ""
    while ((Get-Date) -lt $deadline) {
        $last = Get-Status
        $idle = ($last -match "phase=Passive Listen") -and
                ($last -match "mcpPhase=MONITOR") -and
                ($last -match "live=0\b") -and
                ($last -match "mcpListening=0") -and
                ($last -match "livePending=0")
        if ($idle) { return $true }
        Wait-Ms -Ms 200
    }
    return $false
}

try {
    # Reset the board once, then wait for the boot ready line. All boot output
    # is kept in the log.
    try {
        $bootMark = $script:rxText.Length
        $sp.DtrEnable = $true
        Wait-Ms -Ms 150
        $sp.DtrEnable = $false
        [void](Wait-ForPattern -Pattern "\[ERRLOG\] Ready|\[AP\] SSID=" -TimeoutMs 6000 -FromIndex $bootMark)
    } catch {}
    [void](Test-Cmd "DEBUG ON accepted" "DEBUG ON" "Debug mode ON" $true 2000)

    Add-Section "Stop LIVE first"
    [void](Test-Cmd "RESET_PASSIVE stops LIVE" "reset_passive" "Reset passive" $true 2000)
    $stoppedStatus = Get-Status
    Test-Status "LIVE is OFF before no-TX tests" "(?s)phase=Passive Listen.*live=0\b" $stoppedStatus

    Add-Section "Version and debug gate"
    [void](Test-Cmd "KILOVER version" "kilover" "KILOVER v6" $true 1500)
    [void](Test-Cmd "DEBUG OFF accepted" "debug off" "Debug mode OFF" $true 1000)
    [void](Test-Cmd "DEBUG OFF blocks STATUS" "status" "Debug mode is disabled" $false 1000)
    [void](Test-Cmd "DEBUG OFF blocks SELFTEST" "selftest" "Debug mode is disabled" $false 1000)
    [void](Test-Cmd "KILOVER works with DEBUG OFF" "kilover" "KILOVER v6" $true 1000)
    [void](Test-Cmd "HELP works with DEBUG OFF" "help" "Serial Commands" $true 1200)
    [void](Test-Cmd "DEBUG ON accepted again" "debug on" "Debug mode ON" $true 1000)
    [void](Test-Cmd "DEBUG shows ON" "debug" "Debug mode is ON" $true 1000)

    Add-Section "Help and built-in self-test"
    $help = Send-Cmd -Cmd "help" -TimeoutMs 1500
    $helpWords = @(
        "KILOVER", "DEBUG ON/OFF", "STATUS", "SELFTEST", "ERRLOG", "ERRLOG_CLEAR", "FRAMES 250K", "FRAMES 500",
        "LISTEN250KF", "LISTEN250K", "MCP TEST", "MCP LOOPBACK", "STOP_ALL", "STOP_ALL_AND_OFF",
        "HB500", "WAKE500", "TEST_OFF", "SEND_OFF", "FORCE_OFF", "FORCE_OFF_STOP", "TEST_HEAT",
        "TEMP-ONLY-BRIDGE", "OEM_HEAT_DS", "SIM_COOLING", "GO LIVE", "STOP_BRIDGE", "STOP_BRIDGE_SILENT", "OFF", "HELLO / HEAT", "STEP_NEXT/STEP_PREV",
        "CLEAR_FRAMES", "RESET_PASSIVE"
    )
    $missing = @()
    foreach ($w in $helpWords) { if ($help -notmatch [regex]::Escape($w)) { $missing += $w } }
    $helpDetail = if ($missing.Count -gt 0) { "missing: " + ($missing -join ", ") } else { "all present" }
    Add-Result "HELP lists all commands" (($missing.Count -eq 0) -and ($help -match "\[SERIAL\] ok=1")) $helpDetail

    $st = Send-Cmd -Cmd "selftest" -TimeoutMs 2500
    $stMatch = [regex]::Match($st, "\[SELFTEST\] SUMMARY pass=(\d+) fail=(\d+)")
    $passLines = @($st -split "`r?`n" | Where-Object { $_ -match "\[SELFTEST\] PASS " }).Count
    $failLines = @($st -split "`r?`n" | Where-Object { $_ -match "\[SELFTEST\] FAIL " }).Count
    $stOk = $stMatch.Success -and $stMatch.Groups[2].Value -eq "0" -and
            $stMatch.Groups[1].Value -eq "$passLines" -and $failLines -eq 0 -and
            ($st -match "\[SERIAL\] ok=1")
    $stDetail = if ($stMatch.Success) { $stMatch.Value + " lines=" + $passLines } else { Get-Line $st "SELFTEST" }
    Add-Result "SELFTEST all rule checks" $stOk $stDetail

    Add-Section "Status fields"
    $status = Get-Status
    $statusPattern = "twaiMiss=\d+ twaiErr=\d+ noAckSeq=\d+"
    Test-Status "STATUS bus error fields present" $statusPattern $status
    $statusFields = "ffSpF=\d+ ffSpReq=\d+ ffSpOor=[01] livePending=[01] liveSleep=[01] testWarnSeq=\d+ mcpListening=[01] mcpFiltered=[01]"
    Test-Status "STATUS new fields present" $statusFields $status
    Test-Status "STATUS idle state" "(?s)phase=Passive Listen mcpPhase=MONITOR live=0.*coolSim=0" $status

    Add-Section "Error log and frame buffers"
    $err = Send-Cmd -Cmd "errlog" -TimeoutMs 1500
    $errCountBefore = 0
    $m = [regex]::Match($err, "\[ERRLOG\] (\d+) entries")
    if ($m.Success) { $errCountBefore = [int]$m.Groups[1].Value }
    Add-Result "ERRLOG read" (($err -match "\[ERRLOG\] \d+ entries") -and ($err -match "\[SERIAL\] ok=1")) (Get-Line $err "\[ERRLOG\]")

    # Run reboot check first so -ClearErrLog can follow cleanly.
    if ($TestErrLogReboot) {
        $idleForReboot = Wait-ForIdle -TimeoutMs 12000
        Add-Result "Board idle before ERRLOG reboot" $idleForReboot ""
        if ($idleForReboot) {
            $bootIndex = $script:rxText.Length
            try {
                $sp.DtrEnable = $true
                Wait-Ms -Ms 150
                $sp.DtrEnable = $false
            } catch {}
            [void](Wait-ForPattern -Pattern "\[ERRLOG\] Ready|\[AP\] SSID=" -TimeoutMs 6000 -FromIndex $bootIndex)
            [void](Send-Cmd -Cmd "DEBUG ON" -TimeoutMs 2000)
            $err2 = Send-Cmd -Cmd "errlog" -TimeoutMs 1500
            $m2 = [regex]::Match($err2, "\[ERRLOG\] (\d+) entries")
            $after = if ($m2.Success) { [int]$m2.Groups[1].Value } else { -1 }
            Add-Result "ERRLOG survives reset" ($after -eq $errCountBefore) ("before=$errCountBefore after=$after")
        }
    }

    if ($ClearErrLog) {
        $c = Send-Cmd -Cmd "errlog_clear" -TimeoutMs 1500
        $e = Send-Cmd -Cmd "errlog" -TimeoutMs 1500
        Add-Result "ERRLOG_CLEAR clears saved log" (($c -match "\[ERRLOG\] Cleared") -and ($c -match "\[SERIAL\] ok=1") -and ($e -match "\[ERRLOG\] Log is empty") -and ($e -match "\[SERIAL\] ok=1")) ""
    }

    [void](Test-Cmd "FRAMES 250K runs" "frames 250k" "\[FRAMES\]" $true 1200)
    [void](Test-Cmd "FRAMES 500 runs" "frames 500" "\[FRAMES\]" $true 1200)
    [void](Test-Cmd "FRAMES 500 TX runs" "frames 500 tx" "\[FRAMES\]" $true 1200)
    [void](Test-Cmd "FRAMES bad arg rejected" "frames bogus" "Usage: FRAMES" $false 1200)
    [void](Test-Cmd "CLEAR_FRAMES buffers" "clear_frames" "Frame buffers cleared" $true 1200)

    Add-Section "Simulation and commissioning state"
    [void](Test-Cmd "SIM_COOLING ON" "sim_cooling on" "Simulated cooling is ON" $true 1200)
    Test-Status "STATUS coolSim=1" "coolSim=1"
    [void](Test-Cmd "SIM_COOLING OFF" "sim_cooling off" "Simulated cooling is OFF" $true 1200)
    Test-Status "STATUS coolSim=0" "coolSim=0"
    [void](Test-Cmd "STEP_NEXT accepted" "step_next" "\[SERIAL\] ok=1" $true 1200)
    $nextStatus = Get-Status
    Test-Status "STATUS phase moved by STEP_NEXT" "phase=Wake Verify" $nextStatus
    [void](Test-Cmd "STEP_PREV accepted" "step_prev" "\[SERIAL\] ok=1" $true 1200)
    [void](Test-Cmd "RESET_PASSIVE accepted" "reset_passive" "\[SERIAL\] ok=1" $true 1200)
    Test-Status "STATUS passive after RESET_PASSIVE" "(?s)phase=Passive Listen.*live=0.*mcpListening=0.*coolSim=0"
    [void](Test-Cmd "Unknown command rejected" "boguscommand" "Unknown command" $false 1200)

    Add-Section "Blocked test guards"
    [void](Test-Cmd "TEST HEAT bad setpoint rejected" "test_heat 40" "\[TEST HEAT\] Blocked: Test setpoint 40 F" $false 1200)
    [void](Test-Cmd "OEM HEAT DS bad setpoint rejected" "oem_heat_ds 40" "outside the OEM controller range 41-100 F" $false 1200)
    [void](Test-Cmd "TEMP-ONLY blocked without ambient" "temp-only-bridge" "\[TEMP-ONLY-BRIDGE\] Blocked" $false 1200)

    Add-Section "DS18B20 sensor (no TX)"
    [void](Test-Cmd "DS18B20 probe PASS" "ds18b20" "\[DS18B20\] PASS" $true 4000)

    Add-Section "MCP2515 tests"
    [void](Test-Cmd "MCP LOOPBACK" "mcp_loopback" "\[MCP LOOPBACK\] PASS" $true 3000)
    [void](Test-Cmd "LISTEN250KF starts filtered" "listen250kf" "\[LISTEN250KF\] OK" $true 3000)
    Test-Status "STATUS filtered listen active" "mcpListening=1 mcpFiltered=1"
    [void](Test-Cmd "STOP_ALL before accept-all" "stop_all" "No frame sent" $true 1500)
    [void](Test-Cmd "LISTEN250K accept-all starts" "listen250k" "\[LISTEN250K\] OK" $true 3000)
    Test-Status "STATUS accept-all active" "mcpListening=1 mcpFiltered=0"
    [void](Test-Cmd "STOP_ALL stops listening, no frame" "stop_all" "No frame sent" $true 1500)
    Test-Status "STATUS listening off after STOP_ALL" "mcpListening=0 mcpFiltered=0"
    [void](Test-Cmd "STOP_ALL with nothing running" "stop_all" "nothing was running" $true 1500)

    if (-not $SkipMcpTest) {
        $start = Send-Cmd -Cmd "mcp_test" -TimeoutMs 1500
        Add-Result "MCP TEST starts" (($start -match "\[MCP TEST\] Started") -and ($start -match "\[SERIAL\] ok=1")) (Get-Line $start "\[MCP TEST\]")
        [void](Test-Cmd "MCP LOOPBACK blocked during MCP TEST" "mcp_loopback" "Blocked: the MCP2515 test is running" $false 1500)
        [void](Test-Cmd "MCP TEST second start rejected" "mcp_test" "Blocked: the MCP2515 test is running" $false 1500)
        $done = Wait-ForPattern -Pattern "\[MCP TEST\] (PASS|FAIL)" -TimeoutMs 18000
        Add-Result "MCP TEST 15s finishes PASS" ($done -match "\[MCP TEST\] PASS") (Get-Line $done "\[MCP TEST\] (PASS|FAIL)")
    }

    if ($IncludeTx) {
        Add-Section "500k TX probes (no heater; expect no ACK)"
        $beforeStatus = Get-Status
        $txBefore = 0
        $naBefore = 0
        if ($beforeStatus -match "tx500=(\d+)") { $txBefore = [int]$Matches[1] }
        if ($beforeStatus -match "noAckSeq=(\d+)") { $naBefore = [int]$Matches[1] }
        $probeMark = $script:rxText.Length

        [void](Test-Cmd "HB500 queued" "hb500" "\[TEST HB500\] ok=1" $true 1200)
        [void](Test-Cmd "WAKE500 queued" "wake500" "\[TEST WAKE500\] OK" $true 1200)
        [void](Test-Cmd "SEND_OFF queued" "send_off" "\[SEND OFF\] OK" $true 1500)
        [void](Test-Cmd "TEST_OFF queued" "test_off" "\[TEST OFF\] OK" $true 1500)

        $txAfter = $txBefore
        $naAfter = $naBefore
        $deadline = (Get-Date).AddMilliseconds(6000)
        while ((Get-Date) -lt $deadline) {
            Wait-Ms -Ms 250
            $afterStatus = Get-Status
            if ($afterStatus -match "tx500=(\d+)") { $txAfter = [int]$Matches[1] }
            if ($afterStatus -match "noAckSeq=(\d+)") { $naAfter = [int]$Matches[1] }
            if (($txAfter -gt $txBefore) -and ($naAfter -gt $naBefore)) { break }
        }
        Wait-Ms -Ms 300
        $probeSeg = Get-Segment $probeMark
        $noAckLines = @($probeSeg -split "`r?`n" | Where-Object { $_ -match "\[NO ACK\]" }).Count
        Add-Result "TX probes increased tx500" ($txAfter -gt $txBefore) ("tx500 $txBefore -> $txAfter")
        Add-Result "TX probes reported no ACK" (($naAfter -gt $naBefore) -and ($noAckLines -gt 0)) ("noAckSeq $naBefore -> $naAfter, [NO ACK] lines=$noAckLines")
        [void](Test-Cmd "STOP_ALL after TX probes" "stop_all" "\[STOP ALL\] OK" $true 1500)
    }
}
catch {
    Add-Result "test runner exception" $false $_.Exception.Message
}
finally {
    try {
        [void](Send-Cmd -Cmd "stop_all" -TimeoutMs 1200)
        $idleBeforeReset = Wait-ForIdle -TimeoutMs 12000
        Add-Result "Board idle before cleanup reset" $idleBeforeReset ("passive/idle" )
        [void](Send-Cmd -Cmd "reset_passive" -TimeoutMs 1200)
        [void](Send-Cmd -Cmd "debug on" -TimeoutMs 1000)
        $final = Get-Status
        Add-Result "Final state passive and debug ON" (($final -match "(?s)phase=Passive Listen.*live=0") -and ($final -match "\[SERIAL\] ok=1"))
    } catch {
        Add-Result "Final cleanup failed" $false $_.Exception.Message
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
