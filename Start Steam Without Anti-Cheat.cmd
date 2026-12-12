@echo off
setlocal
rem Single-player development launch; no global environment changes.
set "EOS_USE_ANTICHEATCLIENTNULL=1"
set "SteamAppId=2523720"
set "SteamGameId=2523720"
cd /d "F:\SteamLibrary\steamapps\common\Gears of War Reloaded\Binaries_x64"
start "" "GOWDE-Steam.exe"
endlocal
