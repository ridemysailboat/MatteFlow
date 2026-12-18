@echo off
rem Installs MatteFlow into C:\Program Files\Common Files\OFX\Plugins (needs administrator).
setlocal
cd /d "%~dp0"
net session >nul 2>&1 || (echo Please right-click this file and choose "Run as administrator". & pause & exit /b 1)
tasklist /fi "imagename eq Resolve.exe" | find /i "Resolve.exe" >nul && (echo Close DaVinci Resolve first, then run this again. & pause & exit /b 1)
where cmake >nul 2>&1 || call :find_vs_cmake
cmake --install build --config Release || (echo Install failed. Did build_windows.bat finish? & pause & exit /b 1)
echo.
echo MatteFlow is installed. Open Resolve and look for "MatteFlow" in Effects ^> Video Transitions.
pause
exit /b 0

:find_vs_cmake
rem CMake isn't on PATH outside a VS developer prompt: use the copy that ships with Visual Studio.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" exit /b 0
"%VSWHERE%" -latest -prerelease -products * -property installationPath > "%TEMP%\mf_vspath.txt"
set "VSPATH="
set /p VSPATH=<"%TEMP%\mf_vspath.txt"
if defined VSPATH set "PATH=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
exit /b 0
