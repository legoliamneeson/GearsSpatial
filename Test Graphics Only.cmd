@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -NonInteractive -Command "if (Get-Process -Name GOWDE-Steam,GOWDE-WinGDK -ErrorAction SilentlyContinue) { exit 1 }"
if errorlevel 1 (
  echo Close Gears Reloaded before this comparison. A fresh game session is required.
  pause
  exit /b 1
)
echo ReShade and RenoDX only: original game audio is used.
echo Compare FPS in the same scene with the same game settings.
py -3.13 "%~dp0auto_launch.py" --visuals-only
if errorlevel 1 pause
