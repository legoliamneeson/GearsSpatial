"""Independent Windows game-exit supervision, including stuck Frida calls."""
import ctypes as C
from ctypes import wintypes as W
import ntpath
import os
import subprocess
import threading
from game_builds import BUILDS

K=C.WinDLL('kernel32',use_last_error=True)
K.OpenProcess.argtypes=[W.DWORD,W.BOOL,W.DWORD]
K.OpenProcess.restype=W.HANDLE
K.CloseHandle.argtypes=[W.HANDLE]
K.WaitForSingleObject.argtypes=[W.HANDLE,W.DWORD]
K.WaitForSingleObject.restype=W.DWORD
K.QueryFullProcessImageNameW.argtypes=[W.HANDLE,W.DWORD,W.LPWSTR,C.POINTER(W.DWORD)]
K.QueryFullProcessImageNameW.restype=W.BOOL


class GameExited(RuntimeError):
    pass


def bounded_call(function,seconds=3):
    """Bound even Python RPC waits, which Frida Cancellable does not bound."""
    done=threading.Event()
    result={}
    def run():
        try:result['value']=function()
        except BaseException as exc:result['error']=exc
        finally:done.set()
    threading.Thread(target=run,daemon=True).start()
    if not done.wait(seconds):raise TimeoutError('The mod connection did not finish in time.')
    if 'error' in result:raise result['error']
    return result.get('value')


class GameExitGuard:
    """Retain the actual process object, never a name-only/PID-only poll.

    After confirmed game exit, let normal cleanup finish for six seconds.
    If the owning helper is stuck, end its exact registered child and then
    itself. The game handle has query/wait rights only; it cannot kill Gears.
    """
    def __init__(self,pid,expected_name=None,grace_seconds=6.,exit_process=os._exit):
        self.pid=pid
        self.exited=threading.Event()
        self.finished=threading.Event()
        self.child=None
        self.forced_child=False
        self.exit_process=exit_process
        self.grace_seconds=grace_seconds
        self.handle=K.OpenProcess(0x100000|0x1000,False,pid)
        if not self.handle:
            if C.get_last_error()==87:raise GameExited('Gears has already closed.')
            raise C.WinError(C.get_last_error())
        try:
            size=W.DWORD(32768)
            path=C.create_unicode_buffer(size.value)
            if not K.QueryFullProcessImageNameW(self.handle,0,path,C.byref(size)):
                if K.WaitForSingleObject(self.handle,0)==0:raise GameExited('Gears has already closed.')
                raise C.WinError(C.get_last_error())
            if ntpath.basename(path.value).lower() not in (BUILDS if expected_name is None else (expected_name.lower(),)):
                raise RuntimeError('The game process changed before monitoring could begin.')
        except BaseException:
            K.CloseHandle(self.handle)
            self.handle=None
            raise
        self.thread=threading.Thread(target=self._watch,name='Gears exit guard',daemon=True)
        self.thread.start()

    def _watch(self):
        while not self.finished.is_set():
            result=K.WaitForSingleObject(self.handle,200)
            if result==0:
                self.exited.set()
                if not self.finished.wait(self.grace_seconds):
                    self.stop_child()
                    self.exit_process(0)
                return
            if result!=258:
                # A wait failure is not proof of game exit. Never terminate
                # a helper based merely on a missing/invalid observation.
                return

    def bind_child(self,child):
        self.child=child

    def stop_child(self):
        child=self.child
        if child is None or child.poll() is not None:return
        self.forced_child=True
        try:
            child.terminate()  # Popen's retained handle, not a reused PID.
            child.wait(timeout=1)
        except (OSError,subprocess.TimeoutExpired):
            pass

    def wait_child(self,child):
        self.bind_child(child)
        while True:
            try:return child.wait(timeout=.2)
            except subprocess.TimeoutExpired:
                if self.exited.is_set():
                    try:return child.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        self.stop_child()
                        return 0

    def close(self):
        self.finished.set()
        self.thread.join(timeout=2)
        # Never close a handle while another thread is still waiting on it.
        if not self.thread.is_alive() and self.handle:
            K.CloseHandle(self.handle)
            self.handle=None


def clean_exit(code):
    """The CLI has already closed logs and restored live audio in finally.

    Avoid a second unbounded wait in Frida/interpreter finalization. This
    terminates only the current helper; no other process is selected here.
    """
    import sys
    for stream in [sys.stdout,sys.stderr]:
        if stream:
            try:stream.flush()
            except (OSError,ValueError):pass
    os._exit(code)
