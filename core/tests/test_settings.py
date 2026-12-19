"""Tests des Einstellungsfensters: startet die echte Poltergeist.exe mit --settings --data <Temp> und steuert das eigene Kindfenster
per Fensternachrichten (keine Tasten- oder Mausereignisse im System). Die Firewall wird mit --data nie angefasst.
Vorher bauen: core\\build-native.ps1. Nicht gleichzeitig mit test_native laufen lassen (beide nutzen den Add-on-Ordner neben der exe).
Aufruf (im Ordner core/):  py -m unittest tests.test_settings
Die Oberfläche ist je nach Windows-Sprache deutsch oder englisch: Die Tests nageln sie auf Deutsch fest (POLTERGEIST_LANG=de, gilt nur mit --data);
die englischen Tests setzen POLTERGEIST_LANG=en selbst."""
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest
from ctypes import wintypes
from pathlib import Path

os.environ["POLTERGEIST_LANG"] = "de"
EXE = Path(os.environ["USERPROFILE"]) / "poltergeist-build" / "native" / "Poltergeist.exe"
W, L, WP = wintypes.HWND, wintypes.LPARAM, wintypes.WPARAM
u = ctypes.WinDLL("user32", use_last_error=True)
ENUM = ctypes.WINFUNCTYPE(wintypes.BOOL, W, L)
u.EnumWindows.argtypes = [ENUM, L]
u.EnumChildWindows.argtypes = [W, ENUM, L]
u.GetWindowThreadProcessId.argtypes = [W, ctypes.POINTER(wintypes.DWORD)]
u.GetClassNameW.argtypes = [W, wintypes.LPWSTR, ctypes.c_int]
u.GetDlgCtrlID.argtypes = [W]
u.IsWindowEnabled.argtypes = u.IsWindowVisible.argtypes = [W]
u.SendMessageW.argtypes = [W, wintypes.UINT, WP, ctypes.c_void_p]
u.SendMessageW.restype = ctypes.c_ssize_t
u.PostMessageW.argtypes = [W, wintypes.UINT, WP, L]
u.GetWindowRect.argtypes = [W, ctypes.POINTER(wintypes.RECT)]
u.GetClientRect.argtypes = [W, ctypes.POINTER(wintypes.RECT)]
u.ClientToScreen.argtypes = [W, ctypes.POINTER(wintypes.POINT)]
u.GetScrollInfo.argtypes = [W, ctypes.c_int, ctypes.c_void_p]
u.FindWindowExW.argtypes = [W, W, wintypes.LPCWSTR, wintypes.LPCWSTR]
u.FindWindowExW.restype = W
u.SystemParametersInfoW.argtypes = [wintypes.UINT, wintypes.UINT, ctypes.c_void_p, wintypes.UINT]
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.CreateFileW.restype = wintypes.HANDLE
k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
k.CloseHandle.argtypes = [wintypes.HANDLE]
INVALID = wintypes.HANDLE(-1).value
WM_SETTEXT, WM_GETTEXT, WM_GETTEXTLENGTH, WM_COMMAND, WM_KEYDOWN, WM_MOUSEWHEEL = 0x0C, 0x0D, 0x0E, 0x111, 0x100, 0x20A
WM_LBUTTONDOWN, WM_LBUTTONUP = 0x201, 0x202
BM_GETCHECK, BM_CLICK = 0xF0, 0xF5
IDOK, IDCANCEL, IDYES, IDNO, VK_RETURN, VK_ESCAPE, VK_TAB = 1, 2, 6, 7, 13, 27, 9
IP, OPEN = 100, 101
UPD_ON, UPD_EVERY, UPD_LAST = 102, 103, 104
CB_GETCOUNT, CB_GETCURSEL, CB_SETCURSEL = 0x146, 0x147, 0x14E
VERSION = re.search(r'APP_VERSION "([^"]+)"', (Path(__file__).parent.parent / "native" / "version.h").read_text()).group(1)


def box(i, j=0):   # Kästchen (j=0) bzw. Feld j (1, 2, ...) des i-ten Add-ons (alphabetisch)
    return 1000 + 100 * i + j


def rect(h):
    r = wintypes.RECT()
    u.GetWindowRect(h, ctypes.byref(r))
    return r


def text(h):
    n = u.SendMessageW(h, WM_GETTEXTLENGTH, 0, None)
    b = ctypes.create_unicode_buffer(n + 1)
    u.SendMessageW(h, WM_GETTEXT, n + 1, ctypes.cast(b, ctypes.c_void_p))
    return b.value


def set_text(h, s):
    u.SendMessageW(h, WM_SETTEXT, 0, ctypes.cast(ctypes.create_unicode_buffer(s), ctypes.c_void_p))


class SInfo(ctypes.Structure):
    _fields_ = [("cb", wintypes.UINT), ("mask", wintypes.UINT), ("min", ctypes.c_int), ("max", ctypes.c_int),
                ("page", wintypes.UINT), ("pos", ctypes.c_int), ("track", ctypes.c_int)]


class GuiInfo(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("flags", wintypes.DWORD), ("active", W), ("focus", W), ("capture", W), ("menu", W),
                ("move", W), ("caret", W), ("rc", wintypes.RECT)]


def tid_of(w):
    return u.GetWindowThreadProcessId(w, None)


def focus_of(tid):
    g = GuiInfo(cb=ctypes.sizeof(GuiInfo))
    ctypes.windll.user32.GetGUIThreadInfo(tid, ctypes.byref(g))
    return g.focus


def top_windows(pid):
    found = []

    @ENUM
    def each(w, _):
        p, c = wintypes.DWORD(), ctypes.create_unicode_buffer(64)
        u.GetWindowThreadProcessId(w, ctypes.byref(p))
        u.GetClassNameW(w, c, 64)
        if p.value == pid:
            found.append((w, c.value))
        return True
    u.EnumWindows(each, 0)
    return found


def children(w):
    found = {}

    @ENUM
    def each(c, _):
        i = u.GetDlgCtrlID(c)
        if i:
            found[i] = c
        return True
    u.EnumChildWindows(w, each, 0)
    return found


def manifest(title, defaults, settings=(), **more):
    return {"title": title, "exe": "x.exe", "defaults": {"enabled": False, **defaults}, "settings": list(settings), "actions": {}, **more}


# Add-ons alphabetisch: aaa, bbb, ccc. Die Felder sind so angelegt wie in den echten Manifesten (unlock, power, gw2).
ADDONS = {
    "aaa": manifest("Erstes", {"an": True, "text": "x", "num": 5, "dez": 0.5, "datei": "C:\\a.exe", "versteckt": "v"}, [
        {"key": "an", "label": "Schalter"}, {"key": "text", "label": "Text"}, {"key": "num", "label": "Ganzzahl", "min": 1, "max": 9},
        {"key": "dez", "label": "Dezimal", "min": 0, "max": 1}, {"key": "datei", "label": "Datei", "type": "file"},
        {"key": "gibtsnicht", "label": "Gibt es nicht"}]),
    "bbb": manifest("Sperre", {"pin_file": "PINDATEI"}, setup="Hinterlegen…", setup_file="pin_file"),
    "ccc": manifest("Anderes", {"zahl": 3}),
}


