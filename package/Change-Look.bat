@echo off
rem Pick one of the curated outfits for your enforcer, then start the game with
rem Play-TriadWars.bat. Run this with the game and the local server closed: the
rem server holds your profile in memory while it runs.
rem See LocalServer\README.md ("The outfit lookbook").
setlocal
set "ROOT=%~dp0"
set "PYTHON=%ROOT%python\python.exe"
if not exist "%PYTHON%" (
    echo The Python that came with this folder is missing: python\python.exe
    echo Unzip the whole folder again, keeping python\ next to the .bat files.
    pause
    exit /b 1
)

"%PYTHON%" "%ROOT%LocalServer\tools\playermodel.py" menu
echo.
pause
endlocal
