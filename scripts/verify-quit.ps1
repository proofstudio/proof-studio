# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# Closing the application ends the process.
#
# Launches DAW IA on a throwaway project, asks its window to close the way the
# close button does (WM_CLOSE), and checks that the process is gone within
# 3 seconds and that daw.log does not say "quit: stuck": a process ended by the
# watchdog is gone in time, but its teardown did hang, and that is the
# bug, not its guard.
#
# The cases, each run -Repeat times:
#   close                    without the copilot
#   close, copilot           with the copilot's process (needs the key)
#   close, playing, copilot  the song playing when the window closes
#   close, request waiting   a request of the copilot (from a table, no key)
#                            waiting for the queue when the window closes
#   close, confirmation      an AI that wants to remove, through the MCP door, waiting for
# the person's answer. Its box holds the
# window's close button, so Windows ends the session here
# close, stems importing   the stems of a clip entering the store
# and no case may leave "killing thread by force" in its log.
# then once with --quit-stall, a teardown that hangs on purpose, to see the
# deadline hold (there, "quit: stuck" is expected).
#
#   powershell -File scripts/verify-quit.ps1 -Exe
# "build\windows-msvc-release\core\app\daw_app_artefacts\Release\DAW IA.exe" -Repeat 20
#
# Never on the person's own project, layout or settings: every run gets its own
# folder in %TEMP%, --layout a file in it, and --reglages a copy of this
# machine's settings in it, as every verification.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [int]$LimitMs = 3000,
    [int]$StartupSeconds = 8,
    [int]$Repeat = 1
)

Add-Type @"
using System; using System.Runtime.InteropServices;
public static class QuitWindow {
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
}
"@

$others = Get-Process -Name "DAW IA" -ErrorAction SilentlyContinue
if ($others) {
    Write-Output "another DAW IA is running (pid $($others.Id -join ', ')): close it first"
    exit 1
}

# Each run logs in its own folder, beside its settings.
function StuckCount($log) {
    if (-not (Test-Path $log)) { return 0 }
    return @(Select-String -Path $log -SimpleMatch "quit: stuck").Count
}

# This machine's settings, which no run may rewrite: their bytes before,
# compared after every run.
$personal = Join-Path $env:APPDATA "DAW IA"
function SettingsDigest {
    $digest = ""
    foreach ($name in @("Settings.xml", "plugins.xml")) {
        $file = Join-Path $personal $name
        if (Test-Path $file) { $digest += (Get-FileHash -Algorithm SHA256 $file).Hash }
        $digest += "|"
    }
    return $digest
}
$settingsBefore = SettingsDigest

