@echo off
rem SPDX-License-Identifier: AGPL-3.0-only
rem Copyright (C) 2026 Samy B and contributors

rem The images of the Proof Studio brand, from assets\marque:
rem   scripts\marque.cmd
rem The icon at every Windows size, the word "proof" as outlines, the PNG of
rem the application and of the installer. See scripts\marque.py. Replayable.
setlocal
set ROOT=%~dp0..
uv run --no-project --with resvg-py==0.5.0 --with fonttools==4.54.1 --with pillow==11.3.0 python -I "%ROOT%\scripts\marque.py"
exit /b %ERRORLEVEL%
