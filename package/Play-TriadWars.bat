@echo off
rem Starts the local Triad Wars service emulator (if it is not already running) and then
rem the game. See LocalServer\README.md and SETUP.txt.
rem
rem The Python it runs is the one in this folder's python\, so nothing has to be installed
rem and nothing has to be on PATH. Set TWP_PYTHON to use another interpreter.
setlocal
set "ROOT=%~dp0"
set "PYTHON=%TWP_PYTHON%"
if not defined PYTHON set "PYTHON=%ROOT%python\python.exe"
if not exist "%PYTHON%" (
    echo The Python that came with this folder is missing:
    echo     %PYTHON%
    echo.
    echo Unzip the whole folder again, keeping python\ next to the .bat files.
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%LocalServer\start.ps1" -Python "%PYTHON%"
if errorlevel 1 (
    echo.
    echo The local server could not be started. See the message above.
    pause
    exit /b 1
)

start "" /D "%ROOT%" "%ROOT%TriadWars.exe"
endlocal