def config():
    return {"host": "127.0.0.1", "port": 8798, "token": "T0ken-XYZ", "secret": "S3cret-XYZ", "ha_ip": "192.168.1.10", "nonce_ttl": 30,
            "aliases": {"/unlock": "/unlock/unlock"}, "eigenes": 0.5, "unbekannt": [1, {"a": 2}],
            "plugins": {"aaa": {"enabled": True, "an": True, "text": "x", "num": 5, "dez": 0.5, "datei": "C:\\a.exe", "versteckt": "v", "frei": [1]},
                        "bbb": {"enabled": False, "pin_file": "PINDATEI"}, "ccc": {"enabled": False, "zahl": 3},
                        "weg": {"enabled": True, "foo": 1}}}


g = ctypes.WinDLL("gdi32", use_last_error=True)
u.GetDC.restype = wintypes.HDC
u.GetDC.argtypes = [W]
u.ReleaseDC.argtypes = [W, wintypes.HDC]
u.DrawTextW.argtypes = [wintypes.HDC, wintypes.LPCWSTR, ctypes.c_int, ctypes.POINTER(wintypes.RECT), wintypes.UINT]
u.GetWindowLongW.argtypes = [W, ctypes.c_int]
u.GetWindowTextLengthW.argtypes = [W]
u.GetDpiForSystem.restype = wintypes.UINT
u.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
u.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
g.SelectObject.restype = ctypes.c_void_p
g.SelectObject.argtypes = [wintypes.HDC, ctypes.c_void_p]
WM_GETFONT = 0x31
g.GetObjectW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
g.CreateFontIndirectW.restype = ctypes.c_void_p
g.CreateFontIndirectW.argtypes = [ctypes.c_void_p]
g.DeleteObject.argtypes = [ctypes.c_void_p]


class LogFont(ctypes.Structure):
    _fields_ = [(n, ctypes.c_long) for n in ("height", "width", "escapement", "orientation", "weight")] + \
               [(n, ctypes.c_byte) for n in ("italic", "underline", "strike", "charset", "out", "clip", "quality", "pitch")] + [("face", ctypes.c_wchar * 32)]


def all_children(w):
    found = []

    @ENUM
    def each(c, _):
        found.append(c)
        return True
    u.EnumChildWindows(w, each, 0)
    return found


