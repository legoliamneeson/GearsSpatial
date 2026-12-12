"""Build-gate and launch-environment regressions, without launching a game."""
import os
from pathlib import Path
import struct
import tempfile
from unittest.mock import patch

from game_builds import BUILDS, launch_environment
from launcher_settings import validate_game_exe

with tempfile.TemporaryDirectory() as folder:
    for build in BUILDS.values():
        path = Path(folder) / build['module']
        image = bytearray(512)
        image[:2] = b'MZ'
        struct.pack_into('<I', image, 60, 128)
        image[128:132] = b'PE\0\0'
        struct.pack_into('<H', image, 132, 0x8664)
        struct.pack_into('<I', image, 136, build['timestamp'])
        struct.pack_into('<I', image, 128 + 24 + 56, build['image_size'])
        path.write_bytes(image)
        assert validate_game_exe(path) == path.resolve()
        struct.pack_into('<I', image, 136, build['timestamp'] + 1)
        path.write_bytes(image)
        try:
            validate_game_exe(path)
        except ValueError:
            pass
        else:
            raise AssertionError('Unverified game update was accepted')

with patch.dict(os.environ, {'PATH': 'original-path'}, clear=True):
    steam = launch_environment('GOWDE-Steam.exe', '.')
    assert steam['EOS_USE_ANTICHEATCLIENTNULL'] == '1'
    assert steam['SteamAppId'] == steam['SteamGameId'] == '2523720'
    assert steam['RESHADE_BASE_PATH_OVERRIDE'] == str(Path('.').resolve())
    assert steam['PATH'] == 'original-path'
    assert 'EOS_USE_ANTICHEATCLIENTNULL' not in os.environ
    xbox = launch_environment('GOWDE-WinGDK.exe')
    assert 'EOS_USE_ANTICHEATCLIENTNULL' not in xbox and 'SteamAppId' not in xbox

print('PASS: Xbox/Steam identities, rejection of unknown updates, process-local Steam/EAC/ReShade settings')
