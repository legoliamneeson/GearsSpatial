"""Create clean complete and graphics-only release ZIPs from an installed bundle."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import zipfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parent.parent)
parser.add_argument('--version', default='0.8.0')
args = parser.parse_args()
if not re.fullmatch(r'\d+\.\d+\.\d+', args.version):
    parser.error('Use a three-part numeric version.')
root = args.root.resolve()
release = root / 'releases' / args.version
release.mkdir(parents=True, exist_ok=False)

COMMON = ('auto_launch.py', 'launcher_settings.py', 'process_lifetime.py',
          'reshade_loader.py', 'game_builds.py', 'game_builds.json', 'cpu_affinity.py',
          'ReShade64.dll', 'renodx-gearsreloaded.addon64')
ATMOS = ('GearsSpatial.dll', 'run_spatial.py', 'SpatialCheck.exe',
         'Gears Reloaded + Atmos.exe')
CONFIG = r'''[GENERAL]
EffectSearchPaths=.\reshade-shaders\Shaders\**
TextureSearchPaths=.\reshade-shaders\Textures\**
PresetPath=.\ReShadePreset.ini
PerformanceMode=0

[INPUT]
GamepadNavigation=1
InputProcessing=2
KeyOverlay=36,0,0,0

[OVERLAY]
TutorialProgress=4

[renodx]
SettingsMode=1
'''

def command_file(path, command):
    path.write_text('''@echo off
setlocal
cd /d "%~dp0"
py -3.13 -c "import struct, tkinter, frida; assert struct.calcsize('P') == 8" >nul 2>&1
if errorlevel 1 (
  echo Requires 64-bit Python 3.13 with Tkinter and Frida 17.25.1. See README.txt.
  pause
  exit /b 1
)
''' + command + '''
set "gearsReleaseExitCode=%errorlevel%"
if not "%gearsReleaseExitCode%"=="0" pause
exit /b %gearsReleaseExitCode%
''', encoding='utf-8', newline='\r\n')

def package(include_atmos):
    name = ('GearsSpatial-Complete-' if include_atmos else 'GearsReloaded-VisualsOnly-') + args.version
    folder = release / name
    folder.mkdir()
    for filename in COMMON + (ATMOS if include_atmos else ()):
        shutil.copy2(root / filename, folder / filename)
    licenses = folder / 'licenses'
    licenses.mkdir()
    for filename in ('ReShade-BSD-3-Clause.txt', 'RenoDX-MIT.txt') + (('MinHook-BSD.txt',) if include_atmos else ()):
        shutil.copy2(root / 'licenses' / filename, licenses / filename)
    command_file(folder / 'Start ReShade + RenoDX.cmd',
                 'py -3.13 "%~dp0auto_launch.py" --visuals-only')
    command_file(folder / 'Configure Game.cmd',
                 'py -3.13 "%~dp0auto_launch.py" --configure' + ('' if include_atmos else ' --visuals-only'))
    if include_atmos:
        command_file(folder / 'Start Atmos + ReShade + RenoDX.cmd',
                     'py -3.13 "%~dp0auto_launch.py" --with-reshade')
        command_file(folder / 'Stop Atmos.cmd',
                     'py -3.13 "%~dp0run_spatial.py" --dll "%~dp0GearsSpatial.dll" --mode stop --seconds 1')
        source = folder / 'source'
        source.mkdir()
        for path in (root / 'source').iterdir():
            if path.is_file() and path.suffix in ('.cpp', '.h', '.py', '.json', '.txt'):
                shutil.copy2(path, source / path.name)
        shutil.copytree(root / 'source' / 'vendor' / 'minhook', source / 'vendor' / 'minhook',
                        ignore=shutil.ignore_patterns('.git', 'build', '__pycache__', '*.obj', '*.pdb'))
    (folder / 'ReShade.ini').write_text(CONFIG, encoding='utf-8')
    (folder / 'ReShadePreset.ini').write_text('Techniques=\nTechniqueSorting=\n', encoding='utf-8')
    for directory in ('Shaders', 'Textures'):
        location = folder / 'reshade-shaders' / directory
        location.mkdir(parents=True)
        (location / 'README.txt').write_text('Optional ReShade FX files can be installed here. RenoDX does not require an FX shader collection.\n')
    mode_text = ('''Start Atmos + ReShade + RenoDX.cmd: spatial audio plus graphics.
Start ReShade + RenoDX.cmd: graphics only; does not load or require GearsSpatial.dll.
Stop Atmos.cmd: restore native audio; ReShade stays loaded until game exit.
The Immersive mix is the default. Configure Game.cmd also offers Directional.
For Atmos, enable Dolby Atmos for home theater on your Windows playback endpoint.
Dolby Access and compatible hardware are separate requirements and are not bundled.
''' if include_atmos else '''Start ReShade + RenoDX.cmd: graphics only, with the game's native audio.
This package contains no Atmos bridge, audio controller or mixer executable.
Dolby Access, Atmos hardware and the complete package are not required.
''')
    readme = f'''Gears of War: Reloaded - {'Complete Atmos + Visuals' if include_atmos else 'ReShade + RenoDX only'} {args.version}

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
{mode_text}
CPU AFFINITY (OPTIONAL)
Windows scheduling is the default. In Configure Game.cmd, check CPU affinity
and save settings to use one logical processor per physical core for Gears.
Restart the game after changing this option. It requires a single processor group.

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
ReShade 6.8.0 and the December 10, 2026 RenoDX Release build for Reloaded are included.
This clean release has no enabled ReShade FX effects or shader collection; RenoDX runs
as an addon and needs no FX collection. Optional FX files can be added under reshade-shaders.
Your game selection and settings are saved locally on first use. No publisher's personal
paths, monitor calibration, screenshots, logs, DevKit addon or presets are shipped.

NOTICES
ReShade: BSD 3-Clause, Patrick Mours. See licenses/ReShade-BSD-3-Clause.txt.
RenoDX: MIT, Carlos Lopez Jr. See licenses/RenoDX-MIT.txt.
''' + ('GearsSpatial includes MinHook: BSD; see licenses/MinHook-BSD.txt.\n' if include_atmos else '')
    (folder / 'README.txt').write_text(readme, encoding='utf-8')
    (folder / 'THIRD-PARTY.txt').write_text(
        'Third-party components retain their original licenses and author notices.\n'
        'ReShade: https://github.com/crosire/reshade\n'
        'RenoDX: https://github.com/clshortfuse/renodx\n'
        + ('MinHook: https://github.com/TsudaKageyu/minhook\n' if include_atmos else '')
        + 'Python and Frida are installed separately, not redistributed in this archive.\n'
        'No new license grant or relicensing of the custom Atmos code is made by this package.\n', encoding='utf-8')
    manifest = {'release': args.version, 'mode': 'complete' if include_atmos else 'visuals_only', 'files': {}}
    for path in sorted(folder.rglob('*')):
        if path.is_file():
            manifest['files'][path.relative_to(folder).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    (folder / 'release-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    archive = release / (name + '.zip')
    with zipfile.ZipFile(archive, 'x', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zipped:
        for path in sorted(folder.rglob('*')):
            if path.is_file(): zipped.write(path, path.relative_to(release))
    return archive

archives = [package(True), package(False)]
(release / 'SHA256SUMS.txt').write_text(''.join(
    hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n' for p in archives))
for path in archives:
    print(f'{path}: {path.stat().st_size:,} bytes')
