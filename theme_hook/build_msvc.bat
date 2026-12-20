@echo off
setlocal
set VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Professional
set VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvars32.bat

if not exist "%VCVARS%" (
    echo Cannot find vcvars32.bat at: %VCVARS%
    exit /b 1
)

call "%VCVARS%" >nul

set SRC=%~dp0theme_hook.cpp
set OUT=%~dp0..\theme_hook.dll
set OBJDIR=%~dp0obj
if not exist "%OBJDIR%" mkdir "%OBJDIR%"

cl /nologo /LD /MT /O2 /EHsc /std:c++17 /utf-8 ^
   /D_USRDLL /D_WINDLL /D_CRT_SECURE_NO_WARNINGS ^
   /Fo"%OBJDIR%\\" /Fe"%OUT%" "%SRC%" ^
   /link /SUBSYSTEM:WINDOWS /MACHINE:X86 ^
   user32.lib kernel32.lib advapi32.lib ws2_32.lib gdi32.lib

if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
echo BUILT: %OUT%
del /q "%OBJDIR%\*.obj" 2>nul
rmdir "%OBJDIR%" 2>nul
del /q "%~dp0..\theme_hook.exp" 2>nul
del /q "%~dp0..\theme_hook.lib" 2>nul