$hasKey = [bool]$env:DAW_IA_ANTHROPIC_API_KEY
$root = Join-Path $env:TEMP ("daw-verify-quit-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Force $root | Out-Null

$cases = @(@{ Name = "close"; Extra = "--no-copilot"; Play = $false; Stall = $false })
$cases += @{ Name = "close, request waiting"; Extra = "--essai-fermeture demande"; Play = $false; Stall = $false; Wait = "copilot: queue held" }
$cases += @{ Name = "close, confirmation"; Extra = "--essai-fermeture confirmation"; Play = $false; Stall = $false; Wait = "mcp: confirmation asked"; Message = 0x0011 } # WM_QUERYENDSESSION
$cases += @{ Name = "close, stems importing"; Extra = "--no-copilot --stems-model fake --essai-fermeture stems"; Play = $false; Stall = $false; Wait = "stems: import started" }
if ($hasKey) {
    $cases += @{ Name = "close, copilot"; Extra = ""; Play = $false; Stall = $false }
    $cases += @{ Name = "close, playing, copilot"; Extra = ""; Play = $true; Stall = $false }
} else {
    Write-Output "no DAW_IA_ANTHROPIC_API_KEY: the copilot cases are skipped"
}

$runs = @()
foreach ($case in $cases) { for ($i = 1; $i -le $Repeat; $i++) { $runs += $case } }
$runs += @{ Name = "close, teardown stalled"; Extra = "--no-copilot --quit-stall"; Play = $false; Stall = $true }

$failed = 0
$index = 0
foreach ($case in $runs) {
    $index++
    $folder = Join-Path $root ("run" + $index)
    New-Item -ItemType Directory -Force $folder | Out-Null
    $arguments = "$($case.Extra) --project `"$(Join-Path $folder 'p.dawproj')`" --layout `"$(Join-Path $folder 'layout.xml')`" --reglages `"$(Join-Path $folder 'reglages-machine')`""

    $log = Join-Path $folder "reglages-machine\daw.log"
    $stuckBefore = StuckCount $log
    $process = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
    Start-Sleep -Seconds $StartupSeconds
    $process.Refresh()
    if ($process.HasExited -or $process.MainWindowHandle -eq [IntPtr]::Zero) {
        Write-Output "FAIL $($case.Name) #${index}: no window after $StartupSeconds s"
        $failed++
        continue
    }

    if ($case.Wait) {
        # The copilot starts (uv, Python), reads its table and asks: the window
        # is closed once the log says the request waits.
        $waited = [Diagnostics.Stopwatch]::StartNew()
        while (-not ((Test-Path $log) -and (Select-String -Path $log -SimpleMatch $case.Wait -Quiet)) -and $waited.Elapsed.TotalSeconds -lt 120) {
            Start-Sleep -Milliseconds 250
        }
        if (-not ((Test-Path $log) -and (Select-String -Path $log -SimpleMatch $case.Wait -Quiet))) {
            Write-Output "FAIL $($case.Name) #${index}: never reached `"$($case.Wait)`" in 120 s"
            $process.Kill()
            $process.WaitForExit()
            $failed++
            continue
        }
        Start-Sleep -Milliseconds 500
    }

    if ($case.Play) {
        # Space, the way the keyboard sends it: the song plays when the window closes.
        [QuitWindow]::PostMessage($process.MainWindowHandle, 0x0100, [IntPtr]0x20, [IntPtr]::Zero) | Out-Null
        [QuitWindow]::PostMessage($process.MainWindowHandle, 0x0101, [IntPtr]0x20, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Seconds 2
    }

    $message = if ($case.Message) { $case.Message } else { 0x0010 }
    $clock = [Diagnostics.Stopwatch]::StartNew()
    [QuitWindow]::PostMessage($process.MainWindowHandle, $message, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    $gone = $process.WaitForExit($LimitMs)
    $elapsed = $clock.ElapsedMilliseconds
    $stuck = (StuckCount $log) - $stuckBefore

    if (-not $gone) {
        Write-Output "FAIL $($case.Name) #${index}: process alive after $LimitMs ms (pid $($process.Id)), killed"
        $process.Kill()
        $process.WaitForExit()
        $failed++
    } elseif (-not $case.Stall -and $process.ExitCode -ne 0) {
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, but with exit code $($process.ExitCode)"
        $failed++
    } elseif ((Test-Path $log) -and (Select-String -Path $log -SimpleMatch "killing thread by force" -Quiet)) {
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, but a thread was killed by force"
        $failed++
    } elseif ($stuck -gt 0 -and -not $case.Stall) {
        $line = (Select-String -Path $log -SimpleMatch "quit: stuck" | Select-Object -Last 1).Line
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, but by the watchdog: $line"
        $failed++
    } elseif ($stuck -eq 0 -and $case.Stall) {
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, and the watchdog did not say where it stalled"
        $failed++
    } elseif (-not ((Test-Path $log) -and (Select-String -Path $log -SimpleMatch "le fil des messages, la s" -Quiet))) {
        # Every close, the stalled one too: what the sentinel saw in the session.
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, without the sentinel's summary"
        $failed++
    } elseif ((Test-Path (Join-Path $personal "plugins.xml")) -and
              (-not (Test-Path (Join-Path $folder "reglages-machine\plugins.xml")) -or
               (Get-FileHash (Join-Path $personal "plugins.xml")).Hash -ne
               (Get-FileHash (Join-Path $folder "reglages-machine\plugins.xml")).Hash)) {
        # plugins.xml, which a close does not rewrite: the copy proved by its
        # bytes. Settings.xml would not prove it: the engine writes one there
        # whether or not it was copied.
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, but the settings were not copied in the run's folder"
        $failed++
    } elseif ((SettingsDigest) -ne $settingsBefore) {
        Write-Output "FAIL $($case.Name) #${index}: gone in $elapsed ms, but this machine's settings were rewritten"
        $failed++
    } else {
        Write-Output "ok   $($case.Name) #${index}: process gone in $elapsed ms"
    }
}

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
if ($failed -gt 0) {
    Write-Output "verify-quit: $failed failed out of $($runs.Count)"
    exit 1
}
Write-Output "verify-quit: passed, $($runs.Count) closes"
