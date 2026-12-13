@echo off
setlocal
if not exist build mkdir build
where cl >nul 2>nul || call "%ProgramFiles(x86)%\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
where cl >nul 2>nul || call "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
rc.exe /nologo /fo build\pixelward.res src\pixelward.rc || exit /b 1
cl.exe src\main.cpp /nologo /std:c++17 /O2 /MT /EHsc /W3 /Fo:build\ /Fe:build\pixelward.exe /link /SUBSYSTEM:WINDOWS build\pixelward.res
exit /b %ERRORLEVEL%
