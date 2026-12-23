"""Windows: keep a child in a Job Object, so no compiler or helper it starts outlives the tool that started it."""
import ctypes
from ctypes import wintypes
import signal
import subprocess
import sys

KILL_ON_JOB_CLOSE = 0x2000
EXTENDED_LIMIT_INFORMATION = 9


class _Basic(ctypes.Structure):
    _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD), ('SchedulingClass', wintypes.DWORD)]


class _Extended(ctypes.Structure):
    _fields_ = [('BasicLimitInformation', _Basic), ('IoInfo', ctypes.c_uint64 * 6),
                ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]


class Job:
    """A job holding `child` and all it starts from now on. Closing it, or this process ending, kills them."""
    def __init__(self, child):
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateJobObjectW.restype = wintypes.HANDLE
        kernel.CreateJobObjectW.argtypes = (ctypes.c_void_p, wintypes.LPCWSTR)
        kernel.SetInformationJobObject.argtypes = (wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD)
        kernel.AssignProcessToJobObject.argtypes = (wintypes.HANDLE, wintypes.HANDLE)
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        self._close = kernel.CloseHandle
        self.handle = kernel.CreateJobObjectW(None, None)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        limits = _Extended()
        limits.BasicLimitInformation.LimitFlags = KILL_ON_JOB_CLOSE
        if not (kernel.SetInformationJobObject(self.handle, EXTENDED_LIMIT_INFORMATION, ctypes.byref(limits), ctypes.sizeof(limits))
                and kernel.AssignProcessToJobObject(self.handle, int(child._handle))):
            error = ctypes.get_last_error()
            self.close()
            if child.poll() is None:  # a child that already ended cannot be assigned
                raise ctypes.WinError(error)

    def close(self):
        if self.handle:
            self._close(self.handle)
            self.handle = None


def stop(child, job, grace):
    """Ctrl+Break first, so Ninja and gclient can finish cleanly; then end whatever is left. Never waits without a bound."""
    if child.poll() is None:
        try:
            child.send_signal(signal.CTRL_BREAK_EVENT)
            child.wait(timeout=grace)
        except (OSError, subprocess.TimeoutExpired):
            pass
    try:
        if job:
            job.close()
        elif child.poll() is None:  # no job could be made
            subprocess.run(['taskkill', '/T', '/F', '/PID', str(child.pid)], capture_output=True, timeout=grace)
        child.wait(timeout=grace)
    except subprocess.TimeoutExpired:
        print(f'Process {child.pid} did not end; stop it by hand.', file=sys.stderr)
