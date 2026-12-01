@echo off
rem Builds the driverless d3d11.dll proxy used by SchwaINTERNAL in HVCI /
rem Secure Boot environments. Output: proxy\out\d3d11.dll
setlocal EnableExtensions
cd /d "%~dp0"

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if exist "%VCVARS%" call "%VCVARS%" >nul
where cl >nul 2>&1
if errorlevel 1 (
    echo [ERROR] MSVC not found.
    exit /b 1
)

if not exist out mkdir out

cl /nologo /O2 /MT /W3 /DUNICODE /D_UNICODE /LD ^
   /Fo:out\ /Fd:out\d3d11.pdb ^
   d3d11_proxy.c ^
   /link /OUT:out\d3d11.dll /SUBSYSTEM:WINDOWS kernel32.lib user32.lib
if errorlevel 1 exit /b 1

if not exist out\d3d11.dll (
    echo [ERROR] link produced no dll
    exit /b 1
)
for %%F in (out\d3d11.dll) do echo PROXY_BUILD_OK  -^>  %%~nxF  (%%~zF bytes)
exit /b 0
