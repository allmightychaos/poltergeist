"""Testet das PIN-Fenster der gebauten unlock.exe mit der Test-PIN 1234 und einer Datei im Temp-Ordner. Es wird nichts getippt.
Vorher bauen: build-addon.ps1. Aufruf (im Ordner unlock/):  py -m unittest tests.test_pin_dialog
Das Fenster ist je nach Windows-Sprache deutsch oder englisch: Die Tests nageln es mit POLTERGEIST_LANG fest (gilt nur, wenn SET_PIN_FILE nicht im
echten Datenordner liegt), standardmäßig auf Deutsch."""
import ctypes
import os
import shutil
import subprocess
import tempfile
import time
import unittest
from ctypes import wintypes
from pathlib import Path

EXE = Path(os.environ["USERPROFILE"]) / "poltergeist-build" / "addons" / "unlock" / "unlock.exe"
THEME = Path(__file__).parent.parent / "native" / "theme.h"
CORE_THEME = Path(__file__).parents[2] / "core" / "native" / "ui" / "theme.h"   # nur im gemeinsamen Repo vorhanden
u = ctypes.WinDLL("user32", use_last_error=True)
u.FindWindowW.restype = u.GetDlgItem.restype = wintypes.HWND
u.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
u.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, ctypes.c_void_p]
u.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
u.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
g = ctypes.WinDLL("gdi32", use_last_error=True)
ENUM = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
u.EnumChildWindows.argtypes = [wintypes.HWND, ENUM, wintypes.LPARAM]
u.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
u.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
u.GetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int]
u.GetDC.restype = wintypes.HDC
u.GetDC.argtypes = [wintypes.HWND]
u.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
u.DrawTextW.argtypes = [wintypes.HDC, wintypes.LPCWSTR, ctypes.c_int, ctypes.POINTER(wintypes.RECT), wintypes.UINT]
u.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
u.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
u.GetDpiForSystem.restype = wintypes.UINT
g.GetObjectW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
g.CreateFontIndirectW.restype = g.SelectObject.restype = ctypes.c_void_p
g.CreateFontIndirectW.argtypes = [ctypes.c_void_p]
g.SelectObject.argtypes = [wintypes.HDC, ctypes.c_void_p]
g.DeleteObject.argtypes = [ctypes.c_void_p]
WM_SETTEXT, WM_GETTEXT, WM_COMMAND, IDOK, IDCANCEL, PIN, AGAIN, HINT = 0x0C, 0x0D, 0x111, 1, 2, 100, 101, 102


class LogFont(ctypes.Structure):
    _fields_ = [(n, ctypes.c_long) for n in ("height", "width", "escapement", "orientation", "weight")] + \
               [(n, ctypes.c_byte) for n in ("italic", "underline", "strike", "charset", "out", "clip", "quality", "pitch")] + [("face", ctypes.c_wchar * 32)]


def text_of(h):
    b = ctypes.create_unicode_buffer(500)
    u.SendMessageW(h, WM_GETTEXT, 500, ctypes.cast(b, ctypes.c_void_p))
    return b.value


