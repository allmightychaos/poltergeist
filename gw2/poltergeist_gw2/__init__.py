"""
gw2-Add-on für Poltergeist: startet Gw2-64.exe und klickt im Launcher per Bilderkennung "Anmelden" und "Spielen".

Die Aktion `start` läuft als Kindprozess in der Sitzung des angemeldeten Benutzers (nur dort gibt es Bildschirm und
Maus; der PC muss entsperrt sein). Es wird nur der Launcher bedient, im Spiel selbst wird nichts automatisiert.
OpenCV/Pillow werden erst im Kindprozess geladen, damit der Host-Prozess klein bleibt.
"""
import ctypes
import subprocess
import time
from pathlib import Path

DEFAULTS = {
    "enabled": True,
    "gw2_exe": r"C:\Program Files\Guild Wars 2\Gw2-64.exe",
    "images_dir": "images",   # Vorlagen je Knopf und Sprache, Namen siehe TEMPLATES (.png oder .jpg)
    "threshold": 0.80,        # Match-Schwelle (0..1); echter Treffer ~1.00, ohne Launcher <= 0.66
    "login_timeout": 120,     # Sekunden, bis "Anmelden" oder "Spielen" erscheint (Updates!)
    "play_timeout": 180,      # Sekunden, bis "Spielen" nach dem Login erscheint
}
SCALES = (0.8, 0.9, 1.0, 1.1, 1.25, 1.5)   # deckt Windows-Skalierung/Launcher-Größe ab
# Deutsch und Englisch, die beste Vorlage zählt. Nur das Innere des Knopfs, ohne Hintergrund (der wechselt mit dem Launcher-Theme).
TEMPLATES = {"login": ("anmelden-gw2", "login-gw2-en"), "play": ("spielen-gw2", "play-gw2-en")}
POLL = 1.0
SETTLE = 1.5
LOGIN_WAIT = 20   # Sekunden Wartezeit nach einem Klick auf "Anmelden", bevor erneut geklickt/aufgegeben wird


def gw2_running():
    out = subprocess.run(
        ["tasklist", "/FI", "IMAGENAME eq Gw2-64.exe", "/NH"],
        capture_output=True, text=True, errors="replace", stdin=subprocess.DEVNULL,
        creationflags=0x08000000,  # CREATE_NO_WINDOW
    ).stdout or ""
    return "Gw2-64.exe" in out


def _user32():
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)  # echte Pixelkoordinaten
    except Exception:
        ctypes.windll.user32.SetProcessDPIAware()
    u = ctypes.WinDLL("user32", use_last_error=True)
    u.GetForegroundWindow.restype = ctypes.c_void_p   # 64-Bit-Handle nicht auf int kürzen
    return u


def _gw2_windows(user32):
    """Sichtbare Launcher-/Spielfenster: das Programm ist Gw2-64.exe. Lässt sich der Prozess nicht öffnen (andere Rechte), zählt nur
    ein Fenster, dessen Titel genau "Guild Wars 2" ist. Nie Browser-Tabs oder Ordner, die nur so heißen."""
    from ctypes import wintypes
    kernel32 = ctypes.windll.kernel32
    kernel32.OpenProcess.restype = wintypes.HANDLE
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, _):
        if not user32.IsWindowVisible(hwnd) or user32.GetWindowTextLengthW(hwnd) == 0:
            return True
        title = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(hwnd, title, 256)
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        h = kernel32.OpenProcess(0x1000, False, pid.value)  # PROCESS_QUERY_LIMITED_INFORMATION
        if h:
            buf = ctypes.create_unicode_buffer(520)
            size = wintypes.DWORD(520)
            if kernel32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(size)) and buf.value.lower().endswith("\\gw2-64.exe"):
                found.append(hwnd)
            kernel32.CloseHandle(h)
        elif title.value.strip().lower() == "guild wars 2":
            found.append(hwnd)
        return True

    user32.EnumWindows(cb, 0)
    return found


_own = [0]   # Tick (GetTickCount) der letzten eigenen Eingabe bzw. beim Start: alles Spätere kommt vom Nutzer