def overflows(w):
    """Texte, die nicht in ihr Feld passen: (Text, Breite des Felds, Höhe des Felds, Breite des Texts, Höhe des Texts).
    Gemessen mit der Schrift des Steuerelements: Beschriftungen und Kästchen brechen um, Knöpfe und Kästchen nur, wenn eine Zeile nicht reicht."""
    old = u.SetThreadDpiAwarenessContext(ctypes.c_void_p(-2))   # wie die exe (System-DPI): sonst liefert Windows umgerechnete Größen
    cls_w = ctypes.create_unicode_buffer(64)
    u.GetClassNameW(w, cls_w, 64)
    settings = cls_w.value == "Poltergeist.Settings"   # dort sind Kästchen Schalter über die ganze Zeile (Text darf umbrechen)
    bad = []
    for c in all_children(w):
        cls = ctypes.create_unicode_buffer(32)
        u.GetClassNameW(c, cls, 32)
        t = text(c)
        if cls.value not in ("Static", "Button") or not t:
            continue
        style, r = u.GetWindowLongW(c, -16), wintypes.RECT()
        u.GetClientRect(c, ctypes.byref(r))
        kind = style & 0xF if cls.value == "Button" else None
        check = kind in (2, 3, 4, 5, 6, 9)   # Kästchen und Auswahlpunkte: links ein Symbol
        dpi = u.GetDpiForSystem()
        avail = r.right - (20 * dpi // 96 if check else 0) - (12 * dpi // 96 if kind is not None and not check else 0)   # Platz für Symbol bzw. Rand
        if settings and check:   # Schalter: rechts Fokusabstand, Schalter, An/Aus und drei Abstände (94 Pixel bei 96 dpi)
            avail = r.right - 94 * dpi // 96
        rc = wintypes.RECT(0, 0, avail, 0)
        hdc = u.GetDC(c)
        lf = LogFont()   # die Schrift gehört dem anderen Prozess: Beschreibung lesen und nachbauen
        g.GetObjectW(u.SendMessageW(c, WM_GETFONT, 0, None), ctypes.sizeof(lf), ctypes.byref(lf))
        font = g.CreateFontIndirectW(ctypes.byref(lf))
        prev = g.SelectObject(hdc, font)
        single = kind is not None and not (settings and check)
        u.DrawTextW(hdc, t, -1, ctypes.byref(rc), 0x400 | 0x800 | (0x20 if single else 0x10))   # CALCRECT, NOPREFIX, SINGLELINE bzw. WORDBREAK
        g.SelectObject(hdc, prev)
        g.DeleteObject(font)
        u.ReleaseDC(c, hdc)
        if rc.right > avail or rc.bottom > r.bottom:
            bad.append((t, avail, r.bottom, rc.right, rc.bottom))
    u.SetThreadDpiAwarenessContext(old)
    return bad


@unittest.skipUnless(EXE.exists(), "Poltergeist.exe nicht gebaut")
class Settings(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        # Die exe läuft am Build-Ort (dort gilt die Ausnahme im Virenschutz); der Add-on-Ordner liegt daneben.
        self.addons, self.data, self.cfg = EXE.parent / "addons", self.dir / "data", self.dir / "data" / "config.json"
        shutil.rmtree(self.addons, ignore_errors=True)
        self.addCleanup(shutil.rmtree, self.addons, ignore_errors=True)
        self.data.mkdir()
        self.pin = self.dir / "pin.bin"
        for n, m in ADDONS.items():
            self.write_addon(n, json.loads(json.dumps(m).replace("PINDATEI", str(self.pin).replace("\\", "\\\\"))))
        self.orig = json.loads(json.dumps(config()).replace("PINDATEI", str(self.pin).replace("\\", "\\\\")))
        self.save_config(self.orig)

    def write_addon(self, name, m):
        (self.addons / name).mkdir(parents=True, exist_ok=True)
        (self.addons / name / "addon.json").write_text(json.dumps(m), encoding="utf-8")

    def save_config(self, c):
        self.cfg.write_text(json.dumps(c), encoding="utf-8")

    def read(self):
        return json.loads(self.cfg.read_text(encoding="utf-8"))

    def launch(self, wait_window=True, data=None, lang="de"):
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)   # ohne Aktivierung
        p = subprocess.Popen([str(EXE), "--settings", "--data", str(data or self.data)], startupinfo=si, env={**os.environ, "POLTERGEIST_LANG": lang})
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        if not wait_window:
            return p, None
        for _ in range(100):
            for w, c in top_windows(p.pid):
                if c == "Poltergeist.Settings" and u.IsWindowVisible(w) and IDCANCEL in children(w) and focus_of(tid_of(w)):   # erst mit Fokus ist es bedienbar
                    return p, w
            time.sleep(0.1)
        self.fail("kein Fenster")

    def wait_for(self, f, seconds=8):
        end = time.time() + seconds
        while time.time() < end:
            if f():
                return True
            time.sleep(0.05)
        return False

    def exits(self, p, code=0):
        try:
            self.assertEqual(p.wait(5), code)
        except subprocess.TimeoutExpired:   # was hält den Prozess auf?
            self.fail("läuft noch: " + repr([(c, [text(h) for h in children(w).values()][:4]) for w, c in top_windows(p.pid)
                                             if c in ("#32770", "Poltergeist.Settings")]))

    def msgbox(self, p):   # offenes Meldungsfenster des Kindprozesses: (Fenster, Text)
        found = []
        self.assertTrue(self.wait_for(lambda: found.extend(w for w, c in top_windows(p.pid) if c == "#32770") or found), "keine Meldung")
        w = found[0]
        t = []   # der Text entsteht kurz nach dem Fenster
        self.assertTrue(self.wait_for(lambda: t.extend(filter(None, (text(c) for i, c in children(w).items() if i == 0xFFFF))) or t), "Meldung ohne Text")
        return w, t[0]

    def close_box(self, w, button=IDCANCEL):   # der einzige Knopf einer OK-Meldung hat die Kennung IDCANCEL
        self.assertTrue(self.wait_for(lambda: button in children(w)))
        u.PostMessageW(children(w)[button], BM_CLICK, 0, 0)

    def click(self, w, i):
        u.PostMessageW(children(w)[i], BM_CLICK, 0, 0)

    def save(self, w):
        u.PostMessageW(w, WM_COMMAND, IDOK, 0)

    def checked(self, w, i):
        return u.SendMessageW(children(w)[i], BM_GETCHECK, 0, None) == 1

    # ---------------------------------------------------------------- Anzeige
    def test_zeigt_die_werte_und_nie_token_oder_secret(self):
        p, w = self.launch()
        c = children(w)
        self.assertEqual(text(c[IP]), "192.168.1.10")
        self.assertEqual([self.checked(w, box(i)) for i in range(3)], [True, False, False])
        self.assertEqual((self.checked(w, box(0, 1)), text(c[box(0, 2)]), text(c[box(0, 3)]), text(c[box(0, 4)]), text(c[box(0, 5)])),
                         (True, "x", "5", "0.5", "C:\\a.exe"))
        self.assertNotIn(box(0, 6), c)   # Eintrag ohne Schlüssel in "defaults" fehlt
        self.assertEqual(text(c[box(0)]), "Erstes")
        self.assertIn(box(0, 5) + 50, c)   # "Durchsuchen…" nur beim Typ "file"
        self.assertNotIn(box(0, 3) + 50, c)
        self.assertEqual(text(c[box(0, 5) + 50]), "Durchsuchen…")
        self.assertEqual(text(c[box(2)]), "Anderes")
        self.assertFalse(any(i for i in c if box(2, 1) <= i < box(2, 50)))   # nicht gelistete Einstellungen fehlen
        for t in [text(h) for h in self.statics(w)] + [text(w)]:   # alle Unterfenster (auch Beschriftungen ohne Kennung) und der Titel
            self.assertNotIn("T0ken-XYZ", t)
            self.assertNotIn("S3cret-XYZ", t)
        self.assertEqual(self.read(), self.orig)   # Öffnen verändert nichts
        self.assertIsNone(p.poll())

    def test_speichern_ohne_aenderung_schreibt_nicht(self):
        before = self.cfg.read_bytes()
        os.utime(self.cfg, (1, 1))
        p, w = self.launch()
        self.save(w)
        self.exits(p)
        self.assertEqual(self.cfg.read_bytes(), before)
        self.assertEqual(self.cfg.stat().st_mtime, 1)

    def test_setup_datei_fehlt_dann_ist_das_kaestchen_aus(self):
        p, w = self.launch()
        c = children(w)
        self.assertFalse(u.IsWindowEnabled(c[box(1)]))
        self.assertEqual(text(c[box(1)]), "Sperre (erst über das Tray einrichten)")
        self.assertTrue(u.IsWindowEnabled(c[box(0)]))
        self.save(w)
        self.exits(p)
        self.pin.write_bytes(b"x")   # Datei ist da: normales Kästchen
        p, w = self.launch()
        self.assertTrue(u.IsWindowEnabled(children(w)[box(1)]))
        self.assertEqual(text(children(w)[box(1)]), "Sperre")
        self.click(w, box(1))
        self.save(w)
        self.exits(p)
        self.assertTrue(self.read()["plugins"]["bbb"]["enabled"])

    # ---------------------------------------------------------------- Speichern
    def test_nur_geaenderte_werte_werden_gespeichert(self):
        p, w = self.launch()
        c = children(w)
        self.click(w, box(2))                 # ccc einschalten
        self.click(w, box(0, 1))              # Schalter aus
        set_text(c[box(0, 3)], " 007 ")       # wird 7 (kein "007", keine Zeichenkette)
        set_text(c[box(0, 4)], "0,25")        # Dezimalzahl, Komma erlaubt
        set_text(c[box(0, 2)], "ä ö \"q\"")
        set_text(c[box(0, 5)], "C:\\Spiel\\Gw2-64.exe")
        self.save(w)
        self.exits(p)
        raw = self.cfg.read_text(encoding="utf-8")
        self.assertIn('"num": 7,', raw)
        self.assertIn('"dez": 0.25', raw)
        want = json.loads(json.dumps(self.orig))
        want["plugins"]["ccc"]["enabled"] = True
        want["plugins"]["aaa"].update(an=False, num=7, dez=0.25, text='ä ö "q"', datei="C:\\Spiel\\Gw2-64.exe")
        got = self.read()
        self.assertEqual(got, want)
        self.assertEqual(list(got), list(self.orig))                                   # Reihenfolge der Schlüssel
        self.assertEqual({k: list(v) for k, v in got["plugins"].items()}, {k: list(v) for k, v in self.orig["plugins"].items()})
        self.assertIsInstance(got["plugins"]["aaa"]["num"], int)
        self.assertEqual((got["token"], got["secret"]), ("T0ken-XYZ", "S3cret-XYZ"))

    def test_parallele_aenderung_bleibt_erhalten(self):
        p, w = self.launch()
        c = self.read()   # der Host füllt Standardwerte, die Einrichtung schaltet ein, jemand ändert den Text von Hand
        c["token"] = "neu"
        c["plugins"]["bbb"]["enabled"] = True
        c["plugins"]["aaa"]["text"] = "extern"
        c["plugins"]["aaa"]["num"] = 8
        c["plugins"]["neu"] = {"enabled": True}
        c["spaeter"] = 1
        self.save_config(c)
        set_text(children(w)[box(0, 4)], "0.75")   # nur dies ändert der Nutzer
        self.save(w)
        self.exits(p)
        c["plugins"]["aaa"]["dez"] = 0.75
        self.assertEqual(self.read(), c)

    def test_umgebende_anfuehrungszeichen_beim_dateipfad_fallen_weg(self):
        p, w = self.launch()
        set_text(children(w)[box(0, 5)], '  "C:\\Spiel mit Leerzeichen\\Gw2-64.exe" ')   # "Als Pfad kopieren"
        set_text(children(w)[box(0, 2)], '"bleibt"')   # nur Dateifelder
        self.save(w)
        self.exits(p)
        got = self.read()["plugins"]["aaa"]
        self.assertEqual((got["datei"], got["text"]), ("C:\\Spiel mit Leerzeichen\\Gw2-64.exe", '"bleibt"'))

    def test_unberuehrter_alter_wert_ausser_grenzen_blockiert_nicht(self):
        c = self.read()
        c["plugins"]["aaa"]["num"] = 50      # von Hand gesetzt, erlaubt wäre 1 bis 9
        c["plugins"]["aaa"]["dez"] = 7.5
        c["ha_ip"] = "kein.IP"
        self.save_config(c)
        p, w = self.launch()
        set_text(children(w)[box(0, 2)], "neu")
        self.save(w)
        self.exits(p)
        c["plugins"]["aaa"]["text"] = "neu"
        self.assertEqual(self.read(), c)

    def test_addon_ohne_defaults_hat_sein_kaestchen(self):
        self.write_addon("zzz", {"title": "Ohne Vorgaben", "exe": "x.exe", "actions": {}})
        p, w = self.launch()
        c = children(w)
        self.assertEqual((text(c[box(3)]), self.checked(w, box(3))), ("Ohne Vorgaben", True))   # "enabled" ergänzt der Host mit true
        self.click(w, box(3))
        self.save(w)
        self.exits(p)
        self.assertFalse(self.read()["plugins"]["zzz"]["enabled"])

    def hold_lock(self):   # wie ein anderes Programm, das gerade config.json ändert
        h = k.CreateFileW(str(self.data / "config.lock"), 0x40010000, 0, None, 4, 0x04000000, None)
        self.assertNotEqual(h, INVALID)
        self.addCleanup(lambda: k.CloseHandle(h) if h else None)
        return h

    def test_parallele_aenderung_unter_gehaltener_sperre(self):
        p, w = self.launch()
        h = self.hold_lock()
        c = self.read()
        c["plugins"]["bbb"]["enabled"] = True
        c["spaeter"] = 1
        self.save_config(c)
        set_text(children(w)[box(0, 2)], "ich")
        self.save(w)
        time.sleep(1)
        self.assertIsNone(p.poll())                                  # wartet auf die Sperre
        self.assertEqual(self.read(), c)                             # und schreibt solange nichts
        c["token"] = "noch-neuer"                                    # der andere schreibt weiter, bevor er loslässt
        self.save_config(c)
        k.CloseHandle(h)
        self.exits(p)
        c["plugins"]["aaa"]["text"] = "ich"
        self.assertEqual(self.read(), c)
        self.assertFalse((self.data / "config.lock").exists())

    def test_sperre_bleibt_belegt_dann_meldung_und_nichts_geschrieben(self):
        p, w = self.launch()
        self.hold_lock()
        set_text(children(w)[box(0, 2)], "ich")
        before = self.cfg.read_bytes()
        self.save(w)
        m, t = self.msgbox(p)   # nach etwa 5 s
        self.assertIn("geändert", t)
        self.close_box(m)
        self.assertTrue(self.wait_for(lambda: not [x for x, c in top_windows(p.pid) if c == "#32770"]))
        self.assertIsNone(p.poll())
        self.assertEqual(self.cfg.read_bytes(), before)

    def test_schreibfehler_meldung_fenster_bleibt_datei_unveraendert(self):
        p, w = self.launch()
        before = self.cfg.read_bytes()
        h = k.CreateFileW(str(self.cfg), 0x80000000, 1, None, 3, 0, None)   # nur lesen, nur Mitlesen erlaubt: Ersetzen und Schreiben scheitern
        self.assertNotEqual(h, INVALID)
        try:
            set_text(children(w)[box(0, 2)], "ich")
            self.save(w)
            m, t = self.msgbox(p)
            self.assertIn("nicht gespeichert", t)
            self.close_box(m)
            self.assertTrue(self.wait_for(lambda: not [x for x, c in top_windows(p.pid) if c == "#32770"]))
            self.assertIsNone(p.poll())
            self.assertEqual(self.cfg.read_bytes(), before)
        finally:
            k.CloseHandle(h)
        self.save(w)   # das Fenster ist noch bedienbar: jetzt klappt es
        self.exits(p)
        self.assertEqual(self.read()["plugins"]["aaa"]["text"], "ich")

    def test_ip_aenderung_wird_mit_data_gespeichert(self):
        p, w = self.launch()
        set_text(children(w)[IP], "10.0.0.5")
        self.save(w)
        self.exits(p)
        want = json.loads(json.dumps(self.orig))
        want["ha_ip"] = "10.0.0.5"
        self.assertEqual(self.read(), want)

    # ---------------------------------------------------------------- Updates
    def upd_state(self, w):   # (Schalter an, Auswahl, Auswahl bedienbar)
        c = children(w)
        return self.checked(w, UPD_ON), u.SendMessageW(c[UPD_EVERY], CB_GETCURSEL, 0, None), bool(u.IsWindowEnabled(c[UPD_EVERY]))

    def test_update_suche_laedt_die_werte_und_ungueltiges_gilt_als_taeglich(self):
        for value, want in ((None, (True, 0, True)), ("daily", (True, 0, True)), ("weekly", (True, 1, True)), ("off", (False, 0, False)),
                            ("nie", (True, 0, True)), ("OFF", (True, 0, True)), (5, (True, 0, True))):
            c = dict(self.orig) if value is None else {**self.orig, "update_check": value}
            self.save_config(c)
            p, w = self.launch()
            self.assertEqual(self.upd_state(w), want, value)
            self.assertEqual(text(children(w)[UPD_ON]), "Automatisch nach Updates suchen")
            self.assertEqual(text(children(w)[UPD_EVERY]), "Wöchentlich" if want[1] else "Täglich")
            self.save(w)   # nichts geändert: auch ein ungültiger Wert bleibt stehen
            self.exits(p)
            self.assertEqual(self.read(), c, value)

    def test_update_suche_wird_gespeichert(self):
        p, w = self.launch()
        u.SendMessageW(children(w)[UPD_EVERY], CB_SETCURSEL, 1, None)
        self.save(w)
        self.exits(p)
        self.assertEqual(self.read(), {**self.orig, "update_check": "weekly"})
        p, w = self.launch()
        self.click(w, UPD_ON)
        self.assertTrue(self.wait_for(lambda: self.upd_state(w) == (False, 1, False)))   # Auswahl ausgegraut
        self.click(w, UPD_ON)
        self.assertTrue(self.wait_for(lambda: self.upd_state(w) == (True, 1, True)))
        self.click(w, UPD_ON)
        self.assertTrue(self.wait_for(lambda: not self.checked(w, UPD_ON)))
        self.save(w)
        self.exits(p)
        self.assertEqual(self.read()["update_check"], "off")
        p, w = self.launch()
        self.click(w, UPD_ON)
        self.assertTrue(self.wait_for(lambda: self.checked(w, UPD_ON)))
        self.save(w)
        self.exits(p)
        self.assertEqual(self.read()["update_check"], "daily")

    def test_update_suche_zeigt_die_letzte_suche(self):
        f = self.data / "update-check.json"
        for content, start, end in ((None, "Noch nie gesucht", "gesucht"), ("{kaputt", "Noch nie gesucht", "gesucht"),
                                    ({"checked": 1790000000, "error": ""}, "Zuletzt gesucht: ", ""),
                                    ({"checked": 1790000000, "error": "network"}, "Zuletzt gesucht: ", ", fehlgeschlagen")):
            if content is not None:
                f.write_text(content if isinstance(content, str) else json.dumps(content), encoding="utf-8")
            p, w = self.launch()
            t = text(children(w)[UPD_LAST])
            self.assertTrue(t.startswith(start) and t.endswith(end), t)
            if isinstance(content, dict):
                self.assertIn("2026", t)
                self.assertEqual("fehlgeschlagen" in t, bool(content["error"]), t)
            self.save(w)
            self.exits(p)

    def test_update_suche_englisch_und_nichts_abgeschnitten(self):
        (self.data / "update-check.json").write_text(json.dumps({"checked": 1798758000, "error": "network"}), encoding="utf-8")   # langes Datum
        for lang, label, every, start in (("de", "Automatisch nach Updates suchen", "Täglich", "Zuletzt gesucht: "),
                                          ("en", "Check for updates automatically", "Daily", "Last checked: ")):
            p, w = self.launch(lang=lang)
            c = children(w)
            self.assertEqual((text(c[UPD_ON]), text(c[UPD_EVERY])), (label, every))
            self.assertTrue(text(c[UPD_LAST]).startswith(start), text(c[UPD_LAST]))
            self.assertEqual(overflows(w), [], lang)
            self.save(w)
            self.exits(p)

    # ---------------------------------------------------------------- Fehler
    def test_ungueltige_eingaben_speichern_nichts(self):
        p, w = self.launch()
        c = children(w)
        before = self.cfg.read_bytes()
        cases = [(IP, ["", "abc", "http://192.168.1.1", "192.168.1", "300.1.1.1", "1.2.3.4:80"], "IP-Adresse"),
                 (box(0, 3), ["", "abc", "0", "10", "1.5", "-", "1e1", "99999999999999999"], "„Ganzzahl“"),
                 (box(0, 4), ["x", "1.5", "-0.1", "0.", ".5"], "„Dezimal“")]
        for i, values, expected in cases:
            ok = text(c[i])
            for v in values:
                set_text(c[i], v)
                set_text(c[box(0, 2)], "geändert")   # soll auch nicht gespeichert werden
                self.save(w)
                m, t = self.msgbox(p)
                self.assertIn(expected, t, v)
                self.close_box(m)
                self.assertTrue(self.wait_for(lambda: not [x for x, k in top_windows(p.pid) if k == "#32770"]))
                self.assertEqual(self.cfg.read_bytes(), before, v)
                self.assertIsNone(p.poll(), v)
                self.assertTrue(self.wait_for(lambda: focus_of(tid_of(w)) == c[i]), v)   # Fokus im Feld
            set_text(c[i], ok)
        self.assertIn("1 bis 9", self.msgbox_text_for(p, w, box(0, 3), "10"))

    def msgbox_text_for(self, p, w, i, v):
        set_text(children(w)[i], v)
        self.save(w)
        m, t = self.msgbox(p)
        self.close_box(m)
        return t

    def test_kaputte_config_beim_oeffnen(self):
        self.cfg.write_text("{kaputt")
        p, _ = self.launch(wait_window=False)
        m, t = self.msgbox(p)
        self.assertIn("beschädigt", t)
        self.assertFalse([w for w, c in top_windows(p.pid) if c == "Poltergeist.Settings"])
        self.close_box(m, IDNO)
        self.exits(p, 1)
        self.assertEqual(self.cfg.read_text(), "{kaputt")

    def test_kaputte_config_beim_speichern(self):
        p, w = self.launch()
        self.cfg.write_text("{kaputt")
        click = children(w)[box(0, 2)]
        set_text(click, "neu")
        self.save(w)
        m, t = self.msgbox(p)
        self.assertIn("beschädigt", t)
        self.close_box(m, IDNO)
        self.assertTrue(self.wait_for(lambda: not [x for x, k in top_windows(p.pid) if k == "#32770"]))
        self.assertEqual(self.cfg.read_text(), "{kaputt")
        self.assertIsNone(p.poll())

    def test_config_ohne_objekt_beim_oeffnen_bleibt_unveraendert(self):
        self.cfg.write_text("[1, 2]")
        p, _ = self.launch(wait_window=False)
        m, t = self.msgbox(p)
        self.assertIn("beschädigt", t)
        self.close_box(m, IDNO)
        self.exits(p, 1)
        self.assertEqual(self.cfg.read_text(), "[1, 2]")

    # ---------------------------------------------------------------- Bedienung
    def test_tasten_enter_speichert_esc_schliesst(self):
        p, w = self.launch()
        set_text(children(w)[IP], "10.1.1.1")
        u.PostMessageW(children(w)[IP], WM_KEYDOWN, VK_ESCAPE, 0)
        self.exits(p)
        self.assertEqual(self.read(), self.orig)
        p, w = self.launch()
        set_text(children(w)[IP], "10.1.1.1")
        u.PostMessageW(children(w)[IP], WM_KEYDOWN, VK_RETURN, 0)
        self.exits(p)
        self.assertEqual(self.read()["ha_ip"], "10.1.1.1")

    def test_tab_wechselt_zum_naechsten_feld_auch_zu_den_knoepfen(self):
        p, w = self.launch()
        c = children(w)
        tid = tid_of(w)
        self.assertTrue(self.wait_for(lambda: focus_of(tid) == c[IP]))   # der Fokus kommt kurz nach dem Anzeigen
        order = [IP, UPD_ON, UPD_EVERY, box(0), box(0, 1), box(0, 2), box(0, 3), box(0, 4), box(0, 5), box(0, 5) + 50, box(2), OPEN, IDOK, IDCANCEL, IP]
        for want in order[1:]:   # box(1) ist abgeschaltet und wird übersprungen
            u.PostMessageW(focus_of(tid), WM_KEYDOWN, VK_TAB, 0)   # Tab gilt ab dem Fenster der Nachricht
            self.assertTrue(self.wait_for(lambda: focus_of(tid) == c[want]), want)

    def test_nur_ein_fenster_je_datenordner(self):
        p, w = self.launch()
        q = subprocess.Popen([str(EXE), "--settings", "--data", str(self.data)])
        self.addCleanup(q.kill)
        self.exits(q)
        self.assertIsNone(p.poll())
        other = self.dir / "other"
        other.mkdir()
        shutil.copy(self.cfg, other)
        p2, w2 = self.launch(data=other)   # anderer Ordner: stört nicht
        self.assertIsNone(p2.poll())
        self.assertNotEqual(w, w2)

    def test_hoher_inhalt_scrollt_und_die_knoepfe_bleiben_sichtbar(self):
        for i in range(30):
            self.write_addon(f"v{i:02d}", manifest(f"Viele {i}", {"n": 5, "t": "x"},
                                                   [{"key": "n", "label": "Zahl", "min": 1, "max": 9}, {"key": "t", "label": "Text"}]))
        p, w = self.launch()
        c = children(w)
        work = wintypes.RECT()
        u.SystemParametersInfoW(0x30, 0, ctypes.byref(work), 0)
        self.assertLessEqual(rect(w).bottom - rect(w).top, work.bottom - work.top)
        page = u.FindWindowExW(w, None, "Poltergeist.SettingsPage", None)
        buttons = [c[OPEN], c[IDOK], c[IDCANCEL]]
        client = wintypes.RECT()
        u.GetClientRect(w, ctypes.byref(client))
        origin = wintypes.POINT(0, 0)
        u.ClientToScreen(w, ctypes.byref(origin))
        for b in buttons:   # Knöpfe liegen ganz im Fenster
            self.assertLessEqual(rect(b).bottom, origin.y + client.bottom)
            self.assertTrue(u.IsWindowVisible(b))
        top0 = rect(c[IP]).top
        si = SInfo(ctypes.sizeof(SInfo), 0x17)   # SIF_ALL
        self.assertTrue(u.GetScrollInfo(page, 1, ctypes.byref(si)))
        self.assertGreater(si.max + 1, si.page)   # es gibt etwas zu scrollen
        u.PostMessageW(page, WM_MOUSEWHEEL, (-240 & 0xFFFF) << 16, 0)   # zwei Rasten nach unten
        self.assertTrue(self.wait_for(lambda: rect(c[IP]).top < top0))
        self.assertEqual(top0 - rect(c[IP]).top, 2 * 48 * ctypes.windll.user32.GetDpiForSystem() // 96)   # 48 Pixel je Raste
        # Tab bis ans Ende: das fokussierte Feld muss immer im sichtbaren Bereich der Seite liegen
        tid = tid_of(w)
        view = rect(page)
        for n in range(60):
            f = focus_of(tid)
            u.PostMessageW(f, WM_KEYDOWN, VK_TAB, 0)
            self.assertTrue(self.wait_for(lambda: focus_of(tid) != f), n)
            inside = lambda r: view.top <= r.top and r.bottom <= view.bottom
            self.assertTrue(self.wait_for(lambda: inside(rect(focus_of(tid))), 2), n)   # gescrollt wird erst kurz nach dem Fokuswechsel
        for b in buttons:
            self.assertTrue(u.IsWindowVisible(b))
        c2 = children(w)
        set_text(c2[IP], "10.2.2.2")
        self.save(w)   # Speichern klappt auch gescrollt
        self.exits(p)
        self.assertEqual(self.read()["ha_ip"], "10.2.2.2")

    def test_mausklick_auf_teilweise_sichtbares_kaestchen_scrollt_nicht(self):
        for i in range(30):
            self.write_addon(f"v{i:02d}", manifest(f"Viele {i}", {}))
        p, w = self.launch()
        page = u.FindWindowExW(w, None, "Poltergeist.SettingsPage", None)
        view = rect(page)
        c = children(w)
        for _ in range(12):   # Rastenweise scrollen, bis ein Kästchen am unteren Rand angeschnitten ist
            part = [i for i in range(3, 33) if rect(c[box(i)]).top < view.bottom - 4 < rect(c[box(i)]).bottom and rect(c[box(i)]).top >= view.top]
            if part:
                break
            before = self.scroll_pos(page)
            u.PostMessageW(page, WM_MOUSEWHEEL, (-120 & 0xFFFF) << 16, 0)
            self.assertTrue(self.wait_for(lambda: self.scroll_pos(page) > before))
        self.assertTrue(part, "kein teilweise sichtbares Kästchen")
        i, pos, was = part[0], self.scroll_pos(page), self.checked(w, box(part[0]))
        u.PostMessageW(c[box(i)], WM_LBUTTONDOWN, 1, 0x00050005)   # Maus (5, 5) im Kästchen
        self.assertTrue(self.wait_for(lambda: focus_of(tid_of(w)) == c[box(i)]))
        time.sleep(0.3)
        self.assertEqual(self.scroll_pos(page), pos)               # der Inhalt bleibt zwischen Drücken und Loslassen stehen
        u.PostMessageW(c[box(i)], WM_LBUTTONUP, 0, 0x00050005)
        self.assertTrue(self.wait_for(lambda: self.checked(w, box(i)) != was))
        self.assertEqual(self.scroll_pos(page), pos)

    def scroll_pos(self, page):
        si = SInfo(ctypes.sizeof(SInfo), 4)   # SIF_POS
        u.GetScrollInfo(page, 1, ctypes.byref(si))
        return si.pos

    def test_aktualisieren_bricht_vor_jeder_aenderung_ab(self):
        # "--install -" ohne gültige Adresse in der Config endet, bevor irgendetwas angehalten oder geschrieben wird
        run = lambda: subprocess.run([str(EXE), "--install", "-", "--data", str(self.data)], timeout=10).returncode
        self.cfg.write_text("{kaputt", encoding="utf-8")
        self.assertEqual(run(), 4)
        self.save_config({"token": "t"})
        self.assertEqual(run(), 3)
        self.cfg.unlink()
        self.assertEqual(run(), 3)
        self.data.rmdir()   # neuer PC: auch den Ordner gibt es noch nicht
        self.assertEqual(run(), 3)

    def test_ohne_addons_kurzer_hinweis(self):
        shutil.rmtree(self.addons)
        p, w = self.launch()
        self.assertTrue(any("Keine Add-ons" in text(h) for h in self.statics(w)))

    def test_setup_fenster_mit_der_echten_exe(self):
        # ohne Argument aus dem Build-Ordner: Installationsfenster; ist hier schon etwas installiert, das Aktualisieren-Fenster mit Versionszeile
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)
        p = subprocess.Popen([str(EXE), "--data", str(self.data)], startupinfo=si)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        w = None
        for _ in range(100):
            w = next((w for w, c in top_windows(p.pid) if c == "Poltergeist.Setup" and u.IsWindowVisible(w)), None)
            if w:
                break
            time.sleep(0.1)
        self.assertTrue(w, "kein Setup-Fenster")
        texts = [text(h) for h in self.statics(w)]
        if "Poltergeist aktualisieren" in texts or "Poltergeist ist installiert" in texts:
            self.assertTrue(any(t.startswith(("Von Version ", "Version ", "Installiert ist die neuere", "Poltergeist " + VERSION + " ist schon")) for t in texts), texts)
            if "Poltergeist " + VERSION + " ist schon installiert und läuft." in texts:   # gleiche Version, Host läuft
                self.assertTrue(any(text(h) == "Neu installieren" for h in self.statics(w)))
        else:
            self.assertIn("Poltergeist installieren", texts)
            self.assertFalse(any("Version" in t for t in texts), texts)

    # ---------------------------------------------------------------- Sprache
    def english_addons(self):   # wie die echten Manifeste mit _en (title_en, label_en, setup_en)
        for n, m in json.loads(json.dumps(ADDONS)).items():
            m["title_en"] = {"aaa": "First", "bbb": "Lock", "ccc": "Other"}[n]
            for sdef in m["settings"]:
                sdef["label_en"] = sdef["label"] + " (en)"
            if n == "bbb":
                m["setup_en"] = "Set it up\u2026"
            self.write_addon(n, json.loads(json.dumps(m).replace("PINDATEI", str(self.pin).replace("\\", "\\\\"))))

    def test_englisch_beschriftungen(self):
        self.english_addons()
        p, w = self.launch(lang="en")
        c, texts = children(w), [text(h) for h in self.statics(w)]
        self.assertEqual(text(w), "Poltergeist Settings")
        for t in ("Settings", "Home Assistant", "Local IP address", "e.g. 192.168.1.10", "Updates", "Add-ons"):
            self.assertIn(t, texts)
        self.assertEqual((text(c[OPEN]), text(c[IDOK]), text(c[IDCANCEL])), ("Open file", "Save", "Cancel"))
        self.assertEqual(text(c[box(0)]), "First")
        self.assertEqual(text(c[box(1)]), "Lock (set up from the tray icon first)")
        self.assertEqual(text(c[box(0, 1)]), "Schalter (en)")
        self.assertEqual(text(c[box(0, 5) + 50]), "Browse\u2026")
        self.assertIn("Please enter the local IP address of Home Assistant", self.msgbox_text_for(p, w, IP, "abc"))
        set_text(c[IP], "192.168.1.10")
        self.assertEqual(self.msgbox_text_for(p, w, box(0, 3), "10"), "\u201cGanzzahl (en)\u201d: Please enter a whole number from 1 to 9.")
        set_text(c[box(0, 3)], "5")
        self.assertIn("a number from 0 to 1", self.msgbox_text_for(p, w, box(0, 4), "x"))
        self.assertEqual(self.read(), self.orig)

    def test_englisch_ohne_en_felder_bleibt_deutsch(self):   # Add-ons von vor 0.6 haben kein _en: es gilt der deutsche Text
        p, w = self.launch(lang="en")
        c = children(w)
        self.assertEqual(text(c[box(0)]), "Erstes")
        self.assertEqual(text(c[box(0, 1)]), "Schalter")
        self.assertEqual(text(c[box(1)]), "Sperre (set up from the tray icon first)")
        self.assertEqual(text(c[box(2)]), "Anderes")
        self.assertEqual(text(c[IDOK]), "Save")

    def test_ohne_addons_hinweis_englisch(self):
        shutil.rmtree(self.addons)
        p, w = self.launch(lang="en")
        self.assertTrue(any(t.startswith("No add-ons installed.") for t in map(text, self.statics(w))))

    def test_nichts_ist_breiter_als_sein_feld_einstellungen(self):
        shutil.rmtree(self.addons)
        real = {   # Felder wie in den echten Manifesten (unlock, power, gw2), je mit deutschem und englischem Text
            "unlock": {"title": "Entsperren", "title_en": "Unlock", "setup": "PIN hinterlegen\u2026", "setup_en": "Set PIN\u2026", "setup_file": "pin_file",
                       "defaults": {"enabled": False, "pin_file": "C:\\gibtsnicht.pin", "press_enter": False},
                       "settings": [{"key": "press_enter", "label": "Nach der PIN die Eingabetaste dr\u00fccken", "label_en": "Press Enter after the PIN"}]},
            "power": {"title": "Herunterfahren und Energiesparmodus", "title_en": "Shut down and sleep",
                      "defaults": {"enabled": True, "force": False, "sleep_delay": 2},
                      "settings": [{"key": "force", "label": "Beim Herunterfahren und Abmelden offene Programme hart beenden",
                                    "label_en": "Force open programs to close on shut down and sign out"},
                                   {"key": "sleep_delay", "label": "Wartezeit vor dem Energiesparmodus (Sekunden)", "label_en": "Delay before sleep (seconds)", "min": 0, "max": 60}]},
            "gw2": {"title": "Guild Wars 2 starten", "title_en": "Start Guild Wars 2",
                    "defaults": {"enabled": True, "gw2_exe": "C:\\Program Files\\Guild Wars 2\\Gw2-64.exe", "login_timeout": 120, "play_timeout": 180},
                    "settings": [{"key": "gw2_exe", "label": "Programmdatei von Guild Wars 2 (Gw2-64.exe)", "label_en": "Guild Wars 2 program file (Gw2-64.exe)", "type": "file"},
                                 {"key": "login_timeout", "label": "Wartezeit auf den Launcher (Sekunden)", "label_en": "Wait for the launcher (seconds)", "min": 10, "max": 400},
                                 {"key": "play_timeout", "label": "Wartezeit auf \u201eSpielen\u201c nach Login (Sekunden)", "label_en": "Wait for the Play button after login (seconds)", "min": 10, "max": 400}]},
        }
        for n, m in real.items():
            self.write_addon(n, {"exe": "x.exe", "actions": {}, **m})
        for lang in ("de", "en"):
            p, w = self.launch(lang=lang)
            self.assertEqual(overflows(w), [], lang)
            self.save(w)
            self.exits(p)

    def setup_window(self, lang, state):
        """Installationsfenster der echten exe, nur mit --data: state "neu" (kein Datenordner), "verloren" (Datenordner ohne config.json),
        "aktualisieren" (eine Attrappe als installiertes Programm: keine Versionszeile). POLTERGEIST_PROGRAMFILES (gilt nur mit --data) zeigt in den Temp-Ordner, nichts Echtes wird gelesen."""
        pf = self.dir / ("pf-" + state)
        pf.mkdir(exist_ok=True)
        data = self.dir / "nodata"
        if state != "neu":
            data = self.data
        if state == "verloren":
            self.cfg.unlink(missing_ok=True)
        if state == "aktualisieren":
            (pf / "Poltergeist").mkdir(exist_ok=True)
            (pf / "Poltergeist" / "Poltergeist.exe").write_bytes(b"x")
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)
        p = subprocess.Popen([str(EXE), "--data", str(data)], startupinfo=si, env={**os.environ, "POLTERGEIST_LANG": lang, "POLTERGEIST_PROGRAMFILES": str(pf)})
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        for _ in range(100):
            w = next((w for w, c in top_windows(p.pid) if c == "Poltergeist.Setup" and u.IsWindowVisible(w)), None)
            if w and IDCANCEL in children(w) and focus_of(tid_of(w)):
                return p, w
            time.sleep(0.1)
        self.fail("kein Setup-Fenster")

    def test_setup_fenster_englisch(self):
        p, w = self.setup_window("en", "neu")
        texts = [text(h) for h in self.statics(w)]
        self.assertEqual(text(w), "Poltergeist Setup")
        self.assertEqual(texts[:2], ["Install Poltergeist", "Home Assistant will then be able to send commands to this PC. What the PC can do depends on the add-ons you install."])
        self.assertIn("Local IP address of Home Assistant:", texts)
        self.assertEqual((text(children(w)[IDOK]), text(children(w)[IDCANCEL])), ("Install", "Cancel"))
        p.kill()
        p, w = self.setup_window("en", "aktualisieren")
        texts = [text(h) for h in self.statics(w)]
        self.assertEqual(texts[:2], ["Update Poltergeist", "The Home Assistant address, your settings and add-ons will be kept."])
        self.assertEqual(text(children(w)[IDOK]), "Update")

    def test_setup_fenster_deutsch(self):
        p, w = self.setup_window("de", "neu")
        texts = [text(h) for h in self.statics(w)]
        self.assertEqual(text(w), "Poltergeist einrichten")
        self.assertEqual(texts[:2], ["Poltergeist installieren", "Home Assistant kann danach Befehle an diesen PC schicken. Was der PC kann, bestimmst du mit Add-ons."])
        self.assertEqual((text(children(w)[IDOK]), text(children(w)[IDCANCEL])), ("Installieren", "Abbrechen"))

    def test_nichts_ist_breiter_als_sein_feld_setup(self):
        for lang in ("de", "en"):
            for state in ("neu", "aktualisieren", "verloren"):
                p, w = self.setup_window(lang, state)
                self.assertEqual(overflows(w), [], (lang, state))
                p.kill()
                p.wait()

    def statics(self, w):   # Beschriftungen haben keine ID: alle Unterfenster durchgehen
        found = []

        @ENUM
        def each(c, _):
            found.append(c)
            return True
        u.EnumChildWindows(w, each, 0)
        return found


