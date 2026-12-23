# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# Builds the installer of DAW IA, from a clean checkout, in one go:
#
#   scripts\package.cmd [-Song <the demonstration's finished song, mp3 or the WAV made from it>]
#
# 1. refuses a working tree with changes: an installer is one commit;
# 2. compiles the Release executable (scripts\build.cmd) and keeps its
#    program database beside the installer, never in it;
# 3. lays the application out in build\package\stage, as installed:
#      DAW IA.exe, uv.exe, licences.txt, python\, services\, cache-uv\, demo\, instruments\
#    - Python: the build uv installs (python-build-standalone), its archive
#      checked by uv against the checksum uv carries;
#    - services: the sources and uv.lock; their base environment is built
#      once here to fill uv's cache, then removed (a virtual environment
#      holds absolute paths): the installed application builds its own from
#      that cache at first launch, without the network;
# 4. builds the demonstration: its drums from services\tools\demo_batterie.py (the kit
#    shipped beside it is assets\sons-livres), the song to separate when -Song
#    gives it (checked by its SHA-256, never in the repository; without it the
#    demonstration has none), the project by the application's own
#    commands (--fabriquer-demonstration), refused unless its check passes;
# 5. compiles the installer with Inno Setup (scripts\installer\daw-ia.iss);
# 6. writes what it built, its size and SHA-256, in build\package\paquet.txt.
#
# Pinned: uv, Python, Inno Setup, the song. Another version is refused, said,
# and changed here on purpose. ASCII only: Windows PowerShell 5.1 reads a
# script without a byte-order mark in the ANSI code page.

param(
    [string]$Song,
    [switch]$AllowDirty
)

$ErrorActionPreference = "Stop"

$UvVersion = "0.12.15"
$PythonVersion = "3.12.14"
$InnoVersion = "6.7.3"

$Root = Split-Path -Parent $PSScriptRoot
$Package = Join-Path $Root "build\package"
$Stage = Join-Path $Package "stage"
$Work = Join-Path $Package "travail"
$Release = Join-Path $Root "build\windows-msvc-release\core\app\daw_app_artefacts\Release"
$Iscc = Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6\ISCC.exe"

function Say([string]$Text) { Write-Host "== $Text" }
function Fail([string]$Text) { Write-Host "ECHEC : $Text"; exit 1 }
function Run([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { Fail "$Exe $($Arguments -join ' ') : code $LASTEXITCODE" }
}
function Remove([string]$Path) {
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Recurse -Force }
}

# --- 1. the commit ---------------------------------------------------------
Set-Location $Root
$changes = git status --porcelain
if ($changes -and -not $AllowDirty) { Fail "des modifications non commitees : un installeur est un commit" }
$Commit = (git rev-parse --short HEAD).Trim()

$cmake = Get-Content (Join-Path $Root "CMakeLists.txt") -Raw
if ($cmake -notmatch 'project\(\s*\w+\s+VERSION\s+([0-9.]+)') { Fail "la version de CMakeLists.txt" }
$Number = $Matches[1]
if ($cmake -notmatch 'DAW_VERSION_LABEL\s+"\$\{PROJECT_VERSION\}([^"]*)"') { Fail "le libelle de la version" }
$Version = $Number + $Matches[1]
Say "Proof Studio $Version, commit $Commit"

$free = (Get-PSDrive -Name ($Root.Substring(0, 1))).Free / 1GB
if ($free -lt 6) { Fail ("{0:N1} Go libres : il en faut 6" -f $free) }

# --- the tools, at their pinned versions -----------------------------------
$uv = (Get-Command uv -ErrorAction Stop).Source
$uvSaid = (& $uv --version).Trim()
if ($uvSaid -notmatch "^uv $([regex]::Escape($UvVersion))\b") { Fail "uv $UvVersion attendu, trouve : $uvSaid" }
if (-not (Test-Path $Iscc)) { Fail "Inno Setup 6 absent : $Iscc" }
$innoSaid = (Get-ItemProperty "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1", "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1" -ErrorAction SilentlyContinue | Select-Object -First 1).DisplayVersion
if ($innoSaid -ne $InnoVersion) { Fail "Inno Setup $InnoVersion attendu, trouve : $innoSaid" }
$SongFrom = "aucun"
if ($Song) {
    $ffmpeg = (Get-Command ffmpeg -ErrorAction Stop).Source
    if (-not (Test-Path -LiteralPath $Song)) { Fail "le morceau : $Song" }
    $songSaid = (Get-FileHash -LiteralPath $Song -Algorithm SHA256).Hash.ToLower()
    $SongIsWav = [IO.Path]::GetExtension($Song) -eq ".wav"
    $SongFrom = "SHA-256 $songSaid" + $(if ($SongIsWav) { ", tel quel" } else { ", converti" })
}