def _tick():
    return ctypes.windll.kernel32.GetTickCount() & 0xFFFFFFFF


def last_input(user32):
    """Tick der letzten Eingabe (Tastatur/Maus) in dieser Sitzung, None wenn unbekannt."""
    from ctypes import wintypes

    class LASTINPUTINFO(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.UINT), ("dwTime", wintypes.DWORD)]
    info = LASTINPUTINFO(ctypes.sizeof(LASTINPUTINFO))
    return info.dwTime if user32.GetLastInputInfo(ctypes.byref(info)) else None


def user_active(user32, mouse):
    """Nutzer am PC? Maus woanders als von uns zurückgelassen, oder eine Eingabe, die nicht von uns stammt."""
    if not _same(cursor_pos(user32), mouse):
        return True
    li = last_input(user32)
    d = None if li is None else (li - _own[0]) & 0xFFFFFFFF
    return d is not None and 100 < d < 0x80000000


def focus_gw2(user32, log):
    """Launcher-Fenster wiederherstellen und nach vorne holen (auch über andere Apps). Steht es schon vorn, passiert nichts
    (kein Alt-Tipp). -> True, wenn es ein Fenster gibt."""
    try:
        wins = _gw2_windows(user32)
        for hwnd in wins:
            fg = user32.GetForegroundWindow()
            if fg and (fg & 0xFFFFFFFF) == (hwnd & 0xFFFFFFFF):
                continue
            if user32.IsIconic(hwnd):
                user32.ShowWindow(hwnd, 9)  # SW_RESTORE
            user32.keybd_event(0x12, 0, 0, 0)  # Alt kurz tippen: umgeht die Foreground-Sperre
            user32.keybd_event(0x12, 0, 2, 0)
            user32.SetWindowPos(hwnd, -1, 0, 0, 0, 0, 0x0003)  # HWND_TOPMOST, NOMOVE|NOSIZE
            user32.SetWindowPos(hwnd, -2, 0, 0, 0, 0, 0x0003)  # HWND_NOTOPMOST
            fg_tid = user32.GetWindowThreadProcessId(fg, None) if fg else 0
            my_tid = ctypes.windll.kernel32.GetCurrentThreadId()
            if fg_tid and fg_tid != my_tid:
                user32.AttachThreadInput(my_tid, fg_tid, True)
            user32.SetForegroundWindow(hwnd)
            user32.BringWindowToTop(hwnd)
            if fg_tid and fg_tid != my_tid:
                user32.AttachThreadInput(my_tid, fg_tid, False)
            _own[0] = _tick()
        return bool(wins)
    except Exception as e:  # noqa: BLE001
        log(f"Fenster nach vorne holen fehlgeschlagen: {e!r}")
        return False


def load_template(path):
    import cv2
    t = cv2.imread(str(path), cv2.IMREAD_GRAYSCALE)
    if t is None:
        raise FileNotFoundError(path)
    return t


