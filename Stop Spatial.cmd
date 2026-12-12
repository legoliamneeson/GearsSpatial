@echo off
title Gears Spatial 0.6.1
py -3.13 "%~dp0run_spatial.py" --dll "%~dp0GearsSpatial.dll" --mode stop
set "gearsSpatialExitCode=%errorlevel%"
if not "%gearsSpatialExitCode%"=="0" pause
exit /b %gearsSpatialExitCode%
