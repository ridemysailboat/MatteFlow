@echo off
rem MatteFlow: builds a setup .exe to install MatteFlow on other computers.
rem   1. builds the plugin for every NVIDIA GPU CUDA 13 supports (RTX 20-series and newer;
rem      other PCs, or older cards, use the CPU path automatically) and the matte browser app
rem   2. packages both with Inno Setup into dist\MatteFlow-Setup-<version>.exe
rem Needs what build_windows.bat needs, plus Inno Setup 6. Can be double-clicked: it sets up the
rem Visual Studio 2022 x64 environment itself when it isn't already active.
setlocal
cd /d "%~dp0"
set "MF_VERSION=1.4.0"
set "MF_CUDA_ARCHS=75-real;80-real;86-real;89-real;90-real;100-real;120-real;120-virtual"

rem ---- Visual Studio 2022 x64 environment
where cl >nul 2>&1 && goto :have_vs
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo Visual Studio 2022 isn't installed. & goto :fail)
"%VSWHERE%" -latest -prerelease -products * -version "[17.0,18.0)" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%TEMP%\mf_vspath.txt"
set "VSPATH="
set /p VSPATH=<"%TEMP%\mf_vspath.txt"
if not defined VSPATH (echo Visual Studio 2022 with "Desktop development with C++" isn't installed. & goto :fail)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto :fail
:have_vs

rem ---- CUDA (read CUDA_PATH from the registry if this window predates the CUDA install)
rem Always take the CUDA_PATH* variables from the registry: a window opened before CUDA was installed
rem (or before an update) has stale or missing ones, and Visual Studio's CUDA build needs CUDA_PATH_V<ver>.
for /f "tokens=1,2,*" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" 2^>nul ^| findstr /b /c:"    CUDA_PATH"') do set "%%a=%%c"
set "MF_ARGS=-DCMAKE_CUDA_ARCHITECTURES=%MF_CUDA_ARCHS%"
if defined CUDA_PATH (
  set "PATH=%CUDA_PATH%\bin;%PATH%"
) else (
  echo WARNING: CUDA Toolkit not found, the installer will contain a CPU-only plugin.
  set "MF_ARGS=-DMATTEFLOW_CUDA=OFF"
)

rem ---- Inno Setup compiler
set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (echo Inno Setup 6 isn't installed: winget install JRSoftware.InnoSetup & goto :fail)

rem ---- build (fresh CMake folder so the GPU list is applied)
if exist build rmdir /s /q build
call build_windows.bat "%MF_ARGS%" || goto :fail

echo.
echo === Packaging
"%ISCC%" /Q "/DMyAppVersion=%MF_VERSION%" installer\MatteFlow.iss || goto :fail
echo.
echo Installer: %CD%\dist\MatteFlow-Setup-%MF_VERSION%.exe
exit /b 0

:fail
echo.
echo Installer build failed, see the messages above.
exit /b 1
