"""Real Windows processes, fake audio transport: never launch or alter Gears."""
import argparse
import atexit
import ctypes
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
from unittest.mock import patch

BASE=Path(__file__).resolve().parent
parser=argparse.ArgumentParser()
parser.add_argument('--worker')
parser.add_argument('--game',type=int)
parser.add_argument('--folder',type=Path)
args=parser.parse_args()


def worker(case,pid,folder):
    import frida
    from process_lifetime import GameExitGuard
    marker=folder/'ready.json'
    def ready(**value):marker.write_text(json.dumps(value))
    def guard(p):return GameExitGuard(p,expected_name=Path(sys.executable).name)
    device=SimpleNamespace(enumerate_processes=lambda:[SimpleNamespace(name='GOWDE-WinGDK.exe',pid=pid)])
    import run_spatial as controller
    class Script:
        def __init__(self):self.exports_sync=self;self.external=False
        def on(self,*args):pass
        def load(self):pass
        def unload(self):pass
        def start(self,*args):return 0
        def status(self):
            return {'enabled':not self.external,'spatial_active':not self.external,'muted_originals':int(not self.external),
                    'failures':0,'stream_hresult':'0x00000000'}
        def heartbeat(self):
            if case=='blocked_heartbeat':
                ready();time.sleep(60)
            elif case=='blocked_cleanup':self.external=True
            else:ready()
        def stop(self):
            if case=='blocked_cleanup':ready();time.sleep(60)
            self.external=True
        def profile(self,*args):return 0
    class Session:
        def on(self,*args):pass  # Intentionally never emit Frida detached.
        def create_script(self,*args):return Script()
        def detach(self):pass
    def attach(p):
        if case=='blocked_attach':ready();time.sleep(60)
        return Session()
    controller.GameExitGuard=guard
    sys.argv=['run_spatial.py','--dll',str(folder/'GearsSpatial.dll'),'--mode','apply',
              '--seconds','0','--log',str(folder/'controller.jsonl')]
    with patch.object(frida,'get_local_device',return_value=device),patch.object(frida,'attach',side_effect=attach):
        # Execute the real CLI entry point, including its final exit path.
        code=compile((BASE/'run_spatial.py').read_text(),str(BASE/'run_spatial.py'),'exec')
        namespace={'__name__':'__main__','__file__':str(BASE/'run_spatial.py')}
        # The entry point imports GameExitGuard from this shared module.
        with patch('process_lifetime.GameExitGuard',side_effect=guard):exec(code,namespace)


if args.worker:
    # runpy reimports the launcher as __main__; patch the shared factory for it.
    if args.worker=='launcher_stuck_child':
        import process_lifetime
        actual_guard=process_lifetime.GameExitGuard
        process_lifetime.GameExitGuard=lambda p:actual_guard(p,expected_name=Path(sys.executable).name)
        # The launcher globals below are injected using its source plus a
        # short pre-main fixture. No game path or installed files are changed.
        import frida
        folder=args.folder
        pid=args.game
        namespace={'__name__':'cleanup_fixture','__file__':str(BASE/'auto_launch.py')}
        source=(BASE/'auto_launch.py').read_text()
        prefix,entry=source.rsplit("if __name__ == '__main__':",1)
        exec(compile(prefix,str(BASE/'auto_launch.py'),'exec'),namespace)
        namespace['ROOT']=folder
        namespace['load_settings']=lambda:{'game_exe':str(folder/'GOWDE-WinGDK.exe'),'reshade_enabled':False,'mix_profile':'immersive'}
        namespace['validate_game_exe']=lambda value:Path(value)
        namespace['game_ready']=lambda *value:True
        original_popen=subprocess.Popen
        def start_child(argv,**kwargs):
            child=original_popen([sys.executable,'-u','-c','import time; time.sleep(60)'],**kwargs)
            (folder/'ready.json').write_text(json.dumps({'controller_pid':child.pid}))
            return child
        atexit.register(lambda:time.sleep(60))
        sys.argv=['auto_launch.py','--no-dialog']
        device=SimpleNamespace(enumerate_processes=lambda:[SimpleNamespace(name='GOWDE-WinGDK.exe',pid=pid)])
        with patch.object(frida,'get_local_device',return_value=device),patch.object(subprocess,'Popen',side_effect=start_child):
            exec(compile("if True:"+entry,str(BASE/'auto_launch.py'),'exec'),namespace)
    else:worker(args.worker,args.game,args.folder)
    raise SystemExit(1)


