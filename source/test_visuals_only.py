"""Visuals-only launch must work without any Atmos DLL, controller or audio reads."""
import ctypes
from pathlib import Path
from types import SimpleNamespace
import sys
import tempfile
from unittest.mock import Mock, patch

import auto_launch as launch
import frida
import reshade_loader

exe = Path(r'C:\Test Games\Reloaded\Binaries_x64\GOWDE-Steam.exe')
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    assert not (root / 'GearsSpatial.dll').exists()
    exited = SimpleNamespace(wait=lambda *args: True, is_set=lambda: True)
    guard = SimpleNamespace(pid=123, exited=exited)
    early = SimpleNamespace(pid=123, reshade={'loaded': True, 'version': '6.8.0'},
                            warning=None, close=Mock())
    def create_early(device, game, base, on_spawn):
        assert game == exe and base == root
        on_spawn(123)
        return early
    saved = {'game_exe': str(exe), 'reshade_enabled': False, 'mix_profile': 'immersive', 'cpu_affinity': True}
    state = Mock()
    forbidden = AssertionError('Visuals-only mode touched the Atmos path')
    with patch.object(launch, 'ROOT', root), patch.object(launch, '_game_guard', None), \
         patch.object(launch.cpu_affinity, 'disable_smt_for_process', return_value={'state':'applied'}) as apply_mask, \
         patch.object(launch, 'load_settings', return_value=saved), \
         patch.object(launch, 'validate_game_exe', return_value=exe), \
         patch.object(launch, 'GameExitGuard', return_value=guard), \
         patch.object(launch, 'K', SimpleNamespace(CreateMutexW=lambda *args: 1,
                                                  CloseHandle=lambda *args: None)), \
         patch.object(ctypes, 'get_last_error', return_value=0), \
         patch.object(frida, 'get_local_device', return_value=SimpleNamespace(enumerate_processes=lambda: [])), \
         patch.object(reshade_loader, 'EarlyGame', side_effect=create_early), \
         patch.object(launch.hashlib, 'sha256', side_effect=forbidden), \
         patch.object(launch, 'game_ready', side_effect=forbidden), \
         patch.object(launch.subprocess, 'Popen', side_effect=forbidden), \
         patch.object(launch, 'save_state', state), \
         patch.object(sys, 'argv', ['auto_launch.py', '--visuals-only', '--no-dialog']):
        launch.main()
    apply_mask.assert_called_once_with(123)
    assert launch._cpu_affinity_status['state'] == 'applied'
    visual_states = [c.kwargs for c in state.call_args_list if c.args[0] == 'visuals_running']
    assert len(visual_states) == 1
    assert visual_states[0]['audio_controller_started'] is False
    assert visual_states[0]['reshade']['loaded'] is True

print('PASS: visuals-only launch needs no Atmos DLL, skips audio readiness/hash/controller, and forces ReShade on')
