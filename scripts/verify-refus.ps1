# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# A project that does not open.
#
# Three runs of DAW IA, each in a folder of %TEMP% (or -Root):
#   1. --verify-refus on a new project: three tracks written, closed;
#   2. a copy whose schema is one past this build's (read from ProjectStore.h): the process that
#      cannot open it hands over to one on a new project, which says why;
#   3. a copy whose last journal row no longer reads: the same, and the copy
#      kept up to the last readable action, the original left to the byte.
# Prints each run's result line; exits 1 if any did not pass.
#
#   powershell -File scripts/verify-refus.ps1 -Exe
# "build\windows-msvc-release\core\app\daw_app_artefacts\Release\DAW IA.exe"
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$Root = (Join-Path $env:TEMP ("daw-refus-" + [guid]::NewGuid().ToString("N").Substring(0, 8))),
    [int]$Minutes = 5
)

$others = Get-Process -Name "DAW IA" -ErrorAction SilentlyContinue
if ($others) {
    Write-Output "another DAW IA is running (pid $($others.Id -join ', ')): close it first"
    exit 1
}

New-Item -ItemType Directory -Force $Root | Out-Null
$layout = Join-Path $Root "layout.xml"

# The run, then the process it handed over to: both gone.
function Run([string]$Arguments, [string]$Folder) {
    $process = Start-Process -FilePath $Exe -ArgumentList $Arguments -PassThru
    $deadline = (Get-Date).AddMinutes($Minutes)
    $process.WaitForExit($Minutes * 60000) | Out-Null
    Start-Sleep -Seconds 2
    # Only this run's Proofs: the one launched and the one it handed over to; another Proof on the machine is
    # not ours. The one handed over to is not always seen as a child
    # (its report was read while it still ran, « no report »), but it carries this run's folder, which no
    # other process has: $Root holds a GUID.
    $mine = { @(Get-CimInstance Win32_Process -Filter "Name='DAW IA.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.ProcessId -eq $process.Id -or $_.ParentProcessId -eq $process.Id -or
            ($_.CommandLine -and $_.CommandLine.Contains($Folder)) }) }
    # @( ) again out here: one process alone comes out of the block as a bare CimInstance, which has no Count
    # (Windows PowerShell 5.1), so one Proof left counted as none: the cause of the reports read too early.
    while (@(& $mine).Count -gt 0 -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
    }
    $left = @(& $mine)
    if ($left.Count -gt 0) {
        $left | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        return "did not finish in $Minutes minutes"
    }
    return "ended"
}

function Result([string]$Folder) {
    $report = Join-Path $Folder "rapport.md"
    if (-not (Test-Path $report)) { return "no report" }
    $line = Select-String -Path $report -Encoding UTF8 -Pattern "v.rifications pass.es" | Select-Object -Last 1
    if ($line) { return $line.Line } else { return "no result line" }
}

function Sql([string]$Database, [string]$Statement) {
    python -I -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.execute(sys.argv[2]); c.commit(); c.close()" $Database $Statement
}

$failed = $false
$base = Join-Path $Root "Base.dawproj"
$out = Join-Path $Root "base"
$ended = Run "--verify-refus `"$out`" --project `"$base`" --layout `"$layout`"" $out
$line = Result $out
Write-Output "1. trois pistes ($ended) : $line"
if ($line -notmatch " 0 en .chec") { $failed = $true }

# One past the schema this source writes: a hard-coded number aged into an older schema (10, while Proof was at 16).
$store = Join-Path (Split-Path -Parent $PSScriptRoot) "core\persistence\include\daw\persistence\ProjectStore.h"
$current = [regex]::Match((Get-Content -LiteralPath $store -Raw), "schemaVersion = (\d+);")
if (-not $current.Success) { Write-Output "schemaVersion introuvable dans $store"; exit 1 }
$newer = [int]$current.Groups[1].Value + 1
$cases = @(
    @{ Name = "SchemaPlusNeuf"; Case = "sch.ma"; Statement = "UPDATE meta SET value='$newer' WHERE key='schema_version'" },
    @{ Name = "Abime"; Case = "journal"; Statement = "UPDATE journal SET payload='{ab' WHERE seq=(SELECT max(seq) FROM journal)" }
)
$index = 2
foreach ($case in $cases) {
    $project = Join-Path $Root ($case.Name + ".dawproj")
    Copy-Item -Recurse $base $project
    Sql (Join-Path $project "project.db") $case.Statement
    $out = Join-Path $Root $case.Name
    $ended = Run "--verify-refus `"$out`" --project `"$project`" --layout `"$layout`"" $out
    $line = Result $out
    $seen = Select-String -Path (Join-Path $out "rapport.md") -Encoding UTF8 -Pattern ("cas : " + $case.Case) -Quiet -ErrorAction SilentlyContinue
    Write-Output "$index. $($case.Name) ($ended, cas vu : $seen) : $line"
    if ($line -notmatch " 0 en .chec" -or -not $seen) { $failed = $true }
    $index += 1
}

Write-Output "folder: $Root"
if ($failed) { exit 1 }
exit 0
