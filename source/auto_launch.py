"""Launch a verified Reloaded build and control Atmos for its lifetime."""
import argparse
from contextlib import nullcontext
import cpu_affinity
import ctypes as C
from ctypes import wintypes as W
import datetime
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
from game_builds import BUILDS, launch_environment
from launcher_settings import choose_game_location, load_settings, save_settings, validate_game_exe
from process_lifetime import GameExitGuard, GameExited, clean_exit, bounded_call

_game_guard = None
_cpu_affinity_status = {'state': 'disabled'}


def bind_game(pid):
    global _game_guard, _cpu_affinity_status
    if _game_guard is None:
        _game_guard = GameExitGuard(pid)
        if _cpu_affinity_status['state'] == 'pending':
            try:
                _cpu_affinity_status = cpu_affinity.disable_smt_for_process(pid)
            except (OSError, RuntimeError) as exc:
                _cpu_affinity_status = {'state': 'failed', 'error': str(exc)}
    elif _game_guard.pid!=pid:raise RuntimeError('Gears restarted during setup. Open the shortcut again.')

ROOT = Path(__file__).resolve().parent
EXES = tuple(BUILDS)
DLL_SHA256 = '5a63499c5a715eeeb066d7023a5cde41bd2b0e0f6e66cbc6a10e08d9fa70b433'
K = C.WinDLL('kernel32', use_last_error=True)
K.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
K.OpenProcess.restype = W.HANDLE
K.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
K.ReadProcessMemory.restype = W.BOOL
K.CloseHandle.argtypes = [W.HANDLE]
K.CreateToolhelp32Snapshot.argtypes = [W.DWORD, W.DWORD]
K.CreateToolhelp32Snapshot.restype = W.HANDLE
K.CreateMutexW.argtypes = [C.c_void_p, W.BOOL, W.LPCWSTR]
K.CreateMutexW.restype = W.HANDLE


class Module(C.Structure):
    _fields_ = [('dwSize', W.DWORD), ('th32ModuleID', W.DWORD),
                ('th32ProcessID', W.DWORD), ('GlblcntUsage', W.DWORD),
                ('ProccntUsage', W.DWORD), ('modBaseAddr', C.c_void_p),
                ('modBaseSize', W.DWORD), ('hModule', W.HMODULE),
                ('szModule', W.WCHAR * 256), ('szExePath', W.WCHAR * 260)]


K.Module32FirstW.argtypes = [W.HANDLE, C.POINTER(Module)]
K.Module32NextW.argtypes = [W.HANDLE, C.POINTER(Module)]


