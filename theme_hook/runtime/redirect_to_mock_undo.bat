@echo off
REM Revert the redirection created by redirect_to_mock_setup.bat.
REM MUST be run as Administrator.

setlocal
set ORIG_IP=43.137.17.57
set ORIG_PORT=80
if /i "%~1"=="silent" set SILENT=1

net session >nul 2>&1
if errorlevel 1 (
    if defined SILENT exit /b 1
    echo [ERROR] please right-click this file and "Run as administrator".
    pause & exit /b 1
)

if not defined SILENT echo removing portproxy %ORIG_IP%:%ORIG_PORT% ...
netsh interface portproxy delete v4tov4 listenport=%ORIG_PORT% listenaddress=%ORIG_IP% 2>nul

if not defined SILENT echo removing virtual loopback IP %ORIG_IP% ...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Remove-NetIPAddress -IPAddress '%ORIG_IP%' -Confirm:$false -ErrorAction SilentlyContinue"

if not defined SILENT (
    echo.
    echo Current portproxy rules:
    netsh interface portproxy show v4tov4
    echo.
    echo DONE. AA.exe will go to the real cloud again.
    pause
)
exit /b 0