def find(screen, template):
    """Bester Treffer über mehrere Skalierungen -> (score, (x, y) Mitte)."""
    import cv2
    best = (0.0, None)
    for s in SCALES:
        t = cv2.resize(template, None, fx=s, fy=s, interpolation=cv2.INTER_AREA if s < 1 else cv2.INTER_CUBIC)
        if t.shape[0] > screen.shape[0] or t.shape[1] > screen.shape[1]:
            continue
        _, score, _, loc = cv2.minMaxLoc(cv2.matchTemplate(screen, t, cv2.TM_CCOEFF_NORMED))
        if score > best[0]:
            best = (score, (loc[0] + t.shape[1] // 2, loc[1] + t.shape[0] // 2))
    return best


def screenshot(user32):
    """Alle Monitore als Graubild + Offset der virtuellen Desktop-Ecke."""
    import cv2
    import numpy as np
    from PIL import ImageGrab
    img = ImageGrab.grab(all_screens=True)
    return cv2.cvtColor(np.array(img), cv2.COLOR_RGB2GRAY), user32.GetSystemMetrics(76), user32.GetSystemMetrics(77)


def scan(user32, templates):
    screen, ox, oy = screenshot(user32)
    out = {}
    for name, tpl in templates.items():
        score, pos = max((find(screen, t) for t in tpl), key=lambda m: m[0])
        out[name] = (score, None if pos is None else (pos[0] + ox, pos[1] + oy))
    return out


def click(user32, x, y, log=None):
    if not user32.SetCursorPos(int(x), int(y)):
        if log:
            log(f"SetCursorPos abgewiesen (Fehler {ctypes.get_last_error()}): ein Fenster mit Adminrechten im Vordergrund "
                "blockiert Eingaben normaler Programme (5 = Zugriff verweigert)")
        return False
    time.sleep(0.15)
    user32.mouse_event(0x0002, 0, 0, 0, 0)  # left down
    time.sleep(0.05)
    user32.mouse_event(0x0004, 0, 0, 0, 0)  # left up
    _own[0] = _tick()
    return True


def cursor_pos(user32):
    from ctypes import wintypes
    pt = wintypes.POINT()
    return (pt.x, pt.y) if user32.GetCursorPos(ctypes.byref(pt)) else None


def _same(a, b):
    """Maus (fast) an derselben Stelle? Unbekannte Position gilt als bewegt."""
    return a is not None and b is not None and abs(a[0] - b[0]) <= 3 and abs(a[1] - b[1]) <= 3


def _now():
    return time.time()


def _templates(cfg):
    """Je Knopf alle vorhandenen Vorlagen. .png geht vor .jpg; eine Sprache darf fehlen, ein ganzer Knopf nicht."""
    d = Path(cfg["images_dir"])
    out = {}
    for button, names in TEMPLATES.items():
        paths = [next((p for p in (d / f"{n}.png", d / f"{n}.jpg") if p.exists()), None) for n in names]
        out[button] = [load_template(p) for p in paths if p]
        if not out[button]:
            raise FileNotFoundError(d / f"{names[0]}.png")
    return out


def run_sequence(cfg, log):
    """-> "ok" | "already-running" | "timeout-login" | "click-failed" | Ergebnis von wait_play"""
    user32 = _user32()
    thr = cfg["threshold"]
    tpl = _templates(cfg)

    if gw2_running():
        log("Gw2-64.exe läuft bereits -> nichts zu tun")
        return "already-running"

    li = last_input(user32)   # alles bis jetzt (auch die PIN-Eingabe beim Entsperren) zählt nicht als Nutzer
    _own[0] = _tick() if li is None else li
    exe = Path(cfg["gw2_exe"])
    log(f"Starte {exe}")
    subprocess.Popen([str(exe)], cwd=str(exe.parent))
    time.sleep(3)

    # Phase 1: auf "Anmelden" ODER "Spielen" warten (bei Auto-Login kann Anmelden entfallen).
    # Das Fenster kommt beim Erscheinen und vor dem Klick nach vorn. Dazwischen nur, solange niemand am PC ist: nach einem Kaltstart
    # legen sich andere Programme darüber (steht es schon vorn, tut focus_gw2 nichts).
    deadline = _now() + cfg["login_timeout"]
    stage = None
    shown = False
    mouse = cursor_pos(user32)
    while _now() < deadline:
        if not shown or not user_active(user32, mouse):
            shown = focus_gw2(user32, log) or shown
        time.sleep(0.3)
        r = scan(user32, tpl)
        if r["login"][0] >= thr:
            focus_gw2(user32, log)
            log(f"Anmelden gefunden (score {r['login'][0]:.2f}) -> klicke")
            if click(user32, *r["login"][1], log=log):
                stage = "login"
                break
            log("Klick auf Anmelden nicht möglich -> neuer Versuch")
        elif r["play"][0] >= thr:
            log(f"Spielen schon sichtbar (score {r['play'][0]:.2f}) -> kein Login nötig")
            stage = "play"
            break
        time.sleep(POLL)
    if stage is None:
        log("TIMEOUT: weder Anmelden noch Spielen gefunden")
        return "timeout-login"

    time.sleep(SETTLE)

    # Phase 2: auf "Spielen" warten und klicken
    return wait_play(user32, cfg, log, tpl, stage)


def wait_play(user32, cfg, log, tpl, stage):
    """Phase 2. "Anmelden" wird höchstens zweimal geklickt, danach je 20 s Wartezeit. Das Fenster steht nach dem
    Klick schon vorn: kein focus_gw2, solange "Anmelden" sichtbar ist oder der Nutzer am PC ist (Maus oder Tastatur).
    -> "ok" | "timeout-play" | "closed" | "user-active" | "login-failed" | "click-failed" """
    thr = cfg["threshold"]
    clicks = 1 if stage == "login" else 0
    mouse = cursor_pos(user32)   # hier haben wir die Maus nach dem Klick zurückgelassen
    attempt_end = _now() + LOGIN_WAIT
    deadline = _now() + cfg["play_timeout"]
    login_visible = clicks > 0
    gone = 0
    while _now() < deadline:
        if not gw2_running():
            gone += 1
            if gone >= 2:   # einmal "nicht da" kann ein Fehlgriff der Prozessliste sein
                log("Gw2-64.exe wurde beendet -> Abbruch")
                return "closed"
            time.sleep(POLL)
            continue
        gone = 0
        active = user_active(user32, mouse)
        if not active and not login_visible:
            focus_gw2(user32, log)
        time.sleep(0.3)
        r = scan(user32, tpl)
        if r["play"][0] >= thr:
            log(f"Spielen gefunden (score {r['play'][0]:.2f}) -> klicke")
            if click(user32, *r["play"][1], log=log):
                return "ok"
            log("Klick auf Spielen nicht möglich -> Abbruch")
            return "click-failed"
        login_visible = stage == "login" and r["login"][0] >= thr
        if login_visible and _now() >= attempt_end:
            if clicks >= 2:
                log("Anmeldung fehlgeschlagen: Im Launcher ist kein Passwort gespeichert oder es wurde abgelehnt. "
                    "Melde dich einmal im Launcher selbst an (Passwort speichern lassen).")
                return "login-failed"
            if active:
                log("Nutzer ist am PC (Maus oder Tastatur) -> kein weiterer Klick auf Anmelden")
                return "user-active"
            log("Anmelden noch sichtbar -> klicke noch einmal")
            if not click(user32, *r["login"][1], log=log):
                return "click-failed"
            clicks += 1
            mouse = cursor_pos(user32)
            attempt_end = _now() + LOGIN_WAIT
        time.sleep(POLL)
    log("TIMEOUT: Spielen nicht gefunden")
    return "timeout-play"


def child_start(ctx):
    res = run_sequence(ctx.cfg, ctx.log)
    ctx.log(f"Ergebnis: {res}")
    return res in ("ok", "already-running")


def child_check(ctx):
    """Diagnose: loggt die Match-Scores des aktuellen Bildschirms, klickt nichts."""
    for name, (score, pos) in scan(_user32(), _templates(ctx.cfg)).items():
        ctx.log(f"{name}: score={score:.3f} pos={pos} {'<- würde klicken' if score >= ctx.cfg['threshold'] else ''}")
    return True


def child_diag(ctx):
    """Diagnose (klickt nichts): Rechte, Fenster-Station/Desktop, Cursor, Vordergrund, Job, GW2-Fenster."""
    from ctypes import wintypes
    u, k, a = _user32(), ctypes.windll.kernel32, ctypes.windll.advapi32
    log = ctx.log
    k.GetCurrentProcess.restype = wintypes.HANDLE
    k.GetCurrentThreadId.restype = wintypes.DWORD
    u.GetThreadDesktop.argtypes = [wintypes.DWORD]
    u.GetThreadDesktop.restype = wintypes.HANDLE
    u.GetProcessWindowStation.restype = wintypes.HANDLE
    u.GetForegroundWindow.restype = wintypes.HWND
    u.GetUserObjectInformationW.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]

    def name(h):
        buf, n = ctypes.create_unicode_buffer(256), wintypes.DWORD()
        return buf.value if u.GetUserObjectInformationW(h, 2, buf, ctypes.sizeof(buf), ctypes.byref(n)) else f"<Fehler {ctypes.GetLastError()}>"

    log(f"Fensterstation='{name(u.GetProcessWindowStation())}', Desktop='{name(u.GetThreadDesktop(k.GetCurrentThreadId()))}'")

    tok, n = wintypes.HANDLE(), wintypes.DWORD()
    a.OpenProcessToken.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)]
    a.GetTokenInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    if a.OpenProcessToken(k.GetCurrentProcess(), 0x8, ctypes.byref(tok)):
        for label, cls in (("Elevation (1=erhöht)", 20), ("Elevation-Typ (1=Standard 2=voll 3=eingeschränkt)", 18)):
            v = wintypes.DWORD()
            a.GetTokenInformation(tok, cls, ctypes.byref(v), ctypes.sizeof(v), ctypes.byref(n))
            log(f"{label}: {v.value}")
        buf = ctypes.create_string_buffer(256)
        if a.GetTokenInformation(tok, 25, buf, 256, ctypes.byref(n)):  # TokenIntegrityLevel
            a.GetSidSubAuthorityCount.argtypes = [ctypes.c_void_p]
            a.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
            a.GetSidSubAuthority.argtypes = [ctypes.c_void_p, wintypes.DWORD]
            a.GetSidSubAuthority.restype = ctypes.POINTER(wintypes.DWORD)
            sid = ctypes.c_void_p.from_buffer(buf).value
            rid = a.GetSidSubAuthority(sid, a.GetSidSubAuthorityCount(sid).contents.value - 1).contents.value
            log(f"Integritätsstufe: 0x{rid:X} (0x2000=mittel, 0x3000=hoch, 0x4000=System)")
    injob = wintypes.BOOL()
    k.IsProcessInJob.argtypes = [wintypes.HANDLE, wintypes.HANDLE, ctypes.POINTER(wintypes.BOOL)]
    k.IsProcessInJob(k.GetCurrentProcess(), None, ctypes.byref(injob))
    log(f"Prozess in einem Job-Objekt: {bool(injob.value)}")

    pt = wintypes.POINT()
    u.GetCursorPos(ctypes.byref(pt))
    x0, y0 = pt.x, pt.y
    ok = u.SetCursorPos(x0 + 7, y0 + 7)
    u.GetCursorPos(ctypes.byref(pt))
    log(f"SetCursorPos: Rückgabe={ok}, Fehler={ctypes.get_last_error()}, Cursor {x0},{y0} -> {pt.x},{pt.y}")
    u.SetCursorPos(x0, y0)

    fg = u.GetForegroundWindow()
    title = ctypes.create_unicode_buffer(256)
    if fg:
        u.GetWindowTextW(fg, title, 256)
    log(f"Vordergrundfenster: '{title.value}'")
    wins = _gw2_windows(u)
    log(f"GW2-Fenster gefunden: {len(wins)}")
    for h in wins:
        rc = wintypes.RECT()
        u.GetWindowRect(h, ctypes.byref(rc))
        t = ctypes.create_unicode_buffer(256)
        u.GetWindowTextW(h, t, 256)
        log(f"  '{t.value}' sichtbar={bool(u.IsWindowVisible(h))} minimiert={bool(u.IsIconic(h))} Rect=({rc.left},{rc.top},{rc.right},{rc.bottom})")
    focus_gw2(u, log)
    time.sleep(0.5)
    fg2 = u.GetForegroundWindow()
    t2 = ctypes.create_unicode_buffer(256)
    if fg2:
        u.GetWindowTextW(fg2, t2, 256)
    log(f"Vordergrund nach focus_gw2: '{t2.value}'")
    return True


def status(ctx):
    return {"running": gw2_running()}


ADDON = {
    "name": "gw2",
    "defaults": DEFAULTS,
    "actions": {"start": {"auth": "token", "context": "user", "child": "start"},
                "diag": {"auth": "token", "context": "user", "child": "diag"}},   # klickt nichts, loggt Rechte/Desktop/Cursor
    "children": {"start": child_start, "check": child_check, "diag": child_diag},
    "status": status,
}