def installed_game_exe():
    """Find the native EXE in the registered installation without starting its helper."""
    query = ("$ErrorActionPreference='Stop'; "
             "[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false); "
             "$gearsPackage=Get-AppxPackage -Name 'Microsoft.Pender' | Select-Object -First 1; "
             "if (-not $gearsPackage) { throw 'Gears is not registered for this Windows user.' }; "
             "$gearsPackage.InstallLocation | ConvertTo-Json -Compress")
    powershell = Path(os.environ['WINDIR']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    result = subprocess.run([str(powershell), '-NoProfile', '-NonInteractive', '-Command', query],
                            capture_output=True, encoding='utf-8', timeout=20,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode or not result.stdout.strip():
        raise RuntimeError('The installed game location could not be found. Open Choose Game Location.cmd and select GOWDE-WinGDK.exe.')
    return validate_game_exe(Path(json.loads(result.stdout)) / 'Binaries_x64/GOWDE-WinGDK.exe')


def launch_selected_game(executable):
    executable = validate_game_exe(executable)
    try:
        return subprocess.Popen([str(executable)], cwd=executable.parent, env=launch_environment(executable))
    except OSError as exc:
        raise RuntimeError(f'Windows could not start the selected game executable: {executable}. {exc}') from exc


def modules(pid):
    snapshot = K.CreateToolhelp32Snapshot(0x18, pid)
    if snapshot == C.c_void_p(-1).value:
        raise C.WinError(C.get_last_error())
    result = []
    try:
        row = Module()
        row.dwSize = C.sizeof(row)
        more = K.Module32FirstW(snapshot, C.byref(row))
        while more:
            result.append((row.szModule, int(row.modBaseAddr or 0), row.szExePath))
            more = K.Module32NextW(snapshot, C.byref(row))
    finally:
        K.CloseHandle(snapshot)
    return result


def game_ready(pid, selected_exe=None):
    """Read only: do not load the native bridge until build/audio checks pass."""
    loaded = modules(pid)
    if any('easyanticheat' in n.lower() or 'battleye' in n.lower() for n, _, _ in loaded):
        raise RuntimeError('This protected game session is unsupported. Use the original game shortcut.')
    game = next((m for m in loaded if m[0].lower() in EXES), None)
    if not game:
        return False
    if selected_exe is not None and Path(game[2]).resolve() != selected_exe:
        raise RuntimeError('The running game is from a different location. Close it and choose its actual executable in Choose Game Location.cmd.')
    build = BUILDS[game[0].lower()]
    base = game[1]
    process = K.OpenProcess(0x10, False, pid)
    if not process:
        raise C.WinError(C.get_last_error())
    try:
        def read(offset, size):
            data = C.create_string_buffer(size)
            got = C.c_size_t()
            if not K.ReadProcessMemory(process, base + offset, data, size, C.byref(got)) or got.value != size:
                raise C.WinError(C.get_last_error())
            return data.raw
        header = read(0, 4096)
        nt = struct.unpack_from('<I', header, 0x3c)[0]
        if nt > len(header) - 256:
            raise RuntimeError('Unrecognized game executable header.')
        if (header[:2] != b'MZ' or header[nt:nt+4] != b'PE\0\0'
                or struct.unpack_from('<I', header, nt + 8)[0] != build['timestamp']
                or struct.unpack_from('<I', header, nt + 24 + 56)[0] != build['image_size']):
            raise RuntimeError('This game build is unsupported. Launch Gears normally until the mod is updated.')
        for name, _, path in loaded:
            if name.lower().startswith('gearsspatial') and name.lower().endswith('.dll'):
                if Path(path).resolve() != (ROOT / 'GearsSpatial.dll').resolve():
                    raise RuntimeError('A prototype from another folder is still loaded. Exit Gears and use the new shortcut.')
        channels = struct.unpack('<I', read(build['channels'], 4))[0]
        mask = struct.unpack('<I', read(build['mask'], 4))[0]
        rate = struct.unpack('<I', read(build['rate'], 4))[0]
        engine = struct.unpack('<Q', read(build['engine'], 8))[0]
        master = struct.unpack('<Q', read(build['master'], 8))[0]
        if not (channels == 8 and mask == 0x63f and rate == 48000 and engine and master):
            return False
        # During cold startup the mapped game's code is still being prepared.
        # Do not mistake those temporary bytes for an unsupported audio build.
        # Once the audio engine exists, retain all mandatory code checks.
        for field, signature_text in build['signatures'].items():
            signature = bytes.fromhex(signature_text)
            if read(build[field], len(signature)) != signature:
                raise RuntimeError('The game audio code does not match the tested build.')
        return True
    finally:
        K.CloseHandle(process)


def save_state(state, **details):
    logs = ROOT / 'logs'
    logs.mkdir(exist_ok=True)
    row = {'state': state, 'launcher_pid': os.getpid(),
           'time_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
           'cpu_affinity': _cpu_affinity_status, **details}
    (logs / 'launcher-state.json').write_text(json.dumps(row, indent=2) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--visuals-only', action='store_true', help='Load ReShade/RenoDX without starting or requiring the Atmos bridge')
    parser.add_argument('--check', action='store_true', help='Read readiness only; do not launch or alter audio')
    parser.add_argument('--seconds', type=int, default=0, help='0 runs until the game closes; a duration is useful for testing')
    parser.add_argument('--configure', action='store_true', help='Choose and save the game executable without launching it')
    parser.add_argument('--game-exe', help='Use this installed game executable and remember its location')
    graphics = parser.add_mutually_exclusive_group()
    graphics.add_argument('--no-reshade',action='store_true',help='Skip ReShade for this launch')
    graphics.add_argument('--with-reshade',action='store_true',help='Load ReShade for this launch regardless of the saved preference')
    parser.add_argument('--set-reshade',choices=['on','off'],help='Save the ReShade preference without launching')
    parser.add_argument('--set-mix',choices=['immersive','directional'],help='Save the audio mix without launching')
    parser.add_argument('--mix',choices=['immersive','directional'],help='Use this audio mix for this launch only')
    parser.add_argument('--no-dialog',action='store_true',help='Report errors in logs only')
    args = parser.parse_args()
    if not 0 <= args.seconds <= 86400:
        raise RuntimeError('Duration must be between 0 and 86400 seconds.')
    if args.configure:
        choose_game_location(visuals_only=args.visuals_only)
        return
    settings = save_settings(args.game_exe) if args.game_exe else load_settings()
    if args.set_reshade:
        save_settings((settings or {}).get('game_exe'),reshade_enabled=args.set_reshade=='on')
        return
    if args.set_mix:
        save_settings((settings or {}).get('game_exe'),mix_profile=args.set_mix)
        return
    if settings is None and not args.check:
        settings = choose_game_location(visuals_only=args.visuals_only)
        if settings is None:
            return
    selected_exe = validate_game_exe(settings['game_exe']) if settings and settings['game_exe'] is not None else None
    import frida
    if not args.visuals_only and hashlib.sha256((ROOT / 'GearsSpatial.dll').read_bytes()).hexdigest() != DLL_SHA256:
        raise RuntimeError('The native bridge is not the tested version. Extract the complete package again.')
    device = frida.get_local_device()
    def find_game():
        matches = [p for p in device.enumerate_processes() if p.name.lower() in EXES]
        if len(matches) > 1:
            raise RuntimeError('More than one Gears process is running. Close the extra instance first.')
        return matches[0] if matches else None
    if args.check:
        if settings is None:
            from launcher_settings import steam_game
            selected_exe = steam_game()
        game = find_game()
        print(json.dumps({'game_pid': game.pid if game else None,
                          'audio_ready': game_ready(game.pid, selected_exe) if game and not args.visuals_only else None,
                          'mode': 'visuals_only' if args.visuals_only else 'atmos',
                          'game_exe': str(selected_exe) if selected_exe else None,
                          'launch_method': 'selected_executable'}), flush=True)
        return
    mutex = K.CreateMutexW(None, False, r'Local\GearsSpatialDirectionalLauncher')
    if not mutex:
        raise C.WinError(C.get_last_error())
    if C.get_last_error() == 183:
        K.CloseHandle(mutex)
        return
    global _cpu_affinity_status
    affinity_enabled = (settings or {}).get('cpu_affinity', False)
    _cpu_affinity_status = {'state': 'pending' if affinity_enabled else 'disabled'}
    early=None
    existing_reshade=None
    mix=args.mix or (settings or {}).get('mix_profile','immersive')
    try:
        game = find_game()
        if game:bind_game(game.pid)
        launched = None
        if args.visuals_only and args.no_reshade:
            raise RuntimeError('Visuals-only mode requires ReShade. Remove --no-reshade.')
        use_reshade=args.visuals_only or args.with_reshade or ((settings or {}).get('reshade_enabled',True) and not args.no_reshade)
        if args.visuals_only and game:
            raise RuntimeError('Close Reloaded, then use the ReShade + RenoDX launcher for a fresh game session.')
        if not game:
            if selected_exe is None:
                selected_exe = installed_game_exe()
            save_state('launching_game', game_exe=str(selected_exe) if selected_exe else None)
            if use_reshade:
                from reshade_loader import EarlyGame
                early=EarlyGame(device,selected_exe,ROOT,on_spawn=bind_game)
                launched=early
            else:
                with cpu_affinity.inherit_smt_off() if affinity_enabled else nullcontext():
                    launched = launch_selected_game(selected_exe)
                bind_game(launched.pid)
            save_state('game_started', game_pid=launched.pid, game_exe=str(selected_exe), method='early_reshade' if early else 'selected_executable',reshade=early.reshade if early else None,reshade_warning=early.warning if early else None)
        elif use_reshade:
            for name,base,path in modules(game.pid):
                if name.lower() in ('reshade64.dll','dxgi.dll') and Path(path).resolve().parent==ROOT:
                    existing_reshade={'loaded':True,'already_loaded':True,'path':path}
                    break
            if not existing_reshade:
                save_state('reshade_next_launch',game_pid=game.pid,message='The game was already running; ReShade will load on its next launch.')
        if args.visuals_only:
            if not early or not early.reshade.get('loaded'):
                raise RuntimeError('ReShade could not be loaded: ' + str(early.warning if early else 'No graphics session'))
            save_state('visuals_running', game_pid=early.pid, mode='visuals_only',
                       audio_controller_started=False, reshade=early.reshade)
            print('ReShade + RenoDX loaded. Native game audio is unchanged.', flush=True)
            _game_guard.exited.wait(args.seconds or None)
            save_state('stopped', game_pid=early.pid, mode='visuals_only',
                       audio_controller_started=False, reshade=early.reshade,
                       exit_reason='game_closed' if _game_guard.exited.is_set() else 'test_duration_finished')
            return
        deadline = time.monotonic() + 300
        observed_pid = game.pid if game else None
        ready_since = None
        save_state('waiting_for_audio', game_pid=observed_pid,reshade=early.reshade if early else existing_reshade,reshade_warning=early.warning if early else None)
        while time.monotonic() < deadline:
            if _game_guard is not None and _game_guard.exited.is_set():
                save_state('game_closed_before_audio_ready')
                return
            game = find_game()
            if not game:
                if launched is not None and launched.poll() is not None:
                    save_state('game_closed_before_audio_ready',game_exit_code=launched.returncode)
                    return
                if observed_pid:
                    save_state('game_closed_before_audio_ready')
                    return
                time.sleep(1)
                continue
            if observed_pid is not None and game.pid != observed_pid:
                raise RuntimeError('Gears restarted during setup. Open the shortcut again.')
            observed_pid = game.pid
            try:
                ready = game_ready(game.pid, selected_exe)
            except OSError:
                ready = False  # Executable/modules may still be loading.
            if ready:
                if ready_since is None:
                    ready_since = time.monotonic()
                if time.monotonic() - ready_since >= 2:
                    break
            else:
                ready_since = None
            time.sleep(1)
        else:
            raise RuntimeError('Gears audio was not ready after five minutes. The game can keep running normally.')
        save_state('starting_audio', game_pid=game.pid)
        python = Path(sys.executable).with_name('python.exe')
        stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
        log = ROOT / 'logs' / f'auto-{stamp}.jsonl'
        console = ROOT / 'logs' / f'auto-{stamp}.txt'
        with console.open('w', encoding='utf-8', buffering=1) as stream:
            child = subprocess.Popen([str(python), '-u', str(ROOT / 'run_spatial.py'),
                                      '--dll', str(ROOT / 'GearsSpatial.dll'), '--pid', str(game.pid),
                                      '--mode', 'apply', '--profile', mix, '--seconds', str(args.seconds),
                                      '--log', str(log)], stdout=stream, stderr=subprocess.STDOUT,
                                     cwd=ROOT, creationflags=subprocess.CREATE_NO_WINDOW)
            _game_guard.bind_child(child)
            save_state('controller_running', game_pid=game.pid, controller_pid=child.pid, mix_profile=mix, log=str(log),reshade=early.reshade if early else existing_reshade,reshade_warning=early.warning if early else None)
            result = _game_guard.wait_child(child)
        if result and not _game_guard.exited.wait(.25):
            raise RuntimeError('The audio mod could not start or lost its connection. Original audio is restored automatically. '
                               'If another controller is running, close it first. Details: ' + str(console))
        save_state('stopped', game_pid=game.pid, log=str(log),exit_reason='game_closed' if _game_guard.exited.is_set() else 'controller_stopped',forced_controller_exit=_game_guard.forced_child,reshade=early.reshade if early else existing_reshade,reshade_warning=early.warning if early else None)
    finally:
        if early and not (_game_guard is not None and _game_guard.exited.is_set()):
            try:bounded_call(early.close,2)
            except TimeoutError:pass
        K.CloseHandle(mutex)


if __name__ == '__main__':
    code = 0
    try:
        main()
    except Exception as exc:
        message = str(exc)
        closed=isinstance(exc,GameExited) or (_game_guard is not None and _game_guard.exited.wait(.25))
        try:
            save_state('game_closed' if closed else 'error', message=message)
        except OSError:
            pass
        if sys.stdout:
            print(message, file=sys.stderr)
        if not closed and '--check' not in sys.argv and '--no-dialog' not in sys.argv:
            C.windll.user32.MessageBoxW(None, message, 'Gears + Atmos', 0x10)
        code = 0 if closed else 1
    except SystemExit as exc:
        code = 0 if exc.code is None else exc.code if isinstance(exc.code,int) else 1
        if not isinstance(exc.code,(int,type(None))):print(exc.code,file=sys.stderr)
    finally:
        if _game_guard is not None:_game_guard.close()
    clean_exit(code)
