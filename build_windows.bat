@echo off
rem MatteFlow: builds the matte browser app and the Resolve plugin.
rem Run from "x64 Native Tools Command Prompt for VS 2022". Needs: Python 3.10+, CMake 3.24+, Git, CUDA Toolkit.
setlocal
cd /d "%~dp0"

echo.
echo === 1/2  Matte browser app
rem Builds in a private venv (.venv) so nothing is added to your system Python.
rem Prefers Python 3.12: pywebview's Windows backend (pythonnet) lags behind brand-new Python releases.
rem Set MF_PY to override, e.g.  set MF_PY=-3.13
if not defined MF_PY (
  set "MF_PY=-3"
  py -3.12 -c "pass" >nul 2>&1 && set "MF_PY=-3.12"
)
if not exist ".venv\Scripts\python.exe" (
  py %MF_PY% -m venv .venv || goto :fail
)
set "PY=%CD%\.venv\Scripts\python.exe"
"%PY%" --version
"%PY%" -m pip install --upgrade -r browser\requirements.txt pyinstaller || goto :fail
pushd browser
"%PY%" -m PyInstaller --noconfirm --clean --windowed --name MatteFlowBrowser ^
  --add-data "ui;ui" --add-data "..\mattes;starter_mattes" ^
  --collect-all webview --collect-all imageio_ffmpeg matteflow_browser.py || (popd & goto :fail)
popd

echo.
echo === 2/2  Resolve plugin (CUDA)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 %* || goto :fail
cmake --build build --config Release || goto :fail

echo.
echo Built. Close Resolve, then right-click install_windows.bat and choose "Run as administrator".
exit /b 0

:fail
echo.
echo Build failed, see the messages above.
exit /b 1
