"""Verify both startup paths with real Windows child processes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

import cpu_affinity as affinity

if '--fixture' in sys.argv:
    # The first user-code action reads the process's inherited/startup mask.
    Path(sys.argv[-1]).write_text(json.dumps({'mask': affinity.process_mask(affinity.K.GetCurrentProcess())}))
    raise SystemExit()

cores = affinity.core_masks()
parent = affinity.K.GetCurrentProcess()
original = affinity.process_mask(parent)
selected = affinity.select_mask(original, cores)
assert selected & ~original == 0
assert all((selected & core).bit_count() == 1 for core in cores if core & original)
assert affinity.select_mask(0b101010, [0b11, 0b1100, 0b110000]) == 0b101010

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    output = root / 'inherited.json'
    with affinity.inherit_smt_off():
        child = subprocess.Popen([sys.executable, __file__, '--fixture', str(output)])
    assert affinity.process_mask(parent) == original
    assert child.wait(timeout=10) == 0
    assert json.loads(output.read_text())['mask'] == selected

    try:
        with affinity.inherit_smt_off():
            raise OSError('Simulated spawn failure')
    except OSError:
        pass
    assert affinity.process_mask(parent) == original

    # Unsupported group layouts preserve the original launch behavior.
    output = root / 'unsupported.json'
    with patch.object(affinity.K, 'GetActiveProcessorGroupCount', return_value=2):
        with affinity.inherit_smt_off():
            child = subprocess.Popen([sys.executable, __file__, '--fixture', str(output)])
    assert child.wait(timeout=10) == 0
    assert json.loads(output.read_text())['mask'] == original

    import frida
    device = frida.get_local_device()
    output = root / 'suspended.json'
    pid = device.spawn([sys.executable, str(Path(__file__).resolve()), '--fixture', str(output)])
    try:
        assert not output.exists(), 'Suspended child ran user code too early'
        status = affinity.disable_smt_for_process(pid)
        assert status['mask'] == hex(selected)
    finally:
        device.resume(pid)
    deadline = time.monotonic() + 10
    while not output.exists() and time.monotonic() < deadline:
        time.sleep(.05)
    assert json.loads(output.read_text())['mask'] == selected
    assert affinity.process_mask(parent) == original

print(json.dumps({'result':'passed','physical_cores':len(cores),'original_mask':hex(original),'smt_off_mask':hex(selected),
                  'checks':['child inheritance before user code','suspended Frida spawn before resume','helper affinity restoration','spawn-failure restoration','existing restrictions','unsupported-group fallback']}))
