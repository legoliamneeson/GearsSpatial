"""Choose and remember the supported Gears installation."""
import json
import os
from pathlib import Path
import struct
from game_builds import BUILDS

ROOT = Path(__file__).resolve().parent
SETTINGS = ROOT / 'launcher-settings.json'
MIX_PROFILES = ('immersive', 'directional')


def validate_game_exe(value):
    text = str(value).strip().strip('"')
    if not text:
        raise ValueError('Choose the Gears game executable, or use the installed Xbox game.')
    path = Path(os.path.expandvars(text)).expanduser().resolve(strict=True)
    if not path.is_file() or path.suffix.lower() != '.exe':
        raise ValueError('Choose a game .exe file.')
    build = BUILDS.get(path.name.lower())
    if build is None:
        raise ValueError('Choose GOWDE-WinGDK.exe or GOWDE-Steam.exe from a supported Reloaded build.')
    try:
        with path.open('rb') as stream:
            dos = stream.read(64)
            if len(dos) < 64 or dos[:2] != b'MZ':
                raise ValueError('The selected file is not a Windows executable.')
            offset = struct.unpack_from('<I', dos, 0x3c)[0]
            if offset > 16 * 1024 * 1024:
                raise ValueError('The selected executable header is not recognized.')
            stream.seek(offset)
            pe = stream.read(264)
            if len(pe) < 264 or pe[:4] != b'PE\0\0' or struct.unpack_from('<H', pe, 4)[0] != 0x8664:
                raise ValueError('Choose the supported 64-bit Gears executable.')
            if (struct.unpack_from('<I', pe, 8)[0] != build['timestamp']
                    or struct.unpack_from('<I', pe, 24 + 56)[0] != build['image_size']):
                raise ValueError('This game build is not supported by the current audio mod.')
    except PermissionError:
        # Xbox protects some installed game files. The running executable is
        # independently fingerprinted before the audio bridge can be loaded.
        pass
    return path


def load_settings(path=SETTINGS):
    if not path.exists():
        return None
    try:
        value = json.loads(path.read_text(encoding='utf-8'))
        if not isinstance(value, dict) or value.get('version') != 1:
            raise ValueError('Unrecognized launcher settings.')
        selected = value.get('game_exe')
        if selected is not None and (not isinstance(selected, str) or not selected.strip()):
            raise ValueError('Invalid saved game location.')
        enabled=value.get('reshade_enabled',True)
        if not isinstance(enabled,bool):raise ValueError('Invalid ReShade preference.')
        mix=value.get('mix_profile','immersive')
        if mix not in MIX_PROFILES:raise ValueError('Invalid audio mix preference.')
        return {'version': 1, 'game_exe': selected, 'reshade_enabled':enabled, 'mix_profile':mix,
                'cpu_affinity': value.get('cpu_affinity') is True}
    except (OSError, ValueError) as exc:
        raise ValueError('The saved game location could not be read. Open Choose Game Location.cmd to set it again.') from exc


def save_settings(selected, path=SETTINGS, reshade_enabled=None, mix_profile=None, cpu_affinity=None):
    try:previous=load_settings(path) or {}
    except ValueError:previous={}
    if reshade_enabled is None:reshade_enabled=previous.get('reshade_enabled',True)
    if cpu_affinity is None:
        cpu_affinity = previous.get('cpu_affinity', False)
    if mix_profile is None:mix_profile=previous.get('mix_profile','immersive')
    if mix_profile not in MIX_PROFILES:raise ValueError('Choose Immersive or Directional audio.')
    data = {'version': 1, 'game_exe': str(validate_game_exe(selected)) if selected is not None else None,
            'reshade_enabled':bool(reshade_enabled),'mix_profile':mix_profile, 'cpu_affinity': cpu_affinity is True}
    temporary = path.with_suffix('.json.tmp')
    temporary.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
    temporary.replace(path)
    return data


def steam_game():
    """Offer a validated installation without changing an existing selection."""
    import re
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam') as key:
            steam = Path(winreg.QueryValueEx(key, 'SteamPath')[0])
    except OSError:
        return None
    libraries = [steam]
    try:
        vdf = (steam/'steamapps/libraryfolders.vdf').read_text(encoding='utf-8')
        libraries.extend(Path(value.replace('\\\\', '\\')) for value in re.findall(r'"path"\s+"([^"]+)"', vdf))
    except (OSError, UnicodeError):
        pass
    for library in libraries:
        try:
            return validate_game_exe(library/'steamapps/common/Gears of War Reloaded/Binaries_x64/GOWDE-Steam.exe')
        except (OSError, ValueError):
            continue
    return None


