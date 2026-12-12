"""No UI or game launch: saved mix migration and actual launcher forwarding."""
import ctypes
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json
import shutil
import sys
import tempfile
import threading
import auto_launch as launch
import launcher_settings as settings

base=Path(__file__).resolve().parent
exe=Path(r'C:\Games with spaces\Gears\Binaries_x64\GOWDE-WinGDK.exe')
with tempfile.TemporaryDirectory(dir=base) as temp:
    root=Path(temp)
    path=root/'settings.json'
    path.write_text(json.dumps({'version':1,'game_exe':str(exe),'reshade_enabled':False}))
    assert settings.load_settings(path)['cpu_affinity'] is False
    assert settings.load_settings(path)['mix_profile']=='immersive'
    with patch.object(settings,'validate_game_exe',return_value=exe):
        saved=settings.save_settings(exe,path,mix_profile='directional',cpu_affinity=True)
        assert saved['mix_profile']=='directional' and saved['reshade_enabled'] is False
        saved=settings.save_settings(exe,path,reshade_enabled=True)
        assert saved['mix_profile']=='directional' and saved['reshade_enabled'] is True
        saved=settings.save_settings(exe,path,mix_profile='immersive')
        assert saved['reshade_enabled'] is True and saved['game_exe']==str(exe)
        assert settings.load_settings(path)['cpu_affinity'] is True
        settings.save_settings(exe, path, cpu_affinity=False)
        assert settings.load_settings(path)['cpu_affinity'] is False
        try:settings.save_settings(exe,path,mix_profile='unknown')
        except ValueError:pass
        else:raise AssertionError('Unknown mix accepted')
    shutil.copy2(base/'build/Release/GearsSpatial.dll',root/'GearsSpatial.dll')
    for saved_mix,override,expected in [(None,None,'immersive'),('directional',None,'directional'),('directional','immersive','immersive')]:
        saved={'game_exe':str(exe),'reshade_enabled':False}
        if saved_mix:saved['mix_profile']=saved_mix
        calls=[]
        class Clock:
            tick=0
            def monotonic(self):self.tick+=1;return self.tick
            def sleep(self,*args):pass
        class Kernel:
            def CreateMutexW(self,*args):return 1234
            def CloseHandle(self,*args):pass
        def popen(argv,**kwargs):
            calls.append(argv)
            return SimpleNamespace(pid=456,wait=lambda:0)
        device=SimpleNamespace(enumerate_processes=lambda:[SimpleNamespace(name='GOWDE-WinGDK.exe',pid=123)])
        fake_guard=SimpleNamespace(pid=123,exited=threading.Event(),forced_child=False,
                                   bind_child=lambda child:None,wait_child=lambda child:child.wait())
        args=['auto_launch.py','--no-dialog','--seconds','1']
        if override:args+=['--mix',override]
        with patch.object(launch,'ROOT',root),patch.object(launch,'K',Kernel()), \
             patch.object(launch,'_game_guard',None),patch.object(launch,'GameExitGuard',return_value=fake_guard), \
             patch.object(launch.C,'get_last_error',return_value=0),patch.object(launch,'time',Clock()), \
             patch.object(launch,'load_settings',return_value=saved), \
             patch.object(launch,'validate_game_exe',return_value=exe), \
             patch.object(launch,'game_ready',return_value=True), \
             patch.object(launch.subprocess,'Popen',side_effect=popen), \
             patch('frida.get_local_device',return_value=device),patch.object(sys,'argv',args):
            launch.main()
        assert len(calls)==1 and calls[0][calls[0].index('--profile')+1]==expected
print('PASS: legacy settings migrate, audio/graphics preferences preserve each other, invalid mixes rejected, launcher forwards saved/default/temporary mixes')
