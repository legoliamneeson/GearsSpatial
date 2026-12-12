"""Check release ZIP integrity, manifests, portability and audio separation."""
import hashlib
import json
from pathlib import Path
import re
import sys
import zipfile

release = Path(sys.argv[1]).resolve()
results = []
for archive in sorted(release.glob('*.zip')):
    with zipfile.ZipFile(archive) as zipped:
        assert zipped.testzip() is None, archive.name
        entries = zipped.namelist()
        top = {n.split('/')[0] for n in entries}
        assert len(top) == 1
        prefix = next(iter(top)) + '/'
        names = {n[len(prefix):] for n in entries}
        assert not any(n.startswith(('/', '\\')) or '..' in Path(n).parts for n in entries)
        forbidden = ('launcher-settings.json', 'ReShade.log', 'renodx-devkit.addon64')
        assert not any(Path(n).name in forbidden for n in names)
        assert not any(any(p in n.split('/') for p in ('logs', 'backups', '__pycache__', 'build', '.git')) for n in names)
        manifest = json.loads(zipped.read(prefix + 'release-manifest.json'))
        assert set(manifest['files']) == names - {'release-manifest.json'}
        for name, digest in manifest['files'].items():
            data = zipped.read(prefix + name)
            assert hashlib.sha256(data).hexdigest() == digest, name
            if Path(name).suffix.lower() in ('.py', '.json', '.ini', '.cmd', '.md', '.txt'):
                normalized = data.lower().replace(b'\\', b'/')
                assert not re.search(rb'[a-z]:/+users/+[^/\s]+/', normalized), name
        assert 'licenses/ReShade-BSD-3-Clause.txt' in names
        assert 'licenses/RenoDX-MIT.txt' in names
        assert 'renodx-gearsreloaded.addon64' in names
        assert '--visuals-only' in zipped.read(prefix + 'Start ReShade + RenoDX.cmd').decode()
        assert 'Techniques=' in zipped.read(prefix + 'ReShadePreset.ini').decode().splitlines()
        if manifest['mode'] == 'visuals_only':
            assert not names.intersection({'GearsSpatial.dll', 'run_spatial.py', 'SpatialCheck.exe', 'Gears Reloaded + Atmos.exe'})
        else:
            assert 'licenses/MinHook-BSD.txt' in names
            code = zipped.read(prefix + 'auto_launch.py').decode()
            expected = re.search(r"DLL_SHA256 = '([0-9a-f]{64})'", code).group(1)
            assert hashlib.sha256(zipped.read(prefix + 'GearsSpatial.dll')).hexdigest() == expected
        results.append({'archive': archive.name, 'mode': manifest['mode'],
                        'files': len(names), 'bytes': archive.stat().st_size,
                        'sha256': hashlib.sha256(archive.read_bytes()).hexdigest(), 'result': 'passed'})
assert len(results) == 2
(release / 'release-validation.json').write_text(json.dumps({'archives': results}, indent=2) + '\n')
print(json.dumps(results, indent=2))