# ---------------------------------------------------------------- Ohne Adminrechte ansehen, mit Adminrechten ändern
def as_arg(changes):   # so reisen die Änderungen zum erhöhten Prozess
    return (changes if isinstance(changes, bytes) else json.dumps(changes).encode()).hex()


@unittest.skipUnless(EXE.exists(), "Poltergeist.exe nicht gebaut")
class Uebergabe(Settings.__bases__[0]):
    setUp, write_addon, save_config, read = Settings.setUp, Settings.write_addon, Settings.save_config, Settings.read
    wait_for, exits, click, save, checked = Settings.wait_for, Settings.exits, Settings.click, Settings.save, Settings.checked

    def run_exe(self, *args):
        return subprocess.run([str(EXE), *args, "--data", str(self.data)], env={**os.environ, "POLTERGEIST_QUIET": "1"}, timeout=20).returncode

    def publish_by_hand(self, **view):   # wie der Host: nur die nicht geheimen Werte
        (self.data / "public").mkdir(exist_ok=True)
        c = self.read()
        plugins = {n: {**{k: v for k, v in c["plugins"][n].items() if k != "pin_file"}, "todo": n == "bbb"} for n in ADDONS}
        (self.data / "public" / "settings.json").write_text(json.dumps({"ha_ip": "192.168.1.77", "update_check": "weekly", "plugins": plugins, **view}))

    def window(self, cls="Poltergeist.Settings", args=("--settings",)):
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)
        p = subprocess.Popen([str(EXE), *args, "--data", str(self.data)], startupinfo=si,
                             env={**os.environ, "POLTERGEIST_PUBLIC": "1", "POLTERGEIST_NO_UAC": "1", "POLTERGEIST_QUIET": "1"})
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        for _ in range(100):
            for w, c in top_windows(p.pid):
                if c == cls and u.IsWindowVisible(w) and IDCANCEL in children(w) and focus_of(tid_of(w)):
                    return p, w
            time.sleep(0.1)
        self.fail("kein Fenster")

    def test_apply_gueltige_aenderungen(self):
        ch = {"ha_ip": "192.168.1.20", "update_check": "off",
              "plugins": {"aaa": {"an": False, "num": 9, "dez": 0.25, "text": "neu", "datei": "D:\\x y.exe"}, "ccc": {"enabled": True}}}
        self.assertEqual(self.run_exe("--apply", as_arg(ch)), 0)
        want = json.loads(json.dumps(self.orig))
        want.update(ha_ip="192.168.1.20", update_check="off")
        want["plugins"]["aaa"].update(ch["plugins"]["aaa"])
        want["plugins"]["ccc"]["enabled"] = True
        self.assertEqual(self.read(), want)

    def test_apply_ungueltiges_wird_ganz_verworfen(self):
        good = {"ha_ip": "192.168.1.20"}
        bad = [{}, [], {"token": "x"}, {"secret": "x"}, {"port": 1}, {"ha_ip": "kein.ip"}, {"ha_ip": "192.168.1.1\u0000 x"},
               {"ha_ip": "192.168.1.1 remoteip=any"}, {"update_check": "hourly"}, {"update_url": "http://x"}, {"plugins": []},
               {"plugins": {"weg": {"enabled": True}}}, {"plugins": {"..": {"enabled": True}}}, {"plugins": {"aaa": 1}},
               {"plugins": {"aaa": {"enabled": "true"}}}, {"plugins": {"aaa": {"versteckt": "x"}}}, {"plugins": {"aaa": {"frei": []}}},
               {"plugins": {"bbb": {"pin_file": "C:\\x"}}}, {"plugins": {"bbb": {"enabled": True}}},   # noch nicht eingerichtet
               {"plugins": {"aaa": {"num": 10}}}, {"plugins": {"aaa": {"num": 0}}}, {"plugins": {"aaa": {"num": 1.5}}},
               {"plugins": {"aaa": {"num": "5"}}}, {"plugins": {"aaa": {"dez": 2}}}, {"plugins": {"aaa": {"text": "a\nb"}}},
               {"plugins": {"aaa": {"text": "x" * 4097}}}, {"plugins": {"aaa": {"an": 1}}}]
        before = self.cfg.read_bytes()
        for b in bad:
            ch = {**good, **b} if isinstance(b, dict) and b and "ha_ip" not in b else b   # ein guter Wert daneben hilft nicht
            self.assertEqual(self.run_exe("--apply", as_arg(ch)), 1, b)
            self.assertEqual(self.cfg.read_bytes(), before, b)
        for arg in ("", "zz", as_arg(good)[:-1], as_arg(good)[:-2], as_arg(good) + "zz", as_arg(b"kein json")):
            self.assertEqual(self.run_exe(*(["--apply", arg] if arg else ["--apply", "0"])), 1, arg)
            self.assertEqual(self.cfg.read_bytes(), before, arg)

    def test_add_files_nur_mit_passender_pruefsumme(self):
        src = self.dir / "Mein Addon.zip"
        src.write_bytes(os.urandom(200000))
        digest = hashlib.sha256(src.read_bytes()).hexdigest()
        dst = self.addons / src.name
        txt = self.dir / "x.txt"
        txt.write_bytes(src.read_bytes())
        for args in ((), (digest,), ("0" * 64, str(src)), ("", str(src)), (digest, str(txt)), (digest, str(self.dir / "fehlt.zip")),
                     (digest, str(src) + ":strom.zip"), (digest, str(self.dir))):
            self.assertEqual(self.run_exe("--add-files", *args), 1, args)
            self.assertEqual([f.name for f in self.addons.iterdir() if f.is_file()], [], args)
        src.write_bytes(b"nach der Auswahl ausgetauscht")
        self.assertEqual(self.run_exe("--add-files", digest, str(src)), 1)
        self.assertFalse(dst.exists())
        self.assertEqual(self.run_exe("--add-files", hashlib.sha256(src.read_bytes()).hexdigest(), str(src)), 0)
        self.assertEqual(dst.read_bytes(), src.read_bytes())
        self.assertEqual([f.name for f in self.addons.iterdir() if f.is_file()], [src.name])

    def test_fenster_ohne_adminrechte_zeigt_die_ansicht_und_speichert_ueber_apply(self):
        self.publish_by_hand()
        p, w = self.window()
        c = children(w)
        self.assertEqual(text(c[IP]), "192.168.1.77")   # aus der Ansicht, nicht aus config.json
        self.assertFalse(u.IsWindowEnabled(c[box(1)]))   # "todo" aus der Ansicht
        set_text(c[box(0, 2)], "über apply")
        self.click(w, box(2))
        self.save(w)
        self.exits(p)
        want = json.loads(json.dumps(self.orig))   # nur das Geänderte: die (abweichende) Adresse der Ansicht wird nicht geschrieben
        want["plugins"]["aaa"]["text"] = "über apply"
        want["plugins"]["ccc"]["enabled"] = True
        self.assertEqual(self.read(), want)
        view = (self.data / "public" / "settings.json").read_text(encoding="utf-8")   # nach dem Speichern erneuert
        self.assertIn("über apply", view)
        for secret in ("T0ken-XYZ", "S3cret-XYZ", "pin_file", "versteckt", "frei", "eigenes"):
            self.assertNotIn(secret, view)

    def test_fenster_ohne_adminrechte_abbrechen_und_ohne_aenderung(self):
        self.publish_by_hand()
        before = self.cfg.read_bytes()
        p, w = self.window()
        self.save(w)
        self.exits(p)
        p, w = self.window()
        set_text(children(w)[box(0, 2)], "verworfen")
        u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
        self.exits(p)
        self.assertEqual(self.cfg.read_bytes(), before)

    def test_abgelehnt_oder_ungueltig_fenster_bleibt(self):
        self.publish_by_hand()
        self.cfg.write_text("{kaputt", encoding="utf-8")   # der erhöhte Teil scheitert (hier stumm)
        p, w = self.window()
        set_text(children(w)[box(0, 2)], "bleibt stehen")
        self.save(w)
        time.sleep(1.5)
        self.assertIsNone(p.poll())
        self.assertTrue(u.IsWindowEnabled(w))
        self.assertEqual(text(children(w)[box(0, 2)]), "bleibt stehen")
        self.assertEqual(self.cfg.read_text(encoding="utf-8"), "{kaputt")

    def test_fenster_ist_eingerichtet(self):
        self.write_addon("bbb", {**ADDONS["bbb"], "setup_again": "Ändern…", "setup_done": "Ist hinterlegt."})
        p, w = self.window("Poltergeist.SetupInfo", ("--setup-info", "bbb"))
        c = children(w)
        self.assertEqual(text(c[IDOK]), "Ändern…")
        self.assertIn("Ist hinterlegt.", [text(h) for h in all_children(w)])
        u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
        self.exits(p, 1)   # 1 = abgebrochen: das Tray meldet nichts
        self.assertEqual(self.read(), self.orig)
        self.assertEqual(self.run_exe("--setup-info", "gibtsnicht"), 2)


if __name__ == "__main__":
    unittest.main()
