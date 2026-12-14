# Gears Spatial 0.7 — Steam, Atmos and ReShade

**[Audio-only preview guide](Audio-Guide.md)** covers portable setup, rollback, diagnostics and mix controls. The older release instructions follow below.

An experimental single-player audio mod for **Gears of War: Reloaded, Xbox / Game Pass build 1.0.260.0 and Steam build 1.0.381.6947**. It uses the game's measured sound positions to produce a height-aware 7.1.4 mix through Windows Spatial Sound. Windows/Dolby adapts that mix to the playback system, including a 5.1.4 soundbar with rear speakers. The launcher can also load ReShade from this folder.

## Set up the ZIP on another PC

This is an extractable application folder. **Python and Frida are separate prerequisites and are not bundled in the ZIP.** Install them once on each PC. No Visual Studio or CMake installation is needed to run the mod.

You need:

- 64-bit Windows 10 or 11 and a supported **Xbox / Game Pass 1.0.260.0 or Steam 1.0.381.6947** installation.
- **64-bit Python 3.13**, including pip, Tcl/Tk (Tkinter) and the Python Launcher.
- **Frida 17.25.1** for that Python installation.
- Dolby Access configured and **Dolby Atmos for home theater** selected on the intended Windows output, with a compatible HDMI audio connection. See [Microsoft's spatial-sound setup guidance](https://learn.microsoft.com/en-us/windows/win32/coreaudio/spatial-sound).

### Install Python and Frida with one command

On a new PC, open **Command Prompt** (not PowerShell) and paste this entire line:

```bat
winget install --id Python.Python.3.13 --exact --architecture x64 --scope user --source winget --silent --accept-package-agreements --accept-source-agreements && "%LOCALAPPDATA%\Programs\Python\Python313\python.exe" -m pip install frida==17.25.1
```

This uses Windows Package Manager to install Python into its default per-user folder, then installs the tested Frida version. It calls Python by its full path so a newly opened terminal is not required. Internet access is needed for these downloads. [Windows Package Manager install options](https://learn.microsoft.com/en-us/windows/package-manager/winget/install).

If WinGet reports that Python 3.13 is already installed, install Frida with:

```bat
py -3.13 -m pip install frida==17.25.1
```

If `winget` is unavailable, install or update [Microsoft App Installer](https://learn.microsoft.com/en-us/windows/package-manager/winget/). Alternatively, use the [standard Python 3.13 Windows installer](https://docs.python.org/3.13/using/windows.html), select the 64-bit version with pip, Tcl/Tk and the Python Launcher, then run the Frida command above.

Check the installation from Command Prompt:

```bat
py -3.13 -c "import struct, tkinter, frida; print('Python bits:', struct.calcsize('P') * 8); print('Frida:', frida.__version__)"
```

It should print **Python bits: 64** and **Frida: 17.25.1**. Importing Tkinter successfully also checks that the launcher's file-picker component is installed.

### First launch

1. Extract **the entire ZIP** into a writable folder. Keep the EXE, DLLs, Python scripts and supporting folders together. Run the extracted copy, not the EXE inside the ZIP.
2. Open **Gears Reloaded + Atmos.exe** and choose that PC's **GOWDE-WinGDK.exe** or **GOWDE-Steam.exe**, or select **Use installed Xbox game**. The ZIP excludes the original PC's saved game location.
3. Choose **Immersive** or **Directional** and set the ReShade checkbox as desired. Save the selection, then use the launcher to start the game.
4. If ReShade is enabled, keep the matching 64-bit **ReShade64.dll** in this folder; the loader also accepts a 64-bit `dxgi.dll`. Presets and the **reshade-shaders** folder provide the visual effects. Use the overlay shortcut saved in **ReShade.ini** to open its overlay.
5. If you remove or omit the ReShade DLL, run **Disable ReShade.cmd** or clear its checkbox before starting the game. This release does not automatically disable ReShade when its files are absent.

Each PC saves its own game path and preferences beside the launcher. Keep personal `launcher-settings.json` files out of a ZIP you share with another person.

## Start and choose a mix

Open **Gears Reloaded + Atmos.exe**. It uses your saved game location and starts both the audio mod and ReShade, if enabled. On the tested PC the folder remains **GearsSpatial-0.4** so existing shortcuts keep working; its contents are now **0.7**.

The default **Immersive** profile carries the game's existing source width into the ceiling. Narrow sources retain their focus; sources already spread across several directions retain a broader overhead image. Height follows the verified source elevation, with a smooth 5–55 degree transition and a centered image directly overhead. These are custom tuning choices informed by developer interviews and Dolby guidance, not the settings or proprietary mixes of another game.

**Directional** retains the tighter overhead panner from version 0.5. Open **Use Immersive Mix.cmd** or **Use Directional Mix.cmd** to save your choice for the next launcher session. You can also choose the mix in **Choose Game Location.cmd**, beside the ReShade preference.

For a comparison in an already-running single-player scene:

1. Run **Stop Spatial.cmd** and allow the existing controller to finish.
2. Run **Compare Placement.cmd**. It alternates Directional and Immersive every 20 seconds for 80 seconds, then restores native audio. Repeat a scene containing an elevated sound; watch the console for the active profile.
3. Save the mix you prefer and reopen **Gears Reloaded + Atmos.exe** to resume automatic audio.

**Start Immersive.cmd** and **Start Directional.cmd** run a manual controller until stopped. Run only one audio controller at a time. A newly started controller captures eligible voices created after it begins; some pre-existing loops may remain native until recreated. A fresh game launch provides the most consistent comparison.

## What changed

### CPU affinity

Open **Choose Game Location.cmd**, select **CPU affinity: use one thread per physical core for Gears**, and click **Save settings**. Leave it unchecked (default) for normal Windows scheduling. Restart the game after changing this option. It affects only the game process. Check the cpu_affinity entry in logs/launcher-state.json for the result.

### Audio behavior

- The Immersive panner derives ceiling width from the original front/center/side/rear source coefficients, retaining more of the game's existing source presentation.
- Center energy maps to the front height pair; side energy maps to the matching front/rear height pair; corner energy maps to its matching height corner. The mapping operates on channel power.
- Smooth height transitions transfer energy from the lower bed into the height bed. Their combined squared-coefficient energy is conserved; LFE is unchanged. This does not guarantee identical perceived loudness in every room.
- The 0.5 routing corrections, complete native restoration, queue preservation, linked peak limiter and heartbeat watchdog remain in place.
- Mix selection persists independently of the game path and ReShade setting. Existing settings migrate to Immersive automatically.

The source-width mapping uses the game's **final native matrix**, including the result of its spreading and creative weighting. It is not a new simulation of an emitter's physical dimensions. The bridge retains existing listener-relative coordinates, attenuation, Doppler and supported send filters. It does not guess whether a source is speech, a footstep or a weapon.

## Research and limits

See **ATMOS-RESEARCH.md** for the developer sources, what can be applied to Reloaded, and what remains unavailable. This release improves the custom bed-based panner. It does not import assets, recreate authored set pieces, add geometry-aware reflections, or implement Gears 5's dialogue-aware multiband mixing. No per-source dynamic Atmos objects are added.

Only verified positioned mono voices are redirected. Stereo/non-positional music, UI, cutscenes, unsupported sources and some existing loops retain their original path. Original reverb sends are preserved. Source effects are retained, but the complete downstream native dry-submix processing chain is not replicated. The bridge adds buffering delay.

The previous user listening test validated 0.5's complete dialogue/effects. It is not evidence that 0.6 sounds better. Current validation and any separate live listening results are recorded in **TEST-RESULTS-0.6.json**. The game's own scripts, voice budget and dialogue bank lifetime remain potential causes of game-side interruptions.

## Helper shutdown in 0.6.1

The launcher and manual audio controller now independently watch the actual Windows game process. A lost Frida shutdown notification no longer leaves them waiting indefinitely. A normal game exit ends the controller and the Steam-tracked launcher. If a connection call is stuck, a six-second fallback ends the helper's exact registered controller and then the helper itself. The game handle has query/wait access only; this code does not terminate Gears or unrelated Python processes. Process handles remain tied to their original process even after it exits; see [Microsoft's process-handle documentation](https://learn.microsoft.com/en-us/windows/win32/procthread/process-handles-and-identifiers).

The controller skips audio/graphics calls into an exited process. Cleanup waits are bounded, and the one-shot CLI closes itself after finishing its explicit cleanup, avoiding a further wait in transport-library finalization. Manual start/stop/compare windows close after success instead of always pausing. They remain open to display a genuine error.

This is a helper-only update: the 0.6 audio DLL, panning and ReShade configuration are unchanged. Existing logs showed clean recent exits; the reported intermittent case was not reproduced in the actual game. Tests using real temporary Windows processes cover missing notifications, blocked attach, blocked heartbeat, blocked cleanup and an unresponsive child controller. They confirmed that an unrelated Python process was preserved. See **TEST-RESULTS-0.6.1.json**.

## Stop and restore

**Stop Spatial.cmd** restores the original sends, matrices and filters and detaches the added capture branches. If the controller loses its connection, the native watchdog restores routing within approximately eight seconds. The audio DLL and hooks remain resident until the game exits; close Gears fully before replacing or restoring a native DLL.

On the original tested PC, earlier updates were backed up under **backups/before-0.6-...** and **backups/before-0.6.1-...**. The shareable ZIP does not create backups automatically. On another PC, fully close Gears and make a copy of the existing mod folder before replacing it with an update. Selecting Directional keeps the current helper while using the previous height panner.

## ReShade and existing visual settings

ReShade **6.8.0** remains **ReShade64.dll** beside the launcher. The early loader sets `RESHADE_BASE_PATH_OVERRIDE`, loads graphics hooks before rendering starts, then waits for audio readiness. Use your saved ReShade overlay shortcut in the game. If the game is already running without ReShade, it needs a fresh launch through the shortcut to load graphics hooks.

**Enable ReShade.cmd** and **Disable ReShade.cmd** save the next-launch preference. Stopping audio does not unload ReShade. A complete game exit removes both mods from memory. This audio update preserves the installed ReShade DLL, INI, presets, shaders and add-ons. The shared archive contains the earlier clean ReShade configuration and shaders; it excludes personal add-ons and presets.

## Compatibility

The bridge and launcher share a verified build table for Xbox / Game Pass 1.0.260.0 and Steam 1.0.381.6947. Both validate executable timestamp, image size and audio code signatures; the bridge also requires the native 8-channel / 48 kHz engine. Other game updates are rejected until verified. The original Xbox addresses are retained independently of the Steam addresses. Keep **game_builds.json** and **game_builds.py** with the runtime helpers.

## Steam launch

Keep Steam running and signed in. Choose **GOWDE-Steam.exe** from the game's **Binaries_x64** directory and enable ReShade in **Choose Game Location.cmd**. Fully close any running copy of Reloaded, then open **Gears Reloaded + Atmos.exe**. ReShade must load before graphics initialization, so an existing game session needs a restart. The installed Steam copy on this PC is already selected and ReShade is enabled.

The launcher uses Epic's documented process-local null-client debugging setting for the Steam single-player launch. No system-wide environment or game executable is changed. This is for single-player, not protected multiplayer. See [Epic's debugging documentation](https://dev.epicgames.com/docs/epic-online-services/trust-and-safety/anti-cheat-interfaces/using-anti-cheat).

To launch the game without the mods, with the same single-player setting, use **Start Steam Without Anti-Cheat.cmd** while Steam is running. This standalone script points to the installed Steam path supplied for this PC. Close the game and launch normally through Steam to use the normal launch path again.

The live Steam checkpoint test redirected 3,478 positional updates, reported zero routing failures and zero clipped samples, and restored native routing with no voices left muted. The user reported normal dialogue and effects. Mixer, build-gate, loader-lifecycle, settings and helper-exit tests pass. A fresh Steam launch then loaded ReShade 6.8.0 and the Atmos controller together; the user confirmed that the overlay and audio both work. **TEST-RESULTS-0.7.json** records the combined-launch results.

This package needs **64-bit Python 3.13**, its **Tkinter** component, and **Frida 17.25.1**, already installed on the tested PC. They are not bundled into the small launcher EXE. Keep all package files together in a writable folder. Enable Dolby Atmos for home theater on the intended Windows endpoint. This workflow is for single-player and does not change anti-cheat settings or bypass access controls.

The source directory includes the bridge, launcher, controller, checks and MinHook v1.3.4 with its license. Build with CMake and Visual Studio C++ x64 tools. ReShade is unmodified and its BSD license is included as **RESHADE-LICENSE.md**. Shader files retain their original author notices. The shareable ZIP excludes saved game paths, logs, backups, caches and personal visual settings.

## Repository versions

The [v0.7.1 tag](https://github.com/legoliamneeson/GearsSpatial/tree/v0.7.1) preserves the complete release ZIP contents. The archived release manifest applies to that tag. The main branch includes later launcher and CPU affinity changes from the development folder. Local settings, logs and build caches are excluded.
