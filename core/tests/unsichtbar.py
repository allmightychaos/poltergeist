"""Startet Tests auf einem eigenen, unsichtbaren Windows-Desktop: Fenster und Meldungen stören niemanden, der gerade am PC sitzt.
Aufruf (im Ordner core/ oder unlock/):  py ..\\core\\tests\\unsichtbar.py -m unittest tests.test_settings
Meldet am Ende, wie viele Fenster dabei trotzdem auf dem sichtbaren Desktop erschienen sind (soll: 0)."""
import ctypes
import subprocess
import sys
import tempfile
from ctypes import wintypes

u, k = ctypes.WinDLL("user32", use_last_error=True), ctypes.WinDLL("kernel32", use_last_error=True)


class StartupInfo(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("r", wintypes.LPWSTR), ("desktop", wintypes.LPWSTR), ("title", wintypes.LPWSTR)] + \
               [(n, wintypes.DWORD) for n in ("x", "y", "cx", "cy", "ccx", "ccy", "fill", "flags")] + \
               [("show", wintypes.WORD), ("cbr", wintypes.WORD), ("r2", ctypes.c_void_p)] + [(n, wintypes.HANDLE) for n in ("i", "o", "e")]


class ProcessInfo(ctypes.Structure):
    _fields_ = [("process", wintypes.HANDLE), ("thread", wintypes.HANDLE), ("pid", wintypes.DWORD), ("tid", wintypes.DWORD)]


ENUM = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
u.CreateDesktopW.restype = wintypes.HANDLE
u.CreateDesktopW.argtypes = [wintypes.LPCWSTR, ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
u.CloseDesktop.argtypes = [wintypes.HANDLE]
u.EnumWindows.argtypes = [ENUM, wintypes.LPARAM]
u.IsWindowVisible.argtypes = [wintypes.HWND]
u.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
u.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
k.CreateProcessW.argtypes = [wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p, wintypes.BOOL, wintypes.DWORD,
                             ctypes.c_void_p, wintypes.LPCWSTR, ctypes.POINTER(StartupInfo), ctypes.POINTER(ProcessInfo)]
k.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
k.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]


def visible():   # sichtbare Fenster, die zu uns gehören könnten (Titel oder Klasse), auf dem Desktop des Nutzers
    out = set()

    @ENUM
    def each(w, _):
        cls, text = ctypes.create_unicode_buffer(99), ctypes.create_unicode_buffer(99)
        u.GetClassNameW(w, cls, 99)
        u.GetWindowTextW(w, text, 99)
        if u.IsWindowVisible(w) and ("Poltergeist" in text.value + cls.value or cls.value == "#32770"):
            out.add((w, cls.value, text.value))
        return True
    u.EnumWindows(each, 0)
    return out


def main():
    name = "PoltergeistTest"
    desk = u.CreateDesktopW(name, None, None, 0, 0x10000000, None)   # GENERIC_ALL
    if not desk:
        sys.exit(f"Kein unsichtbarer Desktop möglich (Fehler {ctypes.get_last_error()}), nichts gestartet.")
    before, seen = visible(), set()
    with tempfile.TemporaryDirectory() as tmp:
        log = tmp + r"\ausgabe.txt"   # Python schreibt selbst hinein: so braucht es keine Konsole und keine vererbten Handles
        boot = f"import sys,runpy; sys.stdout=sys.stderr=open({log!r},'w',encoding='utf-8',buffering=1); " \
               f"sys.path.insert(0,''); sys.argv={sys.argv[2:]!r}; runpy.run_module({sys.argv[2]!r},run_name='__main__',alter_sys=True)"
        s, p = StartupInfo(), ProcessInfo()
        s.cb, s.desktop = ctypes.sizeof(s), name
        cmd = ctypes.create_unicode_buffer(subprocess.list2cmdline([sys.executable, "-c", boot]))
        if not k.CreateProcessW(None, cmd, None, None, False, 0x08000000, None, None, ctypes.byref(s), ctypes.byref(p)):   # CREATE_NO_WINDOW
            sys.exit(f"Start fehlgeschlagen (Fehler {ctypes.get_last_error()})")
        while k.WaitForSingleObject(p.process, 50):
            seen |= visible() - before
        code = wintypes.DWORD()
        k.GetExitCodeProcess(p.process, ctypes.byref(code))
        sys.stdout.reconfigure(encoding="utf-8")
        print(open(log, encoding="utf-8").read())
    u.CloseDesktop(desk)
    print(f"Auf dem sichtbaren Desktop erschienen: {len(seen)}", *sorted(seen))
    sys.exit(code.value)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "-m":
        sys.exit(__doc__)
    main()