# --- 2. the executable -----------------------------------------------------
Say "compilation"
Run "cmd.exe" @("/c", "scripts\build.cmd", "windows-msvc-release", "daw_app")
$exe = Join-Path $Release "DAW IA.exe"
$pdb = Join-Path $Release "DAW IA.pdb"
if (-not (Test-Path -LiteralPath $pdb)) { Fail "la base de symboles : $pdb" }
# The plugins' host, looked for beside the executable (Main.cpp): without it no VST3 or CLAP starts (missing
# in earlier versions).
$pluginHost = Join-Path $Release "daw-plugin-host.exe"
if (-not (Test-Path -LiteralPath $pluginHost)) { Fail "l'hote des plugins : $pluginHost" }

Remove $Stage
Remove $Work
New-Item -ItemType Directory -Force $Stage, $Work | Out-Null
Copy-Item -LiteralPath $exe -Destination $Stage
Copy-Item -LiteralPath $pluginHost -Destination $Stage
Copy-Item -LiteralPath $uv -Destination (Join-Path $Stage "uv.exe")
# The French page is not in every copy of the repository: without it, About shows the English one.
$french = Join-Path (Join-Path $Root "docs") "licences-tierces.md"
if (Test-Path -LiteralPath $french) { Copy-Item -LiteralPath $french -Destination (Join-Path $Stage "licences.txt") }
Copy-Item -LiteralPath (Join-Path $Root "docs\third-party-licenses.md") -Destination (Join-Path $Stage "licenses.txt")
# The licence of Proof itself, and its NOTICE where the repository has one.
Copy-Item -LiteralPath (Join-Path $Root "LICENSE") -Destination $Stage
$notice = Join-Path $Root "NOTICE"
if (Test-Path -LiteralPath $notice) { Copy-Item -LiteralPath $notice -Destination $Stage }
# The instruments Proof ships: the piano, beside the executable, where the engine looks.
Copy-Item -LiteralPath (Join-Path $Root "assets\instruments") -Destination (Join-Path $Stage "instruments") -Recurse
if (-not (Test-Path -LiteralPath (Join-Path $Stage "instruments\piano\instrument.json"))) {
    Fail "le piano de Proof manque : assets\instruments\piano\instrument.json"
}
# The fonts are in the binary; the OFL asks for its text to travel with them.
$FontLicences = New-Item -ItemType Directory -Force (Join-Path $Stage "fonts-OFL")
Copy-Item -Path (Join-Path $Root "core\ui\fonts\*-LICENSE.txt") -Destination $FontLicences

# --- 3. Python and the services --------------------------------------------
Say "Python $PythonVersion"
$pythons = Join-Path $Package "pythons"
Run $uv @("python", "install", $PythonVersion, "--install-dir", $pythons, "--no-bin", "--no-registry")
$python = Get-ChildItem -LiteralPath $pythons -Directory | Where-Object { $_.Name -like "cpython-$PythonVersion-windows-x86_64-*" } | Select-Object -First 1
if ($null -eq $python) { Fail "Python $PythonVersion pas installe dans $pythons" }
Copy-Item -LiteralPath $python.FullName -Destination (Join-Path $Stage "python") -Recurse

Say "services"
$services = Join-Path $Stage "services"
New-Item -ItemType Directory -Force $services | Out-Null
foreach ($name in @("pyproject.toml", "uv.lock", "README.md")) {
    Copy-Item -LiteralPath (Join-Path $Root "services\$name") -Destination $services
}
Copy-Item -LiteralPath (Join-Path $Root "services\src") -Destination $services -Recurse
Get-ChildItem -LiteralPath $services -Recurse -Directory -Filter "__pycache__" | ForEach-Object { Remove $_.FullName }

# The base environment, built as the installed application will build it,
# to fill the cache it will build it from.
$env:UV_PYTHON = Join-Path $Stage "python\python.exe"
$env:UV_PYTHON_DOWNLOADS = "never"
$env:UV_CACHE_DIR = Join-Path $Stage "cache-uv"
$env:UV_FROZEN = "1"
$env:UV_NO_DEV = "1"
$env:UV_NO_CONFIG = "1"
Run $uv @("sync", "--project", $services)
Remove (Join-Path $services ".venv")
# What the cache keeps of this folder and of its Python: the installed application asks both of its own.
(Get-ChildItem -LiteralPath $env:UV_CACHE_DIR -Recurse -File -Filter "_editable_impl_*.pth") | ForEach-Object { Remove $_.DirectoryName }
foreach ($name in @("interpreter-v4", "sdists-v9")) { Remove (Join-Path $env:UV_CACHE_DIR $name) }
foreach ($name in @("UV_PYTHON", "UV_PYTHON_DOWNLOADS", "UV_CACHE_DIR", "UV_FROZEN", "UV_NO_DEV", "UV_NO_CONFIG")) {
    Remove-Item "Env:$name"
}

