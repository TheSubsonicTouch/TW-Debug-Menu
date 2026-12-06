@echo off
rem Pick an outfit for your enforcer: the same numbered picker as Change-Look.bat.
rem (The original pack opened a Tk window here; the bundled Python has no Tk, and this
rem is the same choice from the same profile.)
setlocal
set "ROOT=%~dp0"
cd /d "%~dp0"
set "PYTHON=%ROOT%python\python.exe"
if not exist "%~dp0python\python.exe" (
    echo The Python that came with this folder is missing: python\python.exe
    pause
    exit /b 1
)
"%~dp0python\python.exe" "%~dp0LocalServer\tools\playermodel.py" menu
echo.
pause
endlocal
