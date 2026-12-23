# Building Proof Studio

Two ways, from the shortest to the complete one.

| | What you get | You need | First build |
|---|---|---|---|
| [The core logic](#1-the-core-logic) | the domain, the view models, their tests | a C++20 compiler, CMake, Ninja | a few minutes |
| [The Python services](#2-the-python-services) | the services, their tests | uv | a minute |
| [The application](#3-the-application) | Proof Studio | Windows 10 or 11, 64-bit, 15 GB free | 30 to 60 minutes |

Most changes need only the first two.

## Tools (Windows)

From PowerShell, at the root of the clone:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\setup-windows.ps1
```

It installs Git, Python 3.12, uv, the Visual Studio 2022 Build Tools ("Desktop development with C++": MSVC, Windows
SDK, CMake, Ninja) and clang-format 18. Accept the prompts of Windows. `-DryRun` shows what it would do.

## Sources

```powershell
git clone https://github.com/proofstudio/proof-studio.git
cd proof-studio
```

**Do not clone with `--recursive` or `--recurse-submodules`.** Tracktion Engine's own JUCE submodule points to an SSH
address, and the clone fails without a GitHub SSH key. Proof uses `external/JUCE` instead. A clone in a short path
(`C:\src\proof-studio`) avoids Windows' limit of 260 characters.

## 1. The core logic

No submodule is needed.

```powershell
scripts\build.cmd domain-only
```

Then, from a *Developer PowerShell for VS 2022*, which puts CMake's `ctest` on the path:

```powershell
ctest --preset domain-only
```

On Linux, with clang and Ninja: `cmake --preset domain-only && cmake --build --preset domain-only`, then the same
`ctest`.

## 2. The Python services

```powershell
cd services
uv sync
uv run pytest
```

## 3. The application

It does not build on macOS or Linux yet. Fetch the five submodules once, from Git Bash:

```bash
./scripts/bootstrap-submodules.sh
```

Then, from PowerShell:

```powershell
scripts\build.cmd windows-msvc-release daw_app
```

`daw_app` builds the application alone, without the tests of the audio engine. Leave it out to build everything.

Always build through `scripts\build.cmd`: it finds Visual Studio, and sets the code page Ninja needs to follow the
headers (with a compiler that speaks another language than English, a changed header would otherwise not rebuild its
files).

CMake applies the patches of `docs/correctifs/` to JUCE and Tracktion Engine: the submodules then show as modified,
which is expected. If CMake says a patch `no longer applies` after you changed branch or pulled, the submodules still carry
its older version. Put them back, then build again (this discards any change of yours inside them):

```powershell
git submodule update --recursive --force
```

All the tests, once everything is built:

```powershell
ctest --preset windows-msvc-release
```

The tests labelled `audio` need a sound card or a real plugin, and the preset leaves them out.

## Run it

```powershell
& "build\windows-msvc-release\core\app\daw_app_artefacts\Release\DAW IA.exe"
```

The executable keeps its working name, as do the settings folders (`%APPDATA%\DAW IA`). The services come from
`services/`: run `uv sync` there first. The voice and the stems download their models the first time you use them.

## Let Proof check itself

Proof can play itself, through the same doors as you, and check the result:

```powershell
& "build\windows-msvc-release\core\app\daw_app_artefacts\Release\DAW IA.exe" --verify C:\temp\check --project C:\temp\check\project --layout C:\temp\check\layout.xml --reglages C:\temp\check\settings
```

Always use a throwaway folder: without `--layout` and `--reglages`, it writes over your own layout and settings. The
report is `rapport.md` in that folder. Do not touch the mouse meanwhile.

## Before each commit

From Git Bash: `./scripts/check-all.sh` (format, rules, Python tests).
