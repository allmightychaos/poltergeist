"""Testet das PIN-Fenster der gebauten unlock.exe mit der Test-PIN 1234 und einer Datei im Temp-Ordner. Es wird nichts getippt.
Vorher bauen: build-addon.ps1. Aufruf (im Ordner unlock/):  py -m unittest tests.test_pin_dialog"""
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
u = ctypes.WinDLL("user32", use_last_error=True)
u.FindWindowW.restype = u.GetDlgItem.restype = wintypes.HWND
u.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
u.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, ctypes.c_void_p]
u.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
u.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
WM_SETTEXT, WM_GETTEXT, WM_COMMAND, IDOK, IDCANCEL, PIN, AGAIN, HINT = 0x0C, 0x0D, 0x111, 1, 2, 100, 101, 102


class Blob(ctypes.Structure):
    _fields_ = [("n", wintypes.DWORD), ("p", ctypes.POINTER(ctypes.c_char))]


def decrypt(raw):
    src, out = Blob(len(raw), ctypes.cast(ctypes.create_string_buffer(raw), ctypes.POINTER(ctypes.c_char))), Blob()
    assert ctypes.windll.crypt32.CryptUnprotectData(ctypes.byref(src), None, None, None, None, 1, ctypes.byref(out))
    return out.p[:out.n]


@unittest.skipUnless(EXE.exists(), "unlock.exe nicht gebaut")
class PinDialog(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.file = self.dir / "unlock.pin"

    def open(self, pin_file=None):
        p = subprocess.Popen([str(EXE), "setup"], env={**os.environ, "SET_PIN_FILE": str(pin_file or self.file)},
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

    def test_ordner_fehlt(self):
        p, w = self.open(self.dir / "gibtsnicht" / "unlock.pin")
        self.submit(w, "1234", "1234")
        self.assertIn("nicht gespeichert", self.hint(w))
        self.assertIsNone(p.poll())


if __name__ == "__main__":
    unittest.main()
