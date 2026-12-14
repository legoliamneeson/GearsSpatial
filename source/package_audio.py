"""Build the audio-only ZIP from the project's Release binaries and private runtime."""
from hashlib import sha256
from pathlib import Path
import json
import sys
from zipfile import ZipFile, ZIP_DEFLATED
from tempfile import TemporaryDirectory
import shutil

source = Path(__file__).resolve().parent
root = source.parent
reloaded = (root / 'GearsSpatial.dll').exists()
name = 'GearsSpatial' if reloaded else 'Gears4Spatial'
exe = 'Gears Reloaded + Atmos.exe' if reloaded else 'Gears 4 + Atmos.exe'
runtime = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root/'runtime'
out = root / 'releases'
out.mkdir(exist_ok=True)
archive = out / (name + '-Audio-Preview.zip')
with TemporaryDirectory(dir=out) as tmp:
    stage = Path(tmp)/'Audio'
    stage.mkdir()
    for filename in [exe, name+'.dll', 'auto_launch.py', 'process_lifetime.py', 'SpatialAudio.ini', 'Audio-Guide.md']:
        shutil.copyfile(root/filename, stage/filename)
    if sha256((stage/(name+'.dll')).read_bytes()).hexdigest() not in (stage/'auto_launch.py').read_text():
        raise RuntimeError('Launcher digest does not match the native audio build')
    shutil.copyfile(source/'setup_audio.py',stage/'setup_audio.py')
    shutil.copyfile(source/'vendor/minhook/LICENSE.txt',stage/'MinHook-LICENSE.txt')
    shutil.copytree(runtime,stage/'runtime',ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
    if reloaded:
        import ctypes
        bridge = ctypes.CDLL(str(root/'GearsSpatial.dll'))
        bridge.BridgeStatus.restype = ctypes.c_char_p
        version = json.loads(bridge.BridgeStatus())['version']
        if f"const expectedVersion = '{version}';" not in (root/'run_spatial.py').read_text():
            raise RuntimeError(f'Controller does not match bridge version {version}')
        for filename in ['SpatialCheck.exe','game_builds.json','launcher_settings.py','game_builds.py',
                         'cpu_affinity.py','run_spatial.py','reshade_loader.py']:
            shutil.copyfile(root/filename, stage/filename)
        if sys.version_info[:3] != (3,13,17):
            raise RuntimeError('Use the matching Python 3.13.17 x64 installation for Tcl/Tk')
        py = Path(sys.base_prefix)
        for file in ['_tkinter.pyd','tcl86t.dll','tk86t.dll','zlib1.dll']:
            shutil.copyfile(py/'DLLs'/file,stage/'runtime'/file)
        for path in ['Lib/tkinter','tcl/tcl8.6','tcl/tk8.6','tcl/tcl8']:
            shutil.copytree(py/path,stage/'runtime'/path,ignore=shutil.ignore_patterns('__pycache__','demos','test'))
        (stage/'runtime/python313._pth').write_text('python313.zip\n.\n..\nLib\n',encoding='ascii')
        (stage/'Configure Game.cmd').write_text('@echo off\n"%~dp0runtime\\python.exe" -B "%~dp0auto_launch.py" --configure\n')
    (stage/'Setup.cmd').write_text('@echo off\n"%~dp0runtime\\python.exe" -B "%~dp0setup_audio.py"\npause\n')
    files = {}
    for path in sorted(stage.rglob('*')):
        if path.is_file():
            if path.name.lower() in ('dxgi.dll','inject64.exe') or path.match('*.addon64') or (path.suffix.lower()=='.dll' and 'reshade' in path.name.lower()):
                raise ValueError(path.name)
            files[path.relative_to(stage).as_posix()] = sha256(path.read_bytes()).hexdigest()
    (stage/'audio-files.json').write_text(json.dumps(files,indent=2))
    with ZipFile(archive,'w',ZIP_DEFLATED) as z:
        for path in sorted(stage.rglob('*')):
            if path.is_file():
                z.write(path,path.relative_to(stage).as_posix())
    with ZipFile(archive) as z:
        for filename,digest in files.items():
            if sha256(z.read(filename)).hexdigest()!=digest:
                raise ValueError(filename)
    print(archive,len(files),'files verified')