def is_alive(pid):
    from process_lifetime import K
    handle=K.OpenProcess(0x100000,False,pid)
    if not handle:return False
    try:return K.WaitForSingleObject(handle,0)==258
    finally:K.CloseHandle(handle)


results=[]
with tempfile.TemporaryDirectory(dir=BASE) as temp:
    temp=Path(temp)
    unrelated=subprocess.Popen([sys.executable,'-c','import sys; sys.stdin.buffer.read(1)'],stdin=subprocess.PIPE,creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        for case in ['normal_without_notification','blocked_attach','blocked_heartbeat','blocked_cleanup','launcher_stuck_child']:
            folder=temp/case;folder.mkdir()
            import shutil
            binary=BASE/'build/Release/GearsSpatial.dll'
            if not binary.exists():binary=BASE.parent/'GearsSpatial.dll'
            shutil.copy2(binary,folder/'GearsSpatial.dll')
            game=subprocess.Popen([sys.executable,'-c','import sys; sys.stdin.buffer.read(1)'],stdin=subprocess.PIPE,creationflags=subprocess.CREATE_NO_WINDOW)
            helper=subprocess.Popen([sys.executable,str(__file__),'--worker',case,'--game',str(game.pid),'--folder',str(folder)],
                                    stdout=subprocess.PIPE,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                deadline=time.monotonic()+10
                marker=folder/'ready.json'
                while not marker.exists() and helper.poll() is None and time.monotonic()<deadline:time.sleep(.05)
                assert marker.exists(),(case,helper.communicate(timeout=1)[0].decode(errors='replace'))
                time.sleep(.1)
                assert helper.poll() is None and game.poll() is None,'Helper must not exit while the game is alive'
                info=json.loads(marker.read_text())
                beginning=time.monotonic()
                game.communicate(b'x',timeout=2)
                output=helper.communicate(timeout=9)[0].decode(errors='replace')
                elapsed=time.monotonic()-beginning
                assert helper.returncode==0,(case,helper.returncode,output)
                assert elapsed<8.5,(case,elapsed)
                assert unrelated.poll() is None,'An unrelated Python process was affected'
                if 'controller_pid' in info:assert not is_alive(info['controller_pid']),'Owned controller was left running'
                if case=='normal_without_notification':
                    rows=[json.loads(line) for line in (folder/'controller.jsonl').read_text().splitlines()]
                    assert any(r.get('detected_by')=='windows_process_handle' for r in rows),rows
                results.append({'case':case,'result':'passed','exit_after_game_seconds':round(elapsed,3)})
            finally:
                for process in [helper,game]:
                    if process.poll() is None:process.terminate();process.wait(timeout=2)
    finally:
        unrelated.communicate(b'x',timeout=2)
from process_lifetime import bounded_call,GameExitGuard
try:bounded_call(lambda:time.sleep(.2),.02)
except TimeoutError:pass
else:raise AssertionError('Cleanup deadline was not enforced')
try:GameExitGuard(__import__('os').getpid())
except RuntimeError:pass
else:raise AssertionError('Unexpected process identity accepted')
(BASE/'cleanup-results.json').write_text(json.dumps(results,indent=2)+'\n')
print(json.dumps({'result':'passed','cases':results,'unrelated_process_preserved':True,
                  'process_identity_check':'passed','bounded_cleanup_call':'passed'}))
