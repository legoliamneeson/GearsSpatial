"""Start Reloaded with one allowed logical processor per physical core."""
from contextlib import contextmanager
import ctypes as C
from ctypes import wintypes as W
import struct

K = C.WinDLL('kernel32', use_last_error=True)
K.GetActiveProcessorGroupCount.argtypes = []
K.GetActiveProcessorGroupCount.restype = W.WORD
K.GetLogicalProcessorInformationEx.argtypes = [C.c_int, C.c_void_p, C.POINTER(W.DWORD)]
K.GetLogicalProcessorInformationEx.restype = W.BOOL
K.GetProcessAffinityMask.argtypes = [W.HANDLE, C.POINTER(C.c_size_t), C.POINTER(C.c_size_t)]
K.GetProcessAffinityMask.restype = W.BOOL
K.SetProcessAffinityMask.argtypes = [W.HANDLE, C.c_size_t]
K.SetProcessAffinityMask.restype = W.BOOL
K.GetCurrentProcess.argtypes = []
K.GetCurrentProcess.restype = W.HANDLE
K.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
K.OpenProcess.restype = W.HANDLE
K.CloseHandle.argtypes = [W.HANDLE]
K.CloseHandle.restype = W.BOOL


def core_masks():
    if C.sizeof(C.c_void_p) != 8 or K.GetActiveProcessorGroupCount() != 1:
        raise RuntimeError('Automatic SMT affinity supports 64-bit, single-processor-group PCs.')
    size = W.DWORD()
    if K.GetLogicalProcessorInformationEx(0, None, C.byref(size)) or C.get_last_error() != 122:
        raise C.WinError(C.get_last_error())
    data = C.create_string_buffer(size.value)
    if not K.GetLogicalProcessorInformationEx(0, data, C.byref(size)):
        raise C.WinError(C.get_last_error())
    raw = data.raw[:size.value]
    result = []
    offset = 0
    while offset < len(raw):
        relationship, length = struct.unpack_from('<II', raw, offset)
        if length < 48 or offset + length > len(raw) or relationship != 0:
            raise RuntimeError('Unrecognized Windows processor topology.')
        count = struct.unpack_from('<H', raw, offset + 30)[0]
        mask, group = struct.unpack_from('<QH', raw, offset + 32)
        if count != 1 or group != 0 or not mask:
            raise RuntimeError('Unsupported processor-group topology.')
        result.append(mask)
        offset += length
    if not result:
        raise RuntimeError('Windows returned no physical CPU cores.')
    return result


def process_mask(handle):
    allowed, system = C.c_size_t(), C.c_size_t()
    if not K.GetProcessAffinityMask(handle, C.byref(allowed), C.byref(system)):
        raise C.WinError(C.get_last_error())
    if not allowed.value or not system.value:
        raise RuntimeError('The process affinity cannot be represented in one processor group.')
    return allowed.value


def select_mask(allowed, cores):
    selected = 0
    for core in cores:
        available = core & allowed
        selected |= available & -available
    if not selected or selected & ~allowed:
        raise RuntimeError('No valid physical-core affinity was found.')
    return selected


def disable_smt_for_process(pid):
    handle = K.OpenProcess(0x400 | 0x200, False, pid)
    if not handle:
        raise C.WinError(C.get_last_error())
    try:
        previous = process_mask(handle)
        selected = select_mask(previous, core_masks())
        if not K.SetProcessAffinityMask(handle, selected):
            raise C.WinError(C.get_last_error())
        actual = process_mask(handle)
        if actual != selected:
            raise RuntimeError('Another affinity rule overrode the requested SMT-off mask.')
        return {'state': 'applied', 'mode': 'one_thread_per_physical_core',
                'previous_mask': hex(previous), 'mask': hex(actual),
                'logical_processors': actual.bit_count()}
    finally:
        K.CloseHandle(handle)


@contextmanager
def inherit_smt_off():
    # CreateProcess inherits affinity before the child's first instruction.
    # Restore the helper immediately after spawn, including failure paths.
    handle = K.GetCurrentProcess()
    try:
        previous = process_mask(handle)
        selected = select_mask(previous, core_masks())
        if not K.SetProcessAffinityMask(handle, selected):
            raise C.WinError(C.get_last_error())
    except (OSError, RuntimeError):
        # bind_game reports a denied/unsupported affinity separately. Keep
        # launching normally if startup inheritance cannot be configured.
        yield
        return
    try:
        yield
    finally:
        if not K.SetProcessAffinityMask(handle, previous):
            raise C.WinError(C.get_last_error())
