@echo off
REM SPDX-License-Identifier: GPL-3.0-only
REM DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
REM Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
REM this attribution must be kept unchanged in every copy and modified version.
rem DeskClock firmware installer - Windows launcher. Double-click this file.
setlocal
cd /d "%~dp0"
if not exist "tool\flash.py" (
    echo Please extract the whole ZIP file first, then run this file from the extracted folder.
    pause
    exit /b 1
)
if exist ".venv\Scripts\python.exe" goto haveenv

set "PY="
py -3 --version >nul 2>nul && set "PY=py -3"
if not defined PY python --version >nul 2>nul && set "PY=python"
if not defined PY (
    echo Python 3 is not installed.
    echo Install it from https://www.python.org/downloads/  then run this file again.
    echo Or in PowerShell:  winget install Python.Python.3.13
    pause
    exit /b 1
)
echo First run: setting up, needs internet, about 1 minute...
%PY% -m venv .venv
if errorlevel 1 (
    echo Could not create the Python environment.
    pause
    exit /b 1
)

:haveenv
".venv\Scripts\python.exe" -c "import esptool, serial" >nul 2>nul
if errorlevel 1 (
    ".venv\Scripts\python.exe" -m pip install --disable-pip-version-check -q -r tool\requirements.txt
    if errorlevel 1 (
        echo Installing esptool failed. Check the internet connection and run this file again.
        pause
        exit /b 1
    )
)
".venv\Scripts\python.exe" tool\flash.py %*
echo.
pause
