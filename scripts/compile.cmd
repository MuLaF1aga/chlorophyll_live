@echo off
setlocal
pushd "%~dp0.."
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "BILI_VS=%%i"
if not defined BILI_VS exit /b 1
call "%BILI_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "PATH=%BILI_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%BILI_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/media-imports.ps1
if errorlevel 1 exit /b 1
cmake --preset x64-release %*
if errorlevel 1 exit /b 1
cmake --build --preset x64-release --parallel 8
exit /b %errorlevel%
