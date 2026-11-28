@echo off
setlocal
pushd "%~dp0"
if not defined LAUNCHER_PREMAKE set "LAUNCHER_PREMAKE=premake5"
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\fetch-deps.ps1
if errorlevel 1 goto failed
"%LAUNCHER_PREMAKE%" generate-buildinfo
if errorlevel 1 goto failed
"%LAUNCHER_PREMAKE%" %* vs2022
if errorlevel 1 goto failed
popd
exit /b 0
:failed
popd
exit /b 1
