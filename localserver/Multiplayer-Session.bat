@echo off
rem Multiplayer-Session.bat - the launcher half of a LAN session.
rem
rem   Multiplayer-Session.bat host                  host a session
rem   Multiplayer-Session.bat host 123456 1234      host, with the id and password you want
rem   Multiplayer-Session.bat join 123456 192.168.1.5 1234
rem   Multiplayer-Session.bat stop                  leave, and point the client at localhost
rem   Multiplayer-Session.bat show                  what the client points at right now
rem
rem The game's debug menu (Insert) has the same session, with a page of its own. This is for
rem the part a menu inside the game cannot do: a joining client has to be told which machine
rem to talk to, and that is read once, when the client starts.
setlocal
cd /d "%~dp0"
set PY=..\python\python.exe
if not exist "%PY%" set PY=python

if "%~1"=="" goto :help
if /i "%~1"=="host" goto :host
if /i "%~1"=="join" goto :join
if /i "%~1"=="stop" goto :stop
if /i "%~1"=="show" goto :show
goto :help

:host
if "%~2"=="" (
    "%PY%" sessionpeer.py start
) else (
    "%PY%" sessionpeer.py start --id %~2 --password %~3
)
goto :end

:join
if "%~2"=="" goto :joinhelp
if "%~3"=="" goto :joinhelp
"%PY%" sessionpeer.py join --id %~2 --host %~3 --password %~4
if errorlevel 1 goto :end
echo.
echo Start TriadWars.exe now. In the game, press Insert and open the Session page:
echo the ID is the one you were given, and the Players row shows the host.
goto :end

:joinhelp
echo Usage: Multiplayer-Session.bat join SESSIONID HOSTADDRESS [PASSWORD]
echo    e.g. Multiplayer-Session.bat join 123456 192.168.1.5 1234
goto :end

:stop
"%PY%" sessionpeer.py stop
goto :end

:show
"%PY%" sessionpeer.py show
goto :end

:help
echo Multiplayer-Session.bat - play on a friend's map over your own network.
echo.
echo   host                       start a session on this machine
echo   host ID PASSWORD           the same, with the id and password you pick
echo   join ID HOST [PASSWORD]    join the session a friend is hosting
echo   stop                       leave, and point the client back at this machine
echo   show                       what the client points at, and any session
echo.
echo Both players need this folder. Nothing is installed and no port is forwarded:
echo it is the same network, and the host's own server is the session's server.
goto :end

:end
endlocal
