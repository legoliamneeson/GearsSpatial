@echo off
setlocal
cd /d "%~dp0"
py -3.13 -c "import struct, tkinter, frida; assert struct.calcsize('P') == 8" >nul 2>&1
if errorlevel 1 (
  echo Requires 64-bit Python 3.13 with Tkinter and Frida 17.25.1. See README.txt.
  pause
  exit /b 1
)
py -3.13 "%~dp0run_spatial.py" --dll "%~dp0GearsSpatial.dll" --mode stop --seconds 1
set "gearsReleaseExitCode=%errorlevel%"
if not "%gearsReleaseExitCode%"=="0" pause
exit /b %gearsReleaseExitCode%
