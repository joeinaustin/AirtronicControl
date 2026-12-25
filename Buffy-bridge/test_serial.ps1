param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [switch]$IncludeMcpTest,
    [switch]$IncludeTx,
    [switch]$ClearErrLog,
    [string]$LogPath = ""
)

# Buffy-Bridge v6 serial test runner.
# Default tests do not send any CAN frame and do not heat.
# -IncludeTx adds the 500k heartbeat / wake / OFF probe commands (TX only).
# -IncludeMcpTest adds the 15 second MCP2515 self-test.
# -ClearErrLog clears the saved error log before checking it is empty.

$ErrorActionPreference = "Stop"
if ([string]::IsNullOrWhiteSpace($LogPath)) {
    $LogPath = Join-Path $PSScriptRoot "SERIAL_TEST_LAST_RUN.log"
}
if (Test-Path $LogPath) { Remove-Item -LiteralPath $LogPath -Force }

$script:raw = New-Object System.Collections.Generic.List[string]
$script:results = New-Object System.Collections.Generic.List[object]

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

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
$sp.Handshake = [System.IO.Ports.Handshake]::None
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadTimeout = 100
$sp.WriteTimeout = 1000
$sp.Open()

function Invoke-Cmd {
    param(
        [string]$Cmd,
        [string]$Pattern = "\[SERIAL\] ok=",
        [int]$TimeoutMs = 3000,
        [switch]$NoWait
    )
    try { $sp.DiscardInBuffer() } catch {}
    $sp.WriteLine($Cmd)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    $text = ""
    if (-not $NoWait) {
        while ((Get-Date) -lt $deadline) {
            if ($sp.BytesToRead -gt 0) {
                $text += $sp.ReadExisting()
                if ($Pattern -and ($text -match $Pattern)) { break }
            }
            Start-Sleep -Milliseconds 25
        }
    }
    Start-Sleep -Milliseconds 120
    if ($sp.BytesToRead -gt 0) { $text += $sp.ReadExisting() }
    Write-Raw $text
    return $text
}

function Get-Status {
    return Invoke-Cmd -Cmd "status" -Pattern "STATUS lastAction=" -TimeoutMs 1500
}

