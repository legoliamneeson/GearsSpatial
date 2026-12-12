"""Compile the same verified build table used by the Python launcher."""
import json
from pathlib import Path
import sys

builds = json.loads(Path(sys.argv[1]).read_text(encoding='utf-8'))
offsets = ('channels', 'engine', 'master', 'mask', 'rate', 'calc', 'master_setup',
           'matrix_call', 'spatial_call')
signatures = {'calc': (14, 15), 'master_setup': (6,), 'matrix_call': (12,), 'spatial_call': (12,)}
lines = ['#pragma once', '#include <windows.h>', '#include <array>',
         '#include <span>', 'struct GameBuild {', 'const wchar_t* module;',
         'DWORD timestamp; DWORD image_size;']
lines += [f'SIZE_T {field};' for field in offsets]
lines += [f'std::span<const BYTE> {field}_signature;' for field in signatures]
lines += ['};']
for index, build in enumerate(builds):
    for field, sizes in signatures.items():
        values = bytes.fromhex(build['signatures'][field])
        assert len(values) in sizes and build[field] + len(values) <= build['image_size']
        lines.append(f'static constexpr BYTE signature_{index}_{field}[] = {{{", ".join(f"0x{v:02x}" for v in values)}}};')
lines += ['static constexpr GameBuild gameBuilds[] = {']
for index, build in enumerate(builds):
    assert build['module'] in ('GOWDE-WinGDK.exe', 'GOWDE-Steam.exe')
    lines += ['{', f'.module = L"{build["module"]}",',
              f'.timestamp = {build["timestamp"]}u, .image_size = {build["image_size"]}u,']
    for field in offsets:
        assert 0 < build[field] < build['image_size']
        lines.append(f'.{field} = 0x{build[field]:x},')
    for field in signatures:
        lines.append(f'.{field}_signature = signature_{index}_{field},')
    lines += ['},']
lines += ['};', '']
Path(sys.argv[2]).write_text('\n'.join(lines), encoding='utf-8')
