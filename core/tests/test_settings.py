"""Tests des Einstellungsfensters: startet die echte Poltergeist.exe mit --settings --data <Temp> und steuert das eigene Kindfenster
per Fensternachrichten (keine Tasten- oder Mausereignisse im System). Die Firewall wird mit --data nie angefasst.
Vorher bauen: core\\build-native.ps1. Nicht gleichzeitig mit test_native laufen lassen (beide nutzen den Add-on-Ordner neben der exe).
Aufruf (im Ordner core/):  py -m unittest tests.test_settings"""
import ctypes
import json
import os
import shutil
import subprocess
import tempfile
import time
import unittest
from ctypes import wintypes
from pathlib import Path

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

    def launch(self, wait_window=True, data=None):
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)   # ohne Aktivierung
        p = subprocess.Popen([str(EXE), "--settings", "--data", str(data or self.data)], startupinfo=si)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        if not wait_window:
            return p, None
        for _ in range(100):
            for w, c in top_windows(p.pid):
                if c == "Poltergeist.Settings" and u.IsWindowVisible(w) and IDCANCEL in children(w):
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
        t = [text(c) for i, c in children(w).items() if i == 0xFFFF]
        return w, t[0] if t else ""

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
        self.assertEqual(focus_of(tid), c[IP])
        order = [IP, box(0), box(0, 1), box(0, 2), box(0, 3), box(0, 4), box(0, 5), box(0, 5) + 50, box(2), OPEN, IDOK, IDCANCEL, IP]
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

    def test_versionszeile_im_aktualisieren_fenster(self):
        def line(v):
            subprocess.run([str(EXE), "--test-version-line", v, "--data", str(self.data)], timeout=10, check=True)
            return (self.data / "version-line.txt").read_text(encoding="utf-8")
        self.assertEqual(line("0.3.0"), "Von Version 0.3.0 auf 0.3.1.\n")
        self.assertEqual(line("0.2.9"), "Von Version 0.2.9 auf 0.3.1.\n")
        self.assertEqual(line("0.3.1"), "Version 0.3.1 wird neu installiert.\n")
        self.assertEqual(line("0.4.0"), "Installiert ist die neuere Version 0.4.0. Mit „Aktualisieren“ wird sie durch 0.3.1 ersetzt.\n")
        self.assertEqual(line("1.0.0")[:30], "Installiert ist die neuere Ver")
        self.assertNotEqual(subprocess.run([str(EXE), "--test-version-line", "x", "--data", str(self.data)], timeout=10).returncode, 0)

    def test_setup_fenster_mit_der_echten_exe(self):
        # ohne Argument aus dem Build-Ordner: Installationsfenster; ist hier schon etwas installiert, das Aktualisieren-Fenster mit Versionszeile
        si = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)
        p = subprocess.Popen([str(EXE)], startupinfo=si)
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
        if "Poltergeist aktualisieren" in texts:
            self.assertTrue(any(t.startswith(("Von Version ", "Version ", "Installiert ist die neuere")) for t in texts), texts)
        else:
            self.assertIn("Poltergeist installieren", texts)
            self.assertFalse(any("Version" in t for t in texts), texts)

    def statics(self, w):   # Beschriftungen haben keine ID: alle Unterfenster durchgehen
        found = []

        @ENUM
        def each(c, _):
            found.append(c)
            return True
        u.EnumChildWindows(w, each, 0)
        return found


if __name__ == "__main__":
    unittest.main()
