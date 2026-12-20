@echo off
setlocal
set GCC=D:\qtdev\Tools\mingw1310_64\bin\g++.exe
set SRC=%~dp0theme_hook.cpp
set OUT=%~dp0..\theme_hook.dll

REM Build as 32-bit because AA.exe is 32-bit (look at PE header)
"%GCC%" -m32 -shared -O2 -s ^
    -static -static-libgcc -static-libstdc++ ^
    -o "%OUT%" "%SRC%" ^
    -luser32 -lkernel32 -ladvapi32 -lws2_32 -lgdi32 ^
    -Wl,--kill-at,--enable-stdcall-fixup

if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
echo BUILT: %OUT%
