@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Copyright (C) 2026 Luke Faez
rem Runs build.ps1 (build + all tests, no install) and writes everything to build-log.txt in the project root.
setlocal
set ROOT=%~dp0..\..
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\build.ps1" -NoInstall %* > "%ROOT%\build-log.txt" 2>&1
echo BUILD_EXIT_CODE=%ERRORLEVEL% >> "%ROOT%\build-log.txt"
endlocal
