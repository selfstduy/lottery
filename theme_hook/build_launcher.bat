@echo off
setlocal
set VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Professional
set VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvars32.bat

call "%VCVARS%" >nul

set SRC=%~dp0launcher.cpp
set RC=%~dp0launcher.rc
set RES=%~dp0obj\launcher.res
set OUT=%~dp0..\AA_launcher_new.exe
set FINAL=%~dp0..\传奇.exe
set OBJDIR=%~dp0obj
if not exist "%OBJDIR%" mkdir "%OBJDIR%"

rc /nologo /fo "%RES%" "%RC%"
if errorlevel 1 (
    echo RESOURCE COMPILE FAILED
    exit /b 1
)

cl /nologo /MT /O2 /EHsc /std:c++17 ^
   /D_CRT_SECURE_NO_WARNINGS ^
   /Fo"%OBJDIR%\\" /Fe"%OUT%" "%SRC%" "%RES%" ^
   /link /SUBSYSTEM:WINDOWS /MACHINE:X86 ^
   kernel32.lib user32.lib advapi32.lib shell32.lib

if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
move /y "%OUT%" "%FINAL%" >nul
echo BUILT: %FINAL%
del /q "%OBJDIR%\*.obj" "%OBJDIR%\*.res" 2>nul
rmdir "%OBJDIR%" 2>nul
