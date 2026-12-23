@echo off
rem SPDX-License-Identifier: AGPL-3.0-only
rem Copyright (C) 2026 Samy B and contributors

rem The installer of Proof Studio, in one command. See scripts\package.ps1.
rem   scripts\package.cmd [-Song <the demonstration's finished song>]
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0package.ps1" %*
exit /b %ERRORLEVEL%
