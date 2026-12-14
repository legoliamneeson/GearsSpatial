"""Single-player Gears spatial prototype controller. No game files are changed."""
import argparse
import datetime
import json
import pathlib
import sys
import time
import threading
import frida
from game_builds import BUILDS
from process_lifetime import GameExitGuard, GameExited, clean_exit, bounded_call

_game_guard = None


def game_closed():
    return _game_guard is not None and _game_guard.exited.is_set()


def main():
    global _game_guard
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dll', required=True)
    parser.add_argument('--pid', type=int, help='Use a specific verified Gears process')
    parser.add_argument('--seconds', type=int, default=60, help='0 runs until Ctrl+C')
    parser.add_argument('--mode', choices=['monitor', 'apply', 'stop', 'status'], default='monitor')
    parser.add_argument('--profile', choices=['immersive', 'directional', 'legacy', 'compare'], default='immersive')
    parser.add_argument('--watchdog-check', action='store_true', help='At the end, verify automatic recovery after loss of heartbeat')
    parser.add_argument('--log')
    args = parser.parse_args()
    if not 0 <= args.seconds <= 86400:
        raise SystemExit('Duration must be 0-86400 seconds')
    if args.watchdog_check and (not args.seconds or args.mode != 'apply'):
        raise SystemExit('The watchdog check requires a bounded apply test')
    dll = pathlib.Path(args.dll).resolve(strict=True)
    matches = [p for p in frida.get_local_device().enumerate_processes()
               if p.name.lower() in BUILDS and (args.pid is None or p.pid == args.pid)]
    if len(matches) > 1:
        raise SystemExit('More than one Gears process is running. Close the extra instance first.')
    process = matches[0] if matches else None
    if not process:
        raise SystemExit('Gears is not running. Load a single-player scene first.')
    _game_guard = GameExitGuard(process.pid)
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    logpath = pathlib.Path(args.log) if args.log else dll.parent / 'logs' / f'{stamp}.jsonl'
    logpath.parent.mkdir(parents=True, exist_ok=True)
    session = frida.attach(process.pid)
    detached = threading.Event()
    detach_reason = []
    def on_detached(reason, crash):
        detach_reason.append(reason)
        detached.set()
    session.on('detached', on_detached)
    script = None
    started = False
    with logpath.open('w', encoding='utf-8', buffering=1) as log:
        def record(row):
            row['time_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
            log.write(json.dumps(row) + '\n')

        try:
            code = r'''
            const mode = MODE;
            const expected = DLL_PATH.replace(/\\/g, '/').toLowerCase();
            const modules = Process.enumerateModules();
            if (modules.some(m => /easyanticheat|battleye/i.test(m.name)))
                throw new Error('Unsupported protected multiplayer process');
            const bridges = modules.filter(m => /^GearsSpatial.*\.dll$/i.test(m.name));
            if (bridges.some(m => m.path.replace(/\\/g, '/').toLowerCase() !== expected))
                throw new Error('An earlier prototype is still loaded. Exit and restart Gears before using this build.');
            let dll = bridges[0];
            if (!dll && (mode === 'stop' || mode === 'status'))
                throw new Error('This prototype is not loaded; original game audio is in use.');
            if (!dll) dll = Module.load(DLL_PATH);
            const start = new NativeFunction(dll.getExportByName('BridgeStart'), 'int', ['int']);
            const stop = new NativeFunction(dll.getExportByName('BridgeStop'), 'int', []);
            const heartbeat = new NativeFunction(dll.getExportByName('BridgeHeartbeat'), 'int', []);
            const profile = new NativeFunction(dll.getExportByName('BridgeSetProfile'), 'int', ['int']);
            const getStatus = new NativeFunction(dll.getExportByName('BridgeStatus'), 'pointer', []);
            const status = () => JSON.parse(getStatus().readUtf8String());
            const expectedVersion = '0.9-preview';
            const actualVersion = status().version;
            if (actualVersion !== expectedVersion)
                throw new Error('Audio bridge mismatch: expected ' + expectedVersion + ', loaded ' + actualVersion + '. Restart Gears after updating the mod.');
            rpc.exports = {
                start(apply, direction) {
                    const s = status();
                    if (s.enabled || s.spatial_active) throw new Error('A controller is already running. Close it first.');
                    profile(direction); return start(apply);
                },
                stop() { return stop(); }, status,
                heartbeat() { return heartbeat(); },
                profile(direction) { return profile(direction); }
            };
            '''.replace('DLL_PATH', json.dumps(str(dll))).replace('MODE', json.dumps(args.mode))
            script = session.create_script(code)
            script_errors = []
            def on_message(message, data):
                record({'agent_message': message})
                if message.get('type') == 'error':
                    script_errors.append(message.get('description', 'Controller initialization failed'))
            script.on('message', on_message)
            script.load()
            if script_errors:
                raise RuntimeError(script_errors[0])
            if args.mode in ('stop', 'status'):
                if args.mode == 'stop':
                    script.exports_sync.stop()
                status = script.exports_sync.status()
                record({'phase': args.mode, 'status': status})
                if args.mode == 'stop' and status['muted_originals']:
                    raise RuntimeError('Some original sound routing could not be restored; restart Gears.')
                print('Spatial audio is active.' if status['enabled'] else 'Original game audio routing is active.', flush=True)
                return
            profiles = {'legacy': 0, 'directional': 1, 'immersive': 2, 'compare': 1}
            profile_names = {0: 'legacy', 1: 'directional', 2: 'immersive'}
            initial_profile = profiles[args.profile]
            hr = script.exports_sync.start(int(args.mode == 'apply'), initial_profile)
            started = hr == 0
            record({'phase': 'start', 'hresult': f'0x{hr & 0xffffffff:08x}', 'mode': args.mode,
                    'pid': process.pid, 'status': script.exports_sync.status()})
            if hr:
                raise RuntimeError(f'Initialization failed: 0x{hr & 0xffffffff:08x}')
            print('Spatial audio is running. Press Ctrl+C to restore original audio.', flush=True)
            print('Using the ' + profile_names[initial_profile] + ' mix.', flush=True)
            beginning = time.monotonic()
            end = beginning + args.seconds if args.seconds else float('inf')
            current_profile = initial_profile
            while time.monotonic() < end:
                if game_closed():
                    record({'phase':'game_closed','detected_by':'windows_process_handle'})
                    print('Gears closed; the audio controller has stopped.',flush=True)
                    return
                if detached.wait(min(2, max(0, end - time.monotonic()))):
                    if detach_reason[-1] == 'process-terminated':
                        record({'phase': 'game_closed'})
                        print('Gears closed; the audio controller has stopped.', flush=True)
                        return
                    raise RuntimeError('Lost connection to Gears; automatic audio restoration will take over.')
                if game_closed():
                    record({'phase':'game_closed','detected_by':'windows_process_handle'})
                    print('Gears closed; the audio controller has stopped.',flush=True)
                    return
                script.exports_sync.heartbeat()
                if args.profile == 'compare':
                    desired = 1 + int((time.monotonic() - beginning) / 20) % 2
                    if desired != current_profile:
                        script.exports_sync.profile(desired)
                        current_profile = desired
                        record({'phase': 'profile_change', 'profile': profile_names[desired]})
                        print('Now using the ' + profile_names[desired] + ' mix.', flush=True)
                status = script.exports_sync.status()
                record({'phase': 'running', 'status': status})
                if (not status['spatial_active'] and not status['enabled'] and not status['muted_originals']
                        and not status['failures'] and status['stream_hresult'] == '0x00000000'):
                    record({'phase': 'external_stop', 'status': status})
                    print('Spatial audio was stopped; original game audio is active.', flush=True)
                    return
                if not status['spatial_active'] or status['failures']:
                    raise RuntimeError('Spatial output failed or stopped; restoring original routing')
            if args.watchdog_check:
                record({'phase': 'watchdog_check_begin'})
                print('Checking automatic return to original audio...', flush=True)
                # Status reads do not renew the lease. Recovery must be
                # performed by the native worker, even while gameplay pauses.
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    time.sleep(.5)
                    status = script.exports_sync.status()
                    if not status['enabled'] and not status['spatial_active']:
                        break
                record({'phase': 'watchdog_check_result', 'status': status})
                if status['enabled'] or status['spatial_active'] or status['muted_originals'] or not status['watchdog_stops']:
                    raise RuntimeError('Automatic restoration did not pass verification')
        except Exception:
            if game_closed() or (detached.wait(.2) and detach_reason[-1] == 'process-terminated'):
                record({'phase': 'game_closed'})
                print('Gears closed; the audio controller has stopped.', flush=True)
                return
            raise
        finally:
            try:
                if script and not detached.is_set() and not game_closed():
                    try:
                        if started:
                            bounded_call(script.exports_sync.stop)
                            status = bounded_call(script.exports_sync.status)
                            record({'phase': 'restored', 'status': status})
                            if status['muted_originals']:
                                print('Restoration could not be fully verified; restart Gears.', flush=True)
                            else:
                                print('Original audio routing restored.', flush=True)
                    except Exception:
                        if not game_closed() and not (detached.wait(.2) and detach_reason[-1] == 'process-terminated'):
                            raise
                        record({'phase': 'game_closed'})
                    finally:
                        if not detached.is_set() and not game_closed():
                            bounded_call(script.unload,2)
            finally:
                if not detached.is_set() and not game_closed():
                    bounded_call(session.detach,2)
                print(f'Diagnostic log: {logpath}', flush=True)


if __name__ == '__main__':
    code = 0
    try:
        main()
    except KeyboardInterrupt:
        print('Controller stopped.', flush=True)
    except Exception as exc:
        if _game_guard is not None and _game_guard.exited.wait(.25):
            print('Gears closed; the audio controller has stopped.',flush=True)
        elif isinstance(exc,GameExited):
            print('Gears has already closed.',flush=True)
        else:
            print(f'Error: {exc}', file=sys.stderr, flush=True)
            print('If the controller disconnected, automatic restoration takes up to 8 seconds.', file=sys.stderr)
            code = 1
    except SystemExit as exc:
        code = 0 if exc.code is None else exc.code if isinstance(exc.code,int) else 1
        if not isinstance(exc.code,(int,type(None))):print(exc.code,file=sys.stderr)
    finally:
        if _game_guard is not None:_game_guard.close()
    clean_exit(code)