def overflows(w):
    """Texte, die nicht in ihr Feld passen: (Text, Breite, Höhe des Felds, Breite, Höhe des Texts). Gemessen mit der Schrift des Steuerelements."""
    old = u.SetThreadDpiAwarenessContext(ctypes.c_void_p(-2))   # wie die exe (System-DPI)
    found, bad = [], []

    @ENUM
    def each(c, _):
        found.append(c)
        return True
    u.EnumChildWindows(w, each, 0)
    for c in found:
        cls, t, r = ctypes.create_unicode_buffer(32), text_of(c), wintypes.RECT()
        u.GetClassNameW(c, cls, 32)
        if cls.value not in ("Static", "Button") or not t:
            continue
        u.GetClientRect(c, ctypes.byref(r))
        button = cls.value == "Button"
        avail = r.right - (12 * u.GetDpiForSystem() // 96 if button else 0)
        rc, lf, hdc = wintypes.RECT(0, 0, avail, 0), LogFont(), u.GetDC(c)
        g.GetObjectW(u.SendMessageW(c, 0x31, 0, None), ctypes.sizeof(lf), ctypes.byref(lf))   # WM_GETFONT: die Schrift nachbauen
        font = g.CreateFontIndirectW(ctypes.byref(lf))
        prev = g.SelectObject(hdc, font)
        u.DrawTextW(hdc, t, -1, ctypes.byref(rc), 0x400 | 0x800 | (0x20 if button else 0x10))   # CALCRECT, NOPREFIX, SINGLELINE bzw. WORDBREAK
        g.SelectObject(hdc, prev)
        g.DeleteObject(font)
        u.ReleaseDC(c, hdc)
        if rc.right > avail or rc.bottom > r.bottom:
            bad.append((t, avail, r.bottom, rc.right, rc.bottom))
    u.SetThreadDpiAwarenessContext(old)
    return bad


class Blob(ctypes.Structure):
    _fields_ = [("n", wintypes.DWORD), ("p", ctypes.POINTER(ctypes.c_char))]


def decrypt(raw):
    src, out = Blob(len(raw), ctypes.cast(ctypes.create_string_buffer(raw), ctypes.POINTER(ctypes.c_char))), Blob()
    assert ctypes.windll.crypt32.CryptUnprotectData(ctypes.byref(src), None, None, None, None, 1, ctypes.byref(out))
    return out.p[:out.n]


class Theme(unittest.TestCase):
    @unittest.skipUnless(CORE_THEME.exists(), "kein core/ daneben")
    def test_theme_ist_die_kopie_des_kerns(self):
        self.assertEqual(THEME.read_text(encoding="utf-8"), CORE_THEME.read_text(encoding="utf-8"))


@unittest.skipUnless(EXE.exists(), "unlock.exe nicht gebaut")
class PinDialog(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.file = self.dir / "unlock.pin"

    def open(self, pin_file=None, lang="de"):
        p = subprocess.Popen([str(EXE), "setup"], env={**os.environ, "SET_PIN_FILE": str(pin_file or self.file), "POLTERGEIST_LANG": lang},
                             creationflags=subprocess.CREATE_NO_WINDOW)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        for _ in range(50):
            w, pid = u.FindWindowW("Poltergeist.Pin", None), wintypes.DWORD()
            if w and u.GetWindowThreadProcessId(w, ctypes.byref(pid)) and pid.value == p.pid and u.GetDlgItem(w, IDCANCEL):
                return p, w
            time.sleep(0.1)
        self.fail("kein Fenster")

    def submit(self, w, pin, again):
        for i, v in ((PIN, pin), (AGAIN, again)):
            u.SendMessageW(u.GetDlgItem(w, i), WM_SETTEXT, 0, ctypes.cast(ctypes.create_unicode_buffer(v), ctypes.c_void_p))
        u.SendMessageW(w, WM_COMMAND, IDOK, None)

    def hint(self, w):
        b = ctypes.create_unicode_buffer(200)
        u.SendMessageW(u.GetDlgItem(w, HINT), WM_GETTEXT, 200, ctypes.cast(b, ctypes.c_void_p))
        return b.value

    def test_speichern_und_aendern(self):
        for pin in ("1234", "567890123456"):
            p, w = self.open()
            self.submit(w, pin, pin)
            self.assertEqual(p.wait(5), 0)
            self.assertEqual([f.name for f in self.dir.iterdir()], ["unlock.pin"])
            sddl = subprocess.run(["powershell", "-NoProfile", "-Command", f"(Get-Acl '{self.file}').Sddl"], capture_output=True, text=True).stdout
            self.assertIn("D:P", sddl)
            self.assertEqual(sorted(a.split(")")[0] for a in sddl.split("D:")[1].split("(")[1:]), ["A;;FA;;;BA", "A;;FA;;;SY"])
            # der Besitzer darf sich fuer den Test Leserechte geben
            subprocess.run(["icacls", str(self.file), "/grant", f"{os.environ['USERDOMAIN']}\\{os.environ['USERNAME']}:F"], check=True, capture_output=True)
            raw = self.file.read_bytes()
            self.assertNotIn(pin.encode(), raw)
            self.assertEqual(decrypt(raw), pin.encode())

    def test_falsche_eingaben_speichern_nichts(self):
        p, w = self.open()
        for pin, again, text in (("", "", "Ziffern"), ("123", "123", "Ziffern"), ("12a4", "12a4", "Ziffern"),
                                 ("1234567890123", "1234567890123", "Ziffern"), ("1234", "1235", "verschieden")):
            self.submit(w, pin, again)
            self.assertIn(text, self.hint(w), (pin, again))
        self.assertIsNone(p.poll())
        u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
        self.assertEqual(p.wait(5), 1)
        self.assertEqual(list(self.dir.iterdir()), [])

    def test_ziel_nicht_ersetzbar_laesst_keine_reste(self):
        self.file.mkdir()   # ein Ordner lässt sich nicht durch eine Datei ersetzen
        p, w = self.open()
        self.submit(w, "1234", "1234")
        self.assertIn("nicht gespeichert", self.hint(w))
        self.assertEqual([f.name for f in self.dir.iterdir()], ["unlock.pin"])

    def test_deutsch_und_englisch_beschriftungen(self):
        for lang, title, label, again, buttons in (("de", "Windows-PIN hinterlegen", "Windows-PIN:", "Wiederholen:", ("Speichern", "Abbrechen")),
                                                   ("en", "Set Windows Hello PIN", "Windows Hello PIN:", "Repeat:", ("Save", "Cancel"))):
            p, w = self.open(lang=lang)
            self.assertEqual(text_of(w), title, lang)
            statics = [text_of(c) for c in self.kids(w)]
            self.assertIn(label, statics)
            self.assertIn(again, statics)
            self.assertEqual((text_of(u.GetDlgItem(w, IDOK)), text_of(u.GetDlgItem(w, IDCANCEL))), buttons)
            u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
            self.assertEqual(p.wait(5), 1)

    def kids(self, w):
        found = []

        @ENUM
        def each(c, _):
            found.append(c)
            return True
        u.EnumChildWindows(w, each, 0)
        return found

    def test_englische_fehlermeldungen(self):
        p, w = self.open(lang="en")
        for pin, again, text in (("", "", "The PIN must be 4 to 12 digits."), ("12a4", "12a4", "The PIN must be 4 to 12 digits."),
                                 ("1234", "1235", "The two entries don\u2019t match.")):
            self.submit(w, pin, again)
            self.assertEqual(self.hint(w), text)
        u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
        self.assertEqual(p.wait(5), 1)
        self.file.mkdir()   # ein Ordner lässt sich nicht durch eine Datei ersetzen
        p, w = self.open(lang="en")
        self.submit(w, "1234", "1234")
        self.assertEqual(self.hint(w), "The PIN couldn\u2019t be saved.")

    def test_nichts_ist_breiter_als_sein_feld(self):
        for lang in ("de", "en"):
            p, w = self.open(lang=lang)
            self.assertEqual(overflows(w), [], lang)
            self.submit(w, "12a4", "12a4")   # die längste Meldung steht im Hinweisfeld
            self.assertEqual(overflows(w), [], lang)
            self.submit(w, "1234", "1235")
            self.assertEqual(overflows(w), [], lang)
            u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
            self.assertEqual(p.wait(5), 1)

    def test_fenster_hat_das_symbol(self):
        p, w = self.open()
        u.GetClassLongPtrW.restype = ctypes.c_void_p
        u.GetClassLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int]
        for index in (-14, -34):   # GCLP_HICON (Taskleiste), GCLP_HICONSM (Titelleiste)
            self.assertTrue(u.GetClassLongPtrW(w, index), index)
        u.PostMessageW(w, WM_COMMAND, IDCANCEL, 0)
        self.assertEqual(p.wait(5), 1)

    def test_ordner_fehlt(self):
        p, w = self.open(self.dir / "gibtsnicht" / "unlock.pin")
        self.submit(w, "1234", "1234")
        self.assertIn("nicht gespeichert", self.hint(w))
        self.assertIsNone(p.poll())


if __name__ == "__main__":
    unittest.main()
