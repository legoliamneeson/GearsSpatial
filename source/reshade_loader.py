"""Early ReShade loading; all DLL/config files remain in the mod directory."""
import json
from pathlib import Path
import struct
import threading
from game_builds import BUILDS, launch_environment
from process_lifetime import bounded_call


def choose_dll(root):
    root = Path(root)
    for name in ['ReShade64.dll', 'dxgi.dll']:
        path = root / name
        if not path.is_file():
            continue
        with path.open('rb') as stream:
            header = stream.read(64)
            if len(header) != 64 or header[:2] != b'MZ':
                raise RuntimeError(f'{name} is not a Windows DLL.')
            offset = struct.unpack_from('<I', header, 0x3c)[0]
            if offset > 16 * 1024 * 1024:
                raise RuntimeError(f'{name} has an invalid executable header.')
            stream.seek(offset)
            pe = stream.read(24)
            if pe[:4] != b'PE\0\0' or len(pe) < 24 or struct.unpack_from('<H', pe, 4)[0] != 0x8664:
                raise RuntimeError('A 64-bit ReShade DLL is required.')
        return path.resolve()
    raise RuntimeError('No ReShade64.dll or dxgi.dll was found in the spatial mod folder.')


AGENT = r'''
rpc.exports = { load(path) {
    const game = Process.mainModule;
    const build = BUILD_PROFILES.find(b => b.module.toLowerCase() === game.name.toLowerCase());
    if (!build) throw new Error('Unexpected game process');
    const nt = game.base.add(game.base.add(0x3c).readU32());
    if (nt.readU32() !== 0x4550 || nt.add(8).readU32() !== build.timestamp ||
        nt.add(24+56).readU32() !== build.image_size) throw new Error('Unsupported game build');
    const modules = Process.enumerateModules();
    if (modules.some(m => /easyanticheat|battleye/i.test(m.name))) throw new Error('Protected game session is unsupported');
    let dll = modules.find(m => m.findExportByName('ReShadeVersion') !== null);
    const existing = dll !== undefined;
    if (!dll) dll = Module.load(path);
    const marker = dll.findExportByName('ReShadeVersion');
    if (marker === null) throw new Error('The selected DLL is not ReShade');
    // Graphics hooks must remain resident even if the audio controller stops.
    const pin = new NativeFunction(Process.getModuleByName('kernel32.dll').getExportByName('GetModuleHandleExW'), 'int', ['uint','pointer','pointer']);
    const handle = Memory.alloc(Process.pointerSize);
    if (!pin(5, dll.base, handle)) throw new Error('Could not retain ReShade until game exit');
    return { loaded:true, already_loaded:existing, path:dll.path, version:marker.readPointer().readUtf8String() };
}};
'''


class EarlyGame:
    def __init__(self, device, executable, root, on_spawn=None):
        import frida
        self.device = device
        self.session = None
        self.script = None
        self.detached = threading.Event()
        self.returncode = None
        self.reshade = {'loaded': False}
        self.warning = None
        dll = choose_dll(root)
        self.pid = device.spawn([str(executable)], cwd=str(Path(executable).parent),
                                env=launch_environment(executable, root))
        try:
            if on_spawn:on_spawn(self.pid)
        except BaseException:
            # A failed lifetime check is not an optional graphics warning.
            try:device.resume(self.pid)
            except Exception:pass
            raise
        resumed = False
        try:
            self.session = device.attach(self.pid)
            self.session.on('detached', lambda *args: self.detached.set())
            self.script = self.session.create_script(AGENT.replace('BUILD_PROFILES', json.dumps(list(BUILDS.values()))))
            self.script.load()
            # Bound the Python RPC wait itself; Cancellable alone does not
            # interrupt the synchronous condition wait in this Frida version.
            self.reshade = bounded_call(lambda:self.script.exports_sync.load(str(dll)),15)
        except Exception as exc:
            self.warning = str(exc)
        finally:
            try:
                device.resume(self.pid)
                resumed = True
            finally:
                if not resumed:
                    self.close()

    def poll(self):
        if self.detached.is_set() or not any(p.pid == self.pid for p in self.device.enumerate_processes()):
            self.returncode = 0
        return self.returncode

    def close(self):
        if self.detached.is_set():
            return
        try:
            if self.script:
                self.script.unload()
        except Exception:
            pass
        finally:
            if self.session:
                try:
                    self.session.detach()
                except Exception:
                    pass
