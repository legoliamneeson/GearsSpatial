"""No UI: early-injection lifecycle, failure recovery and preference persistence."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import tempfile
import argparse
import reshade_loader as loader
import launcher_settings as settings

parser=argparse.ArgumentParser();parser.add_argument('--root',type=Path,default=Path(__file__).resolve().parent.parent)
root=parser.parse_args().root.resolve()
assert loader.choose_dll(root).name in ('ReShade64.dll','dxgi.dll')
exe=Path(r'C:\Games with spaces\Gears\Binaries_x64\GOWDE-WinGDK.exe')
for game_name in ('GOWDE-WinGDK.exe', 'GOWDE-Steam.exe'):
    exe=exe.with_name(game_name)
    for fail in [False,True]:
        calls=[]
        class Script:
            def load(self):calls.append('script_load')
            def unload(self):calls.append('script_unload')
            @property
            def exports_sync(self):return self
            def load_export(self,path):
                if fail:raise RuntimeError('DLL load failed')
                return {'loaded':True,'version':'6.8.0','path':path}
        class Session:
            def on(self,*args):pass
            def create_script(self,code):
                script=Script();script.exports_sync_object=SimpleNamespace(load=script.load_export)
                return SimpleNamespace(load=script.load,unload=script.unload,exports_sync=script.exports_sync_object)
            def detach(self):calls.append('detach')
        class Device:
            def spawn(self,argv,**kwargs):
                assert argv==[str(exe)]
                assert kwargs['cwd']==str(exe.parent)
                assert kwargs['env']['RESHADE_BASE_PATH_OVERRIDE']==str(root.resolve())
                if game_name == 'GOWDE-Steam.exe':
                    assert kwargs['env']['SteamAppId']=='2523720'
                    assert kwargs['env']['EOS_USE_ANTICHEATCLIENTNULL']=='1'
                calls.append('spawn');return 123
            def attach(self,pid):calls.append('attach');return Session()
            def resume(self,pid):assert pid==123;calls.append('resume')
            def enumerate_processes(self):return [SimpleNamespace(pid=123)]
        game=loader.EarlyGame(Device(),exe,root,on_spawn=lambda pid:calls.append('lifetime_bound'))
        assert calls.index('lifetime_bound')<calls.index('attach')
        assert 'resume' in calls
        assert bool(game.warning)==fail
        assert game.reshade.get('loaded')== (not fail)
        assert game.poll() is None
        game.close();assert calls[-1]=='detach'
with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as temp:
    path=Path(temp)/'settings.json'
    with patch.object(settings,'validate_game_exe',return_value=exe.resolve()):
        saved=settings.save_settings(exe,path,reshade_enabled=False)
        assert saved['reshade_enabled'] is False
        assert settings.save_settings(exe,path)['reshade_enabled'] is False
        assert settings.load_settings(path)['game_exe']==str(exe.resolve())
        assert settings.save_settings(exe,path,reshade_enabled=True)['reshade_enabled'] is True
print('PASS: early DLL selection, correct target/cwd/base path, resume on success/failure, session cleanup, persistent graphics toggle')
