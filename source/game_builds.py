"""Verified build identities and process-local launch settings."""
import json
import os
from pathlib import Path

BUILDS = {b['module'].lower(): b for b in json.loads(
    Path(__file__).with_name('game_builds.json').read_text(encoding='utf-8'))}


def launch_environment(executable, root=None):
    env = os.environ.copy()
    if Path(executable).name.lower() == 'gowde-steam.exe':
        env.update(EOS_USE_ANTICHEATCLIENTNULL='1', SteamAppId='2523720', SteamGameId='2523720')
    if root is not None:
        env['RESHADE_BASE_PATH_OVERRIDE'] = str(Path(root).resolve())
    return env
