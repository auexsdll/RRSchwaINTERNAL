@echo off
rem Builds the driverless renderer proxies used by SchwaINTERNAL in HVCI /
rem Secure Boot environments. One DLL per variant; the loader picks the one the
rem game actually imports.
rem   out\d3d11.dll / out\dxgi.dll / out\xinput1_4.dll      (build output)
rem   ..\payloads\<same>                                     (embedded resources)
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
if not exist ..\payloads mkdir ..\payloads

call :build 1 d3d11      || exit /b 1
call :build 2 dxgi       || exit /b 1
call :build 3 xinput1_4  || exit /b 1

echo PROXY_BUILD_OK
exit /b 0

:build
setlocal
set "KIND=%~1"
set "NAME=%~2"
echo [proxy] %NAME%.dll  (PROXY_KIND=%KIND%)
cl /nologo /O2 /MT /W3 /DUNICODE /D_UNICODE /DPROXY_KIND=%KIND% /LD ^
   /Fo:out\ /Fd:out\%NAME%.pdb ^
   proxy.c ^
   /link /OUT:out\%NAME%.dll /SUBSYSTEM:WINDOWS kernel32.lib user32.lib
if errorlevel 1 exit /b 1
if not exist out\%NAME%.dll (
    echo [ERROR] link produced no %NAME%.dll
    exit /b 1
)
copy /y out\%NAME%.dll ..\payloads\%NAME%.dll >nul
for %%F in (out\%NAME%.dll) do echo   built %%~nxF  (%%~zF bytes)
endlocal
exit /b 0
