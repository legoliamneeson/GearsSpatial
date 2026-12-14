"""Per-user, reversible install of an extracted audio-only package."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import uuid
import time

ROOT = Path(__file__).resolve().parent
RELOADED = (ROOT / 'GearsSpatial.dll').is_file()
NAME = 'GearsSpatial' if RELOADED else 'Gears4Spatial'
BASE = Path(os.environ['LOCALAPPDATA'])
if not RELOADED:
    BASE /= 'Packages/Microsoft.SpartaUWP_8wekyb3d8bbwe/LocalState'
TARGET = BASE / (NAME + '-Audio')
MARKER = '.audio-install'


def move_install(source, dest):
    # Windows can keep a diagnostics helper's working directory open briefly.
    for attempt in range(41):
        try:
            source.rename(dest)
            return
        except PermissionError as error:
            if error.winerror not in (5, 32) or attempt == 40:
                raise
            time.sleep(.25)


def install(target):
    if target.exists() and (target.is_symlink() or target.is_junction() or
                            not (target / MARKER).is_file() or (target / MARKER).read_text() != NAME):
        raise ValueError('Destination is not a managed audio install. Leave it in place and use portable mode.')
    if ROOT == target or target in ROOT.parents:
        raise ValueError('Run setup from the extracted update folder.')
    manifest = json.loads((ROOT / 'audio-files.json').read_text())
    target.parent.mkdir(parents=True, exist_ok=True)
    stage = Path(tempfile.mkdtemp(prefix=NAME + '-stage-', dir=target.parent))
    backup = None
    try:
        for name, expected in manifest.items():
            source = (ROOT / name).resolve(strict=True)
            if not source.is_relative_to(ROOT) or not (stage / name).resolve().is_relative_to(stage):
                raise ValueError('Unexpected package path')
            dest = stage / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, dest)
            if hashlib.sha256(dest.read_bytes()).hexdigest() != expected:
                raise ValueError('Invalid file: ' + name)
        shutil.copyfile(ROOT / 'audio-files.json', stage / 'audio-files.json')
        (stage / MARKER).write_text(NAME)
        if target.exists():
            for name in ('SpatialAudio.ini', 'launcher-settings.json'):
                saved = target / name
                if saved.is_file() and not saved.is_symlink():
                    shutil.copyfile(saved, stage / name)
            backup = target.with_name(target.name + '-backup-' + str(time.time_ns()))
            move_install(target, backup)
        try:
            stage.rename(target)
        except OSError:
            if backup:
                backup.rename(target)
            raise
    finally:
        if stage.exists():
            shutil.rmtree(stage)
    return backup


def restore(target):
    if ROOT == target or target in ROOT.parents:
        raise ValueError('Run restore from the extracted setup folder, outside the installed copy.')
    marker = target / MARKER
    if target.is_symlink() or target.is_junction() or marker.read_text() != NAME:
        raise ValueError('No managed install here.')
    backups = [p for p in target.parent.glob(target.name + '-backup-*')
               if not p.is_symlink() and not p.is_junction() and (p / MARKER).is_file()
               and (p / MARKER).read_text() == NAME]
    current = target.with_name(target.name + '-retired-' + uuid.uuid4().hex)
    move_install(target, current)
    try:
        if backups:
            max(backups, key=lambda p: p.name).rename(target)
    except OSError:
        current.rename(target)
        raise
    return current


if __name__ == '__main__':
    print('Close the game before updating. No game files will be changed.')
    print('Install folder:', TARGET)
    choice = input('[I]nstall/update, [R]estore previous version, [C]heck only, Enter to cancel: ').strip().lower()
    if choice == 'i':
        previous = install(TARGET)
        if previous:
            print('Backup:', previous)
        print('Installed:', TARGET)
        os.startfile(TARGET)
    elif choice == 'r':
        print('Previous state restored. Current files saved in', restore(TARGET))
    elif choice == 'c':
        # Endpoint discovery can start a longer-lived helper. Do not let it
        # inherit an installation directory that setup needs to rename.
        os.chdir(Path(os.environ['WINDIR']) / 'System32')
        subprocess.run([os.sys.executable, '-B', str(ROOT / 'auto_launch.py'), '--check', '--no-dialog'], check=True)
        if RELOADED:
            subprocess.run([str(ROOT / 'SpatialCheck.exe'), '--objects'], check=True)
