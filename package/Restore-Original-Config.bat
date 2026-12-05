@echo off
rem Restores the original UserOptions.dat backup created on first launch.
setlocal
set "ROOT=%~dp0"
set "PYTHON=%ROOT%python\python.exe"
if not exist "%PYTHON%" (
    echo The Python that came with this folder is missing: python\python.exe
    pause
    exit /b 1
)
"%PYTHON%" "%ROOT%LocalServer\useroptions.py" restore
echo.
echo Original UserOptions.dat restored (if a backup existed).
pause
endlocal
