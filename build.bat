@echo off
rem Build SchwaINTERNAL.exe - the single-file internal loader.
setlocal EnableExtensions
cd /d "%~dp0"

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if exist "%VCVARS%" call "%VCVARS%" >nul
where cl >nul 2>&1
if errorlevel 1 (
    echo [ERROR] MSVC not found. Install Visual Studio Build Tools 2022.
    exit /b 1
)

if not exist build mkdir build

rem --- driverless proxy variants (embedded resources) ------------------------
if not exist payloads\d3d11.dll     goto buildproxy
if not exist payloads\dxgi.dll      goto buildproxy
if not exist payloads\xinput1_4.dll goto buildproxy
goto proxydone
:buildproxy
echo [0/3] driverless proxies
call proxy\build_proxy.bat
if errorlevel 1 exit /b 1
:proxydone

echo [1/3] resources
rc /nologo /fo build\resources.res src\resources.rc
if errorlevel 1 exit /b 1

echo [2/3] compile + link
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /W3 ^
   /Fobuild\ /Fe:build\SchwaINTERNAL.exe ^
   src\schwa_internal.cpp build\resources.res ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ^
   user32.lib gdi32.lib gdiplus.lib winhttp.lib bcrypt.lib ole32.lib shell32.lib ^
   advapi32.lib winmm.lib comctl32.lib dwmapi.lib uxtheme.lib iphlpapi.lib
if errorlevel 1 exit /b 1

echo [3/3] verify output
if not exist build\SchwaINTERNAL.exe (
    echo [ERROR] link produced no exe
    exit /b 1
)
for %%F in (build\SchwaINTERNAL.exe) do echo BUILD_OK  -^>  %%~nxF  (%%~zF bytes)
exit /b 0