def choose_game_location(visuals_only=False):
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
    window = tk.Tk()
    window.title('Gears + Atmos â€” Launcher settings')
    window.resizable(False, False)
    body = ttk.Frame(window, padding=20)
    body.grid(sticky='nsew')
    ttk.Label(body, text='Where is Gears of War: Reloaded?', font=('Segoe UI', 12, 'bold')).grid(row=0, column=0, columnspan=2, sticky='w')
    ttk.Label(body, text='Choose your installed Xbox / Game Pass or Steam game executable.').grid(row=1, column=0, columnspan=2, sticky='w', pady=(8, 14))
    try:
        previous = load_settings()
    except ValueError:
        previous = None
    selected = tk.StringVar(value=(previous.get('game_exe') if previous else steam_game()) or '')
    reshade_enabled=tk.BooleanVar(value=(previous or {}).get('reshade_enabled',(ROOT/'ReShade64.dll').is_file()))
    affinity = tk.BooleanVar(value=(previous or {}).get('cpu_affinity', False))
    mix_profile=tk.StringVar(value=(previous or {}).get('mix_profile','immersive').title())
    entry = ttk.Entry(body, textvariable=selected, width=66)
    entry.grid(row=2, column=0, sticky='ew', padx=(0, 8))
    result = []

    def browse():
        current = Path(selected.get().strip().strip('"')) if selected.get().strip() else None
        options = {'parent': window, 'title': 'Select GOWDE-WinGDK.exe or GOWDE-Steam.exe',
                   'filetypes': [('Game executable', '*.exe')], 'defaultextension': '.exe'}
        if current and current.parent.is_dir():
            options['initialdir'] = str(current.parent)
        choice = filedialog.askopenfilename(**options)
        if choice:
            selected.set(choice)

    def finish(value):
        try:
            saved = save_settings(value,reshade_enabled=True if visuals_only else reshade_enabled.get(),mix_profile=mix_profile.get().lower(),
                                  cpu_affinity=affinity.get())
        except (OSError, ValueError) as exc:
            messagebox.showerror('Game location', str(exc), parent=window)
            return
        result.append(saved)
        window.destroy()

    ttk.Button(body, text='Browseâ€¦', command=browse).grid(row=2, column=1)
    ttk.Label(body, text='Supported: Xbox 1.0.260.0 or Steam 1.0.381.6947 (single-player).', foreground='#555555').grid(row=3, column=0, columnspan=2, sticky='w', pady=(10, 18))
    if not visuals_only:
        ttk.Checkbutton(body,text='Load ReShade when starting the game',variable=reshade_enabled).grid(row=4,column=0,columnspan=2,sticky='w',pady=(0,14))
        mixes=ttk.Frame(body)
        mixes.grid(row=5,column=0,columnspan=2,sticky='w',pady=(0,14))
        ttk.Label(mixes,text='Audio mix:').pack(side='left',padx=(0,8))
        ttk.Combobox(mixes,textvariable=mix_profile,values=['Immersive','Directional'],state='readonly',width=18).pack(side='left')
        ttk.Label(body,text='Immersive keeps source width; Directional uses the previous tight height placement.',
                  foreground='#555555').grid(row=6,column=0,columnspan=2,sticky='w',pady=(0,14))
    ttk.Checkbutton(body, text='CPU affinity: use one thread per physical core for Gears',
                    variable=affinity).grid(row=7, column=0, columnspan=2, sticky='w', pady=(0, 14))
    buttons = ttk.Frame(body)
    buttons.grid(row=8, column=0, columnspan=2, sticky='ew')
    ttk.Button(buttons, text='Use installed Xbox game', command=lambda: finish(None)).pack(side='left')
    ttk.Button(buttons, text='Cancel', command=window.destroy).pack(side='right')
    ttk.Button(buttons, text='Save settings', command=lambda: finish(selected.get())).pack(side='right', padx=(0, 8))
    window.bind('<Return>', lambda event: finish(selected.get()))
    window.bind('<Escape>', lambda event: window.destroy())
    window.after(0, entry.focus_set)
    window.mainloop()
    return result[0] if result else None
