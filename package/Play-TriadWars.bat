@echo off
rem Starts the local Triad Wars service emulator (if it is not already running)
rem and then the game. See LocalServer\README.md.
setlocal
set "ROOT=%~dp0"

rem Python is the one thing that has to be installed, and the message for it used to
rem scroll past in a minimised window. Ask here, where the player can read it.
where python >nul 2>nul
if errorlevel 1 (
    echo Python was not found on PATH.
    echo.
    echo Install Python 3.9 or newer from python.org and tick
    echo "Add python.exe to PATH" in the installer, then run this file again.
    echo.
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%LocalServer\start.ps1"
if errorlevel 1 (
    echo.
    echo The local server could not be started. See the message above.
    pause
    exit /b 1
)

start "" /D "%ROOT%" "%ROOT%TriadWars.exe"
endlocal
