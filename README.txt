Gears of War: Reloaded - Complete Atmos + Visuals 0.7.1

SUPPORTED BUILDS
Steam 1.0.381.6947 and Xbox / Game Pass 1.0.260.0, Windows x64, single-player.
Other executable versions are rejected until verified.

SETUP
1. Extract the entire ZIP to a writable folder. Do not run from inside the ZIP.
2. Install 64-bit Python 3.13 with pip, Tkinter and the Python Launcher.
   Official download: https://www.python.org/downloads/windows/
3. Open Command Prompt and run: py -3.13 -m pip install frida==17.25.1
4. Keep Steam running and signed in when using the Steam game.
5. Run a Start CMD below. On first launch, select GOWDE-Steam.exe or GOWDE-WinGDK.exe
   from your installed game's Binaries_x64 directory. Configure Game.cmd changes it later.
6. Press Home in the game for the ReShade overlay. RenoDX is in its Add-ons tab.
   For HDR, enable Windows HDR and configure RenoDX for your display's peak brightness.

LAUNCH OPTIONS
Start Atmos + ReShade + RenoDX.cmd: spatial audio plus graphics.
Start ReShade + RenoDX.cmd: graphics only; does not load or require GearsSpatial.dll.
Stop Atmos.cmd: restore native audio; ReShade stays loaded until game exit.
The Immersive mix is the default. Configure Game.cmd also offers Directional.
For Atmos, enable Dolby Atmos for home theater on your Windows playback endpoint.
Dolby Access and compatible hardware are separate requirements and are not bundled.

SINGLE-PLAYER LAUNCH AND ANTI-CHEAT
The Steam launch uses Epic's documented EOS_USE_ANTICHEATCLIENTNULL=1 debug setting
and the installed game's Steam app identity (2523720). These are set only in the
child game's environment, not in system settings. The loader rejects an active
protected session. This launch is for single-player, not protected multiplayer.
To return to the normal launch path, close the game and start it through Steam normally.
Do not delete or rename anti-cheat files or disable system services.
Epic documentation:
https://dev.epicgames.com/docs/epic-online-services/trust-and-safety/anti-cheat-interfaces/using-anti-cheat

IMPORTANT
Close Reloaded before using a Start CMD; ReShade loads before graphics initialization.
Use one launcher at a time. Keep its window open (minimizing it is fine) until game exit.
Changing modes requires a full game restart; an already loaded audio DLL cannot be unloaded.
Python 3.13 and Frida are prerequisites, not bundled runtimes. No C++ build tools are
needed to run the supplied binaries. The game, Dolby software and game assets are not included.
ReShade 6.8.0 and the existing gearsreloaded RenoDX addon are included.
This clean release has no enabled ReShade FX effects or shader collection; RenoDX runs
as an addon and needs no FX collection. Optional FX files can be added under reshade-shaders.
Your game selection and settings are saved locally on first use. No publisher's personal
paths, monitor calibration, screenshots, logs, DevKit addon or presets are shipped.

NOTICES
ReShade: BSD 3-Clause, Patrick Mours. See licenses/ReShade-BSD-3-Clause.txt.
RenoDX: MIT, Carlos Lopez Jr. See licenses/RenoDX-MIT.txt.
GearsSpatial includes MinHook: BSD; see licenses/MinHook-BSD.txt.