try {
    # Reset the board once, then restore a known serial state (debug ON).
    try {
        $sp.DtrEnable = $true
        Start-Sleep -Milliseconds 150
        $sp.DtrEnable = $false
        Start-Sleep -Milliseconds 1800
        $sp.DiscardInBuffer()
    } catch {}
    $boot = Invoke-Cmd -Cmd "DEBUG ON" -Pattern "Debug mode ON" -TimeoutMs 2000
    Add-Result "debug on accepted" ($boot -match "Debug mode ON") ($boot.Trim())

    # 1. Version.
    $t = Invoke-Cmd -Cmd "kilover" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
    Add-Result "KILOVER version" (($t -match "KILOVER v6") -and ($t -match "\[SERIAL\] ok=1")) ($t.Trim())

    # 2. Debug gating still works and debug mode ends ON.
    $t = Invoke-Cmd -Cmd "debug off" -Pattern "Debug mode OFF" -TimeoutMs 1000
    Add-Result "DEBUG OFF accepted" ($t -match "Debug mode OFF") ""
    $t = Invoke-Cmd -Cmd "status" -Pattern "Debug mode is disabled" -TimeoutMs 1000
    Add-Result "DEBUG OFF blocks STATUS" ($t -match "Debug mode is disabled") ""
    $t = Invoke-Cmd -Cmd "kilover" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1000
    Add-Result "KILOVER allowed with DEBUG OFF" ($t -match "KILOVER v6") ""
    $t = Invoke-Cmd -Cmd "debug on" -Pattern "Debug mode ON" -TimeoutMs 1000
    Add-Result "DEBUG ON accepted again" ($t -match "Debug mode ON") ""
    $t = Invoke-Cmd -Cmd "debug" -Pattern "Debug mode is" -TimeoutMs 1000
    Add-Result "DEBUG shows ON" ($t -match "Debug mode is ON") $t.Trim()

    # 3. Help lists the current serial commands.
    $t = Invoke-Cmd -Cmd "help" -Pattern "RESET" -TimeoutMs 1200
    $helpWords = @("KILOVER","SELFTEST","ERRLOG","ERRCLEAR","LISTEN250KF","LISTEN250K","MCP LOOPBACK","STOP_ALL","STOP_ALL_AND_OFF","HB500","WAKE500","TEST_OFF","SEND_OFF","FORCE_OFF","FORCE_OFF_STOP","TEST_HEAT","TEMP-ONLY-BRIDGE","TEST COOL","GO LIVE","PAUSE","HELLO / HEAT","NEXT / PREV","CLEAR","RESET")
    $missing = @()
    foreach ($w in $helpWords) { if ($t -notmatch [regex]::Escape($w)) { $missing += $w } }
    $helpDetail = if ($missing.Count -gt 0) { "missing: " + ($missing -join ", ") } else { "all present" }
    Add-Result "HELP lists all commands" ($missing.Count -eq 0) $helpDetail

    # 4. Built-in rule self-test.
    $t = Invoke-Cmd -Cmd "selftest" -Pattern "\[SERIAL\] ok=" -TimeoutMs 2500
    $stMatch = [regex]::Match($t, "\[SELFTEST\] SUMMARY pass=(\d+) fail=(\d+)")
    $stOk = ($stMatch.Success -and $stMatch.Groups[2].Value -eq "0" -and ($t -match "\[SERIAL\] ok=1"))
    $stDetail = if ($stMatch.Success) { $stMatch.Value } else { $t.Trim() }
    Add-Result "SELFTEST rule checks" $stOk $stDetail

    # 5. Status has the new fields.
    $t = Get-Status
    $statusOk = ($t -match "ffSpF=\d+") -and ($t -match "ffSpReq=\d+") -and ($t -match "ffSpOor=[01]") -and
                ($t -match "livePending=[01]") -and ($t -match "liveSleep=[01]") -and
                ($t -match "testWarnSeq=\d+") -and ($t -match "mcpListening=[01]") -and ($t -match "mcpFiltered=[01]")
    Add-Result "STATUS new fields" $statusOk ""

    # 6. Error log read (and optional clear).
    $t = Invoke-Cmd -Cmd "errlog" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
    Add-Result "ERRLOG read" (($t -match "\[ERRLOG\] \d+ entries") -and ($t -match "\[SERIAL\] ok=1")) ""
    if ($ClearErrLog) {
        $t = Invoke-Cmd -Cmd "errclear" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
        $cleared = ($t -match "\[ERRLOG\] Cleared") -and ($t -match "\[SERIAL\] ok=1")
        $t2 = Invoke-Cmd -Cmd "errlog" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
        $empty = $t2 -match "\[ERRLOG\] Log is empty"
        Add-Result "ERRCLEAR clears saved log" ($cleared -and $empty) ""
    }

    # 7. Frame buffer commands (no TX).
    $t = Invoke-Cmd -Cmd "frames 250k" -Pattern "\[FRAMES\]" -TimeoutMs 1200
    Add-Result "FRAMES 250K runs" ($t -match "\[FRAMES\]") ""
    $t = Invoke-Cmd -Cmd "clear" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    Add-Result "CLEAR buffers" (($t -match "Frame buffers cleared") -and ($t -match "\[SERIAL\] ok=1")) ""

    # 8. Simulated cooling toggle and status.
    $t = Invoke-Cmd -Cmd "test cool on" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    $sOn = Get-Status
    Add-Result "TEST COOL ON" (($t -match "Simulated cooling is ON") -and ($t -match "\[SERIAL\] ok=1") -and ($sOn -match "coolSim=1")) ""
    $t = Invoke-Cmd -Cmd "test cool off" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    $sOff = Get-Status
    Add-Result "TEST COOL OFF" (($t -match "Simulated cooling is OFF") -and ($t -match "\[SERIAL\] ok=1") -and ($sOff -match "coolSim=0")) ""

    # 9. STEP next/prev changes phase; RESET restores passive listen.
    $t = Invoke-Cmd -Cmd "next" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    Add-Result "NEXT accepted" ($t -match "\[SERIAL\] ok=1") ""
    $t = Invoke-Cmd -Cmd "prev" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    Add-Result "PREV accepted" ($t -match "\[SERIAL\] ok=1") ""
    $t = Invoke-Cmd -Cmd "reset" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    $s = Get-Status
    Add-Result "RESET returns to passive" (($t -match "\[SERIAL\] ok=1") -and ($s -match "live=0") -and ($s -match "mcpListening=0")) ""

    # 10. Unknown command gives ok=0.
    $t = Invoke-Cmd -Cmd "boguscommand" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    Add-Result "Unknown command rejected" (($t -match "Unknown command") -and ($t -match "\[SERIAL\] ok=0")) ""

    # 11. TEST HEAT is blocked with no fresh heater status.
    $t = Invoke-Cmd -Cmd "test_heat" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
    Add-Result "TEST HEAT blocked without heater" (($t -match "\[TEST HEAT\] Blocked: no fresh 500k") -and ($t -match "\[SERIAL\] ok=0")) ""

    # 12. MCP loopback (internal, no external bus).
    $t = Invoke-Cmd -Cmd "mcp_loopback" -Pattern "\[SERIAL\] ok=" -TimeoutMs 3000
    Add-Result "MCP LOOPBACK" (($t -match "\[MCP LOOPBACK\] PASS") -and ($t -match "\[SERIAL\] ok=1")) ""

    # 13. Filtered listen, accept-all listen, then stop with no stop frame.
    $t = Invoke-Cmd -Cmd "listen250kf" -Pattern "\[SERIAL\] ok=" -TimeoutMs 3000
    $s = Get-Status
    Add-Result "LISTEN250KF filter active" (($t -match "\[LISTEN250KF\] OK") -and ($t -match "\[SERIAL\] ok=1") -and ($s -match "mcpListening=1") -and ($s -match "mcpFiltered=1")) ""
    $t = Invoke-Cmd -Cmd "listen250k" -Pattern "\[SERIAL\] ok=" -TimeoutMs 3000
    $s = Get-Status
    Add-Result "LISTEN250K accept-all active" (($t -match "\[LISTEN250K\] OK") -and ($t -match "\[SERIAL\] ok=1") -and ($s -match "mcpListening=1") -and ($s -match "mcpFiltered=0")) ""
    $t = Invoke-Cmd -Cmd "stop_all" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
    $s = Get-Status
    Add-Result "STOP_ALL no frame, listening off" (($t -match "\[STOP ALL\] OK") -and ($t -match "No frame sent") -and ($t -match "\[SERIAL\] ok=1") -and ($s -match "mcpListening=0") -and ($s -match "mcpFiltered=0")) ""

    # 14. Optional MCP 15 s self-test.
    if ($IncludeMcpTest) {
        $t = Invoke-Cmd -Cmd "mcp_test" -Pattern "\[MCP TEST\] (PASS|FAIL)" -TimeoutMs 18000
        $mcpLine = ($t -split "`r?`n" | Where-Object { $_ -match "\[MCP TEST\] (PASS|FAIL)" } | Select-Object -Last 1)
        Add-Result "MCP TEST 15s" ($t -match "\[MCP TEST\] PASS") $mcpLine
    }

    # 15. Optional 500k TX probes (no heater needed; expect no ACK if no bus).
    if ($IncludeTx) {
        $t = Invoke-Cmd -Cmd "hb500" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
        Add-Result "HB500 queued" (($t -match "\[TEST HB500\] ok=1") -and ($t -match "\[SERIAL\] ok=1")) ""
        $t = Invoke-Cmd -Cmd "wake500" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200
        Add-Result "WAKE500 queued" (($t -match "\[TEST WAKE500\] OK") -and ($t -match "\[SERIAL\] ok=1")) ""
        $t = Invoke-Cmd -Cmd "test_off" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1500
        Add-Result "TEST_OFF queued" (($t -match "\[TEST OFF\] OK") -and ($t -match "\[SERIAL\] ok=1")) ""
        Start-Sleep -Milliseconds 800
        [void](Invoke-Cmd -Cmd "stop_all" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200)
    }
}
catch {
    Add-Result "test runner exception" $false $_.Exception.Message
}
finally {
    try {
        [void](Invoke-Cmd -Cmd "stop_all" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200)
        [void](Invoke-Cmd -Cmd "reset" -Pattern "\[SERIAL\] ok=" -TimeoutMs 1200)
        [void](Invoke-Cmd -Cmd "debug on" -Pattern "Debug mode ON" -TimeoutMs 1000)
        [void](Get-Status)
    } catch {}
    try { $sp.Close() } catch {}
}

$passed = @($script:results | Where-Object { $_.Ok }).Count
$failed = @($script:results | Where-Object { -not $_.Ok }).Count
Write-Host ""
Write-Host "SUMMARY: $passed passed, $failed failed. Log: $LogPath"
if ($failed -gt 0) { exit 1 }
exit 0