# --- 4. the demonstration --------------------------------------------------
Say "demonstration"
$sounds = Join-Path $Work "sons"
New-Item -ItemType Directory -Force $sounds | Out-Null
Run $uv @("run", "--project", (Join-Path $Root "services"), "python", (Join-Path $Root "services\tools\demo_batterie.py"), (Join-Path $sounds "batterie"))
if ($Song -and -not $SongIsWav) {
    Run $ffmpeg @("-hide_banner", "-loglevel", "error", "-i", $Song, "-map_metadata", "-1", "-fflags", "+bitexact", "-c:a", "pcm_s16le", (Join-Path $sounds "morceau.wav"))
} elseif ($Song) {
    Copy-Item -LiteralPath $Song -Destination (Join-Path $sounds "morceau.wav")
}

$built = Join-Path $Work "fabrication"
# --relaunched: beside a Proof left open, a second one starts instead of handing over and leaving.
$arguments = "--fabriquer-demonstration `"$sounds`" --project `"$built\demo.dawproj`" --layout `"$built\layout.xml`" --reglages `"$built\reglages`" --langue en --no-copilot --relaunched"
New-Item -ItemType Directory -Force $built | Out-Null
$process = Start-Process -FilePath (Join-Path $Stage "DAW IA.exe") -ArgumentList $arguments -PassThru
if (-not $process.WaitForExit(600000)) { $process.Kill(); Fail "la fabrication de la demonstration n'a pas fini en 10 minutes" }
$report = Join-Path $sounds "rapport.md"
if (-not (Test-Path -LiteralPath $report)) { Fail "pas de rapport de la fabrication" }
$said = Get-Content -LiteralPath $report -Encoding UTF8 | Where-Object { $_ -match "en .chec" } | Select-Object -Last 1
if ($said -notmatch " 0 en .chec") { Fail "la fabrication de la demonstration : $said" }

$demo = Join-Path $Stage "demo"
New-Item -ItemType Directory -Force (Join-Path $demo "sons") | Out-Null
Copy-Item -LiteralPath (Join-Path $built "demo.dawproj") -Destination $demo -Recurse
# The drums the installer ships are those of assets\sons-livres, a single kit: the
# synthesised ones above only make the demonstration, whose project keeps them in its own store.
Copy-Item -LiteralPath (Join-Path $Root "assets\sons-livres") -Destination (Join-Path $demo "sons\batterie") -Recurse
if ($Song) { Copy-Item -LiteralPath (Join-Path $sounds "morceau.wav") -Destination (Join-Path $demo "sons") }

# Nothing installed says in which folder it was built.
$latin = [Text.Encoding]::GetEncoding(28591)
foreach ($file in Get-ChildItem -LiteralPath $Stage -Recurse -File) {
    if ($latin.GetString([IO.File]::ReadAllBytes($file.FullName)).IndexOf("$Root", [StringComparison]::OrdinalIgnoreCase) -ge 0) {
        Fail "$($file.FullName) dit le dossier de la construction"
    }
}

# --- 5. the installer ------------------------------------------------------
Say "installeur"
Run $Iscc @("/Q", "/DVersion=$Version", "/DStage=$Stage", "/DOutput=$Package", (Join-Path $Root "scripts\installer\daw-ia.iss"))
$installer = Join-Path $Package "Proof-Studio-$Version-installation.exe"
Copy-Item -LiteralPath $pdb -Destination (Join-Path $Package "Proof-Studio-$Version-$Commit.pdb")

# --- 6. what was built -----------------------------------------------------
$stageBytes = (Get-ChildItem -LiteralPath $Stage -Recurse -File | Measure-Object Length -Sum).Sum
$lines = @(
    "Proof Studio $Version",
    "commit $Commit",
    "uv $UvVersion, Python $PythonVersion, Inno Setup $InnoVersion",
    "morceau : $SongFrom",
    ("installeur {0} : {1:N1} Mo, SHA-256 {2}" -f (Split-Path -Leaf $installer), ((Get-Item -LiteralPath $installer).Length / 1MB), (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash.ToLower()),
    ("installe : {0:N0} Mo" -f ($stageBytes / 1MB)),
    ("symboles : Proof-Studio-$Version-$Commit.pdb, SHA-256 {0}" -f (Get-FileHash -LiteralPath $pdb -Algorithm SHA256).Hash.ToLower())
)
[IO.File]::WriteAllLines((Join-Path $Package "paquet.txt"), $lines)
$lines | ForEach-Object { Write-Host $_ }
