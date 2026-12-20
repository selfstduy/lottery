@echo off
REM Setup transparent TCP redirection:
REM     43.137.17.57:80  --->  47.110.44.46:8000
REM Run redirect_to_mock_undo.bat to revert.

setlocal
set ORIG_IP=43.137.17.57
set ORIG_PORT=80
set NEW_IP=47.110.44.46
set NEW_PORT=8000
if /i "%~1"=="silent" set SILENT=1

net session >nul 2>&1
if errorlevel 1 (
    if defined SILENT exit /b 1
    echo [ERROR] please right-click this file and "Run as administrator".
    pause & exit /b 1
)

if not defined SILENT echo [1/3] starting IP Helper service (required by portproxy)...
sc config iphlpsvc start= auto >nul
sc start iphlpsvc >nul 2>&1

if not defined SILENT echo [2/3] adding virtual loopback IP %ORIG_IP% (if not already there)...
powershell -NoProfile -ExecutionPolicy Bypass -Command "if (-not (Get-NetIPAddress -IPAddress '%ORIG_IP%' -ErrorAction SilentlyContinue)) { New-NetIPAddress -InterfaceIndex 1 -IPAddress '%ORIG_IP%' -PrefixLength 8 | Out-Null; if (-not $?) { exit 1 } }"
if errorlevel 1 exit /b 1

if not defined SILENT echo [3/3] adding portproxy %ORIG_IP%:%ORIG_PORT% -^> %NEW_IP%:%NEW_PORT%...
netsh interface portproxy delete v4tov4 listenport=%ORIG_PORT% listenaddress=%ORIG_IP% >nul 2>&1
netsh interface portproxy add v4tov4 listenport=%ORIG_PORT% listenaddress=%ORIG_IP% connectport=%NEW_PORT% connectaddress=%NEW_IP%
if errorlevel 1 exit /b 1

if not defined SILENT (
    echo.
    echo Current portproxy rules:
    netsh interface portproxy show v4tov4
    echo.
    echo ==========================================================
    echo DONE.
    echo  - AA.exe POST http://%ORIG_IP%:%ORIG_PORT%/...   -^> forwarded
    echo  - to mock backend at http://%NEW_IP%:%NEW_PORT%/...
    echo Run redirect_to_mock_undo.bat to revert.
    echo ==========================================================
    pause
)
exit /b 0
