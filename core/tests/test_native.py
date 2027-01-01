"""Tests des nativen Kerns: startet die echte Poltergeist.exe mit eigener Config und einem Test-Add-on auf Port 8798 (nur localhost).
Vorher bauen: core\\build-native.ps1. Aufruf (im Ordner core/):  py -m unittest tests.test_native
Die Oberfläche ist je nach Windows-Sprache deutsch oder englisch: Die Tests nageln sie auf Deutsch fest (POLTERGEIST_LANG=de, gilt nur mit --data);
die englischen Tests setzen POLTERGEIST_LANG=en für das Tray selbst."""
import ctypes
import hashlib
import http.client
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import unittest
import zipfile
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

os.environ["POLTERGEIST_LANG"] = "de"
BUILD = Path(os.environ["USERPROFILE"]) / "poltergeist-build"
EXE = BUILD / "native" / "Poltergeist.exe"
PORT = 8798
APP_VERSION = re.search(r'APP_VERSION "([^"]+)"', (Path(__file__).parents[1] / "native" / "version.h").read_text()).group(1)
MANIFEST = {
    "exe": "fake.exe",
    "defaults": {"farbe": "rot", "enabled": True},
    "actions": {"echo": {}, "late": {}, "garbage": {}, "stumm": {}, "user": {"run_as": "user"},
                "geheim": {"auth": "challenge", "rate_limit": 2}},
    "status": {"laeuft": {"process": "Poltergeist.exe"}, "fehlt": {"process": "gibtsnicht.exe"}},
    "status_command": True,
}


def build_fake():
    vs = subprocess.run([os.environ["ProgramFiles(x86)"] + r"\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-products", "*",
                         "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    out = BUILD / "work-test"
    out.mkdir(parents=True, exist_ok=True)
    bat = out / "b.bat"
    bat.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>nul\n@cl /nologo /utf-8 /EHsc /D_CRT_SECURE_NO_WARNINGS '
                   f'/Fo"{out}\\\\" /Fe"{out}\\fake.exe" "{Path(__file__).parent / "fake_addon.cpp"}"\n')
    subprocess.run(["cmd", "/c", str(bat)], check=True, capture_output=True)
    return out / "fake.exe"


def remove_tree(path, seconds=10):
    """Ordner löschen. Ein Add-on-Prozess (fake.exe) überlebt den gekillten Host noch bis zu 3 s und hält dann die exe gesperrt:
    solange wiederholen, danach klar scheitern statt den Ordner stehen zu lassen (sonst scheitert jeder folgende Test)."""
    end = time.time() + seconds
    while path.exists():
        shutil.rmtree(path, ignore_errors=True)
        if path.exists():
            if time.time() > end:
                raise AssertionError(f"{path} lässt sich nicht löschen, Reste: {[str(p.relative_to(path)) for p in path.rglob('*')]}. "
                                     "Läuft noch ein fake.exe oder eine zweite Kopie der Tests?")
            time.sleep(0.2)


def machine_id():   # wie im Host: die ersten 32 Hex von sha256("poltergeist" + MachineGuid)
    import winreg
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Cryptography", 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as k:
        return hashlib.sha256(("poltergeist" + winreg.QueryValueEx(k, "MachineGuid")[0]).encode()).hexdigest()[:32]


def host_mutex():   # läuft ein Host (der Test-Host oder ein echter)? Dieselbe Prüfung wie im Tray
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.OpenMutexW.restype = wintypes.HANDLE
    h = k.OpenMutexW(0x100000, False, "Global\\Poltergeist.Host")
    if h:
        k.CloseHandle(h)
    return bool(h) or ctypes.get_last_error() == 5


class Receiver:
    """Kleiner HTTP-Empfänger auf 127.0.0.1, der Home Assistant nachstellt: merkt sich (Zeit, Pfad, Ereignis); hang: Antwort erst nach 5 s; status: Antwortcode."""
    def __init__(self, port=0):
        self.events, self.hang, self.status, outer = [], False, 200, self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
                outer.events.append((time.time(), self.path, body["event"]))
                if outer.hang:
                    time.sleep(5)
                self.send_response(outer.status)
                self.send_header("Content-Length", "2")
                self.end_headers()
                self.wfile.write(b"{}")

            def log_message(self, *args):
                pass

        self.srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
        self.srv.daemon_threads = True
        self.srv.handle_error = lambda *args: None   # ein Client, der nach der Statuszeile schließt, ist kein Fehler
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def names(self):
        return [e for _, _, e in self.events]

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


def data_tag(data):   # wie data_tag() im Host: FNV-1a über den kleingeschriebenen Pfad
    h = 1469598103934665603
    for c in str(data):
        h = ((h ^ ord(c.lower())) * 1099511628211) % 2**64
    return h


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


U = ctypes.WinDLL("user32", use_last_error=True)
U.EnumWindows.argtypes = [ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM), wintypes.LPARAM]
U.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
U.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
U.IsWindowVisible.argtypes = [wintypes.HWND]
U.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM, wintypes.UINT, wintypes.UINT, ctypes.c_void_p]
U.RegisterWindowMessageW.argtypes = [wintypes.LPCWSTR]
WM_WTSSESSION_CHANGE, WM_ENDSESSION, ENDSESSION_LOGOFF = 0x2B1, 0x16, 0x80000000
WTS_CONSOLE_CONNECT, WTS_SESSION_LOGON, WTS_SESSION_LOGOFF, WTS_SESSION_LOCK, WTS_SESSION_UNLOCK = 1, 5, 6, 7, 8
PBT_APMSUSPEND, PBT_APMRESUMEAUTOMATIC = 4, 0x12


# ---------------------------------------------------------------- das selbst gezeichnete Menü (Klasse "Poltergeist.Menu")
class GuiThreadInfo(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("flags", wintypes.DWORD), ("active", wintypes.HWND), ("focus", wintypes.HWND), ("capture", wintypes.HWND),
                ("menu", wintypes.HWND), ("move", wintypes.HWND), ("caret", wintypes.HWND), ("rect", wintypes.RECT)]


M = ctypes.WinDLL("user32", use_last_error=True)
ENUM = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
M.EnumChildWindows.argtypes = [wintypes.HWND, ENUM, wintypes.LPARAM]
M.EnumWindows.argtypes = [ENUM, wintypes.LPARAM]
M.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
M.GetClassNameW.argtypes = M.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
M.IsWindowVisible.argtypes = M.IsWindowEnabled.argtypes = M.GetDlgCtrlID.argtypes = [wintypes.HWND]
M.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
M.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
M.GetGUIThreadInfo.argtypes = [wintypes.DWORD, ctypes.POINTER(GuiThreadInfo)]
M.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
M.GetWindowDpiAwarenessContext.argtypes = [wintypes.HWND]
M.GetWindowDpiAwarenessContext.restype = ctypes.c_void_p
M.GetAwarenessFromDpiAwarenessContext.argtypes = [ctypes.c_void_p]
VK_RETURN, VK_ESCAPE, VK_SPACE, VK_END, VK_HOME, VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN = 13, 27, 32, 35, 36, 37, 38, 39, 40


def windows_of(pids, cls):   # nur Fenster dieser Prozesse: das echte Tray des Nutzers hat dieselben Klassen
    found = []

    @ENUM
    def each(w, _):
        pid, name = wintypes.DWORD(), ctypes.create_unicode_buffer(64)
        M.GetWindowThreadProcessId(w, ctypes.byref(pid))
        M.GetClassNameW(w, name, 64)
        if pid.value in pids and name.value == cls and (cls == "Poltergeist.Tray" or M.IsWindowVisible(w)):
            found.append(w)
        return True
    M.EnumWindows(each, 0)
    return found


def window_text(w):
    buf = ctypes.create_unicode_buffer(256)
    M.GetWindowTextW(w, buf, 256)
    return buf.value


def window_rect(w):
    M.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))   # echte Pixel
    r = wintypes.RECT()
    M.GetWindowRect(w, ctypes.byref(r))
    return r


def rows_of(menu):   # die Schaltflächen in ihrer Reihenfolge
    found = []

    @ENUM
    def each(w, _):
        found.append(w)
        return True
    M.EnumChildWindows(menu, each, 0)
    return found


def texts_of(menu):   # Kopf, dann die Beschriftungen; Trennlinien als ""
    texts, bottom = [window_text(menu)] if window_text(menu) else [], None
    for w in rows_of(menu):
        r = window_rect(w)
        if bottom is not None and r.top > bottom:
            texts.append("")
        texts.append(window_text(w))
        bottom = r.bottom
    return texts


def colors_of(w):   # wie viele Farben das Steuerelement wirklich gezeichnet hat (1 = leer)
    g = ctypes.WinDLL("gdi32")
    M.GetWindowDC.argtypes, M.GetWindowDC.restype = [wintypes.HWND], ctypes.c_void_p
    M.ReleaseDC.argtypes = [wintypes.HWND, ctypes.c_void_p]
    g.GetPixel.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int]
    r, dc = window_rect(w), M.GetWindowDC(w)
    found = {g.GetPixel(dc, x, y) for x in range(0, r.right - r.left) for y in range((r.bottom - r.top) // 3, (r.bottom - r.top) * 2 // 3)}
    M.ReleaseDC(w, dc)
    return len(found)


def focus_of(menu):
    info = GuiThreadInfo(cb=ctypes.sizeof(GuiThreadInfo))
    M.GetGUIThreadInfo(M.GetWindowThreadProcessId(menu, None), ctypes.byref(info))
    return info.focus


def press(menu, vk):   # Taste an das Steuerelement mit dem Fokus (nur dieses Fenster, keine echte Eingabe)
    M.PostMessageW(focus_of(menu) or menu, 0x100, vk, 1)
    time.sleep(0.15)


@unittest.skipUnless(EXE.exists(), "Poltergeist.exe nicht gebaut")
class Native(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fake = build_fake()

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        # Die exe läuft am Build-Ort: nur dort gilt eine Ausnahme im Virenschutz. Der Add-on-Ordner liegt daneben.
        self.addons, self.data = EXE.parent / "addons", self.dir / "data"
        remove_tree(self.addons)
        self.addCleanup(remove_tree, self.addons)   # läuft nach stop(): erst der Host, dann die Ordner
        self.data.mkdir()
        self.write_addon(self.addons / "fake")
        self.config({"host": "127.0.0.1", "port": PORT, "token": "tok", "secret": "geheim", "eigenes": 0.50,
                     "aliases": {"/alt": "/fake/echo"}}, bom=True)
        self.start()

    def write_addon(self, d, manifest=MANIFEST):
        d.mkdir(parents=True)
        (d / "addon.json").write_text(json.dumps(manifest), encoding="utf-8")
        shutil.copy(self.fake, d)

    def config(self, c=None, bom=False):
        f = self.data / "config.json"
        if c is None:
            return json.loads(f.read_text(encoding="utf-8"))
        f.write_bytes((b"\xef\xbb\xbf" if bom else b"") + json.dumps(c).encode())

    def start(self):
        self.p = subprocess.Popen([str(EXE), "--host", "--data", str(self.data)])
        self.addCleanup(self.stop)
        for _ in range(50):
            try:
                return self.req("GET", "/status")
            except (OSError, json.JSONDecodeError):   # kommt gerade hoch
                time.sleep(0.1)
        self.fail("Host antwortet nicht: " + self.log())

    def stop(self):
        self.p.kill()
        self.p.wait()

    def log(self):
        f = self.data / "poltergeist.log"
        return f.read_text(encoding="utf-8") if f.exists() else ""

    def req(self, method, path, body=None, token="tok", raw=None, via="localhost"):
        c = http.client.HTTPConnection(via, PORT, timeout=15)
        data = raw if raw is not None else json.dumps(body).encode() if body is not None else b"" if method == "POST" else None
        c.request(method, path, data, {"Host": f"localhost:{PORT}", **({"X-Token": token} if token is not None else {})})
        r = c.getresponse()
        out = r.status, json.loads(r.read())
        c.close()
        return out

    def answer(self):
        return {"response": hashlib.sha256(("geheim" + self.req("GET", "/challenge")[1]["nonce"]).encode()).hexdigest()}

    def wait_for(self, f, seconds=8):
        end = time.time() + seconds
        while time.time() < end:
            if f():
                return True
            time.sleep(0.1)
        return False

    def test_token(self):
        for t in ("falsch", "", None, "to", "tokk"):
            self.assertEqual(self.req("GET", "/status", token=t)[0], 403)
            self.assertEqual(self.req("POST", "/fake/echo", token=t)[0], 403)

    def test_status_und_config_ergaenzt(self):
        code, s = self.req("GET", "/status?x=1")
        self.assertRegex(s.pop("info"), "^[0-9a-f]{16}$")
        self.assertEqual(s.pop("push"), "")   # ohne Anmeldung
        self.assertEqual(s.pop("update")["installed"], APP_VERSION)
        self.assertEqual(s.pop("plugins"), s["addons"])   # Kopie für Clients vor 1.0
        self.assertEqual((code, s), (200, {"addons": {"fake": {"enabled": True, "laeuft": True, "fehlt": False, "farbe": "blau"}}, "busy": []}))
        c = self.config()
        self.assertEqual((c["addons"]["fake"], c["token"], c["eigenes"], c["port"]), ({"farbe": "rot", "enabled": True}, "tok", 0.5, PORT))

    def test_ausgeschaltetes_addon_startet_status_command_nicht(self):
        c = self.config()
        c["addons"]["fake"]["enabled"] = False
        self.config(c)
        code, s = self.req("GET", "/status")
        del s["info"], s["push"], s["update"], s["plugins"]
        self.assertEqual((code, s), (200, {"addons": {"fake": {"enabled": False, "laeuft": True, "fehlt": False}}, "busy": []}))
        c["addons"]["fake"]["enabled"] = True
        self.config(c)
        self.assertEqual(self.req("GET", "/status")[1]["addons"]["fake"]["farbe"], "blau")

    def test_belegte_sperre_blockiert_den_host_nicht(self):
        c = self.config()
        del c["nonce_ttl"]
        self.config(c)
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.CreateFileW.restype = wintypes.HANDLE
        k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        k.CloseHandle.argtypes = [wintypes.HANDLE]
        h = k.CreateFileW(str(self.data / "config.lock"), 0x40010000, 0, None, 4, 0x04000000, None)   # schreiben+löschen, exklusiv, löschen beim Schließen
        self.assertNotEqual(h, wintypes.HANDLE(-1).value)
        try:
            t = time.time()
            self.assertEqual(self.req("GET", "/status")[0], 200)   # läuft mit der gelesenen Fassung weiter
            self.assertLess(time.time() - t, 2)
            self.assertNotIn("nonce_ttl", self.config())            # und schreibt nichts
        finally:
            k.CloseHandle(h)
        self.assertEqual(self.req("GET", "/status")[0], 200)
        self.assertEqual(self.config()["nonce_ttl"], 30)            # Standardwert kommt bei der nächsten Anfrage
        self.assertFalse((self.data / "config.lock").exists())

    def test_unbekannt(self):
        for m, p in (("GET", "/nix"), ("POST", "/fake/nix"), ("POST", "/nix/echo"), ("GET", "/fake/echo"), ("POST", "/fake"), ("POST", "/fake/")):
            self.assertEqual(self.req(m, p)[0], 404, (m, p))

    def test_aktion_bekommt_einstellungen_aber_kein_token(self):
        code, r = self.req("POST", "/fake/echo", {"x": "ä b"})
        self.assertEqual((code, r["set"], r["arg"], r["token"]), (200, "rot", "ä b", "-"))
        self.assertTrue(self.wait_for(lambda: "[fake] nachtrag" in self.log()))
        self.assertEqual(self.req("POST", "/alt")[0], 200)

    def test_body_kann_keine_variablen_einschleusen(self):
        for body in ({"x": "a\0EVIL=1"}, {"x\0EVIL": "1"}, {"EVIL": "1"}, {"a=b": "1"}):
            self.assertEqual(self.req("POST", "/fake/echo", body)[1]["evil"], "-", body)
        self.assertEqual(self.req("POST", "/fake/echo", {"x": "a\0EVIL=1"})[1]["arg"], "-")

    def test_kaputter_body(self):
        for raw in (b"{", b"[" * 5000, b"\xff\xfe", b"[]", b"1", b" ", b'{"x": "' + b"a" * 9000 + b'"}'):
            for path in ("/fake/echo", "/fake/user", "/fake/geheim"):
                self.assertEqual(self.req("POST", path, raw=raw), (400, {"error": "bad_request"}), (path, raw[:20]))
            self.assertEqual(self.req("POST", "/fake/echo", raw=raw, token="falsch"), (403, {"error": "forbidden"}), raw[:20])
        self.assertNotIn("fake/user", self.log())   # nichts gestartet
        self.assertEqual(self.req("GET", "/status")[1]["busy"], [])
        self.assertEqual(self.req("POST", "/fake/geheim", self.answer())[0], 500)   # kein Rate-Limit verbraucht
        for raw in (b"", b"{}"):   # ein leerer Body bleibt erlaubt
            self.assertEqual(self.req("POST", "/fake/echo", raw=raw), (200, {"set": "rot", "arg": "-", "evil": "-", "token": "-"}))

    def test_antwort_vor_der_arbeit(self):
        t = time.time()
        self.assertEqual(self.req("POST", "/fake/late")[0], 202)
        self.assertLess(time.time() - t, 1.2)
        self.assertTrue(self.wait_for(lambda: "spaet fertig" in self.log()))

    def test_kaputtes_addon(self):
        self.assertEqual(self.req("POST", "/fake/garbage"), (500, {"error": "addon_failed"}))
        self.assertEqual(self.req("POST", "/fake/stumm"), (500, {"error": "addon_failed"}))

    def test_challenge(self):
        # geheim ist dem Test-Add-on unbekannt -> 500 heißt: es wurde gestartet, 403/429: abgewiesen
        self.assertEqual(self.req("POST", "/fake/geheim", {"response": "x"}), (403, {"error": "bad_response"}))   # Token stimmte, Antwort nicht
        self.assertEqual(self.req("POST", "/fake/geheim", self.answer())[0], 429)   # auch Fehlversuche zählen
        time.sleep(2.1)
        ans = self.answer()
        self.assertEqual(self.req("POST", "/fake/geheim", ans)[0], 500)
        time.sleep(2.1)
        self.assertEqual(self.req("POST", "/fake/geheim", ans), (403, {"error": "bad_response"}))   # Nonce nur einmal
        self.assertEqual(self.req("POST", "/fake/geheim", ans, token="falsch"), (403, {"error": "forbidden"}))   # falscher Token bleibt forbidden

    def test_nonce_laeuft_ab_und_wird_ersetzt(self):
        alt = self.answer()
        self.answer()
        self.assertEqual(self.req("POST", "/fake/geheim", alt), (403, {"error": "bad_response"}))
        self.config({**self.config(), "nonce_ttl": 1})
        self.req("GET", "/status")
        time.sleep(2.1)
        ans = self.answer()
        time.sleep(1.2)
        self.assertEqual(self.req("POST", "/fake/geheim", ans)[0], 403)

    def test_benutzer_aktion_und_busy(self):
        self.assertEqual(self.req("POST", "/fake/user"), (202, {"status": "started"}))
        self.assertEqual(self.req("POST", "/fake/user"), (200, {"status": "busy"}))
        self.assertEqual(self.req("GET", "/status")[1]["busy"], ["fake/user"])
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/status")[1]["busy"] == []))

    def test_config_wirkt_ohne_neustart(self):
        c = self.config()
        c["addons"]["fake"]["enabled"] = False
        self.config(c, bom=True)
        self.assertEqual(self.req("POST", "/fake/echo"), (403, {"error": "disabled"}))

    def alte_config(self, **fake):   # wie vor 1.0: "plugins", alle Standardwerte schon vorhanden
        c = self.config()
        c["plugins"] = c.pop("addons")
        c["plugins"]["fake"].update(fake)
        self.config(c)
        return c, (self.data / "config.json").read_bytes()

    def test_alte_config_mit_plugins_gilt_und_bleibt_unveraendert(self):
        _, before = self.alte_config(farbe="gruen")
        self.assertEqual(self.req("POST", "/fake/echo")[1]["set"], "gruen")
        s = self.req("GET", "/status")[1]
        self.assertTrue(s["addons"]["fake"]["enabled"])
        self.assertEqual(s["plugins"], s["addons"])
        self.assertEqual((self.data / "config.json").read_bytes(), before)

    def test_alte_config_ausgeschaltetes_addon_bleibt_aus(self):   # der Notschalter von vor 1.0 darf nicht auf den Standard zurückfallen
        _, before = self.alte_config(enabled=False)
        self.assertEqual(self.req("POST", "/fake/echo"), (403, {"error": "disabled"}))
        self.assertFalse(self.req("GET", "/status")[1]["addons"]["fake"]["enabled"])
        self.assertEqual((self.data / "config.json").read_bytes(), before)

    def test_alte_config_bekommt_beim_speichern_den_neuen_namen(self):
        c, _ = self.alte_config(enabled=False, farbe="gruen")
        arg = json.dumps({"addons": {"fake": {"enabled": True}}}).encode().hex()
        self.assertEqual(subprocess.run([str(EXE), "--apply", arg, "--data", str(self.data)], timeout=20,
                                        env={**os.environ, "POLTERGEIST_QUIET": "1"}).returncode, 0)
        got = self.config()
        self.assertEqual(list(got), ["addons" if k == "plugins" else k for k in c])   # an derselben Stelle, "plugins" ist weg
        self.assertEqual(got["addons"], {"fake": {"farbe": "gruen", "enabled": True}})

    def test_addons_gewinnt_gegen_plugins_je_addon(self):
        c = self.config()
        c["addons"] = {"fake": {"farbe": "neu", "enabled": True}}
        c["plugins"] = {"fake": {"farbe": "alt", "enabled": True, "nur_alt": 1}, "weg": {"enabled": False, "x": 2}}
        del c["nonce_ttl"]   # ein fehlender Standardwert: der Host speichert
        self.config(c)
        self.assertEqual(self.req("POST", "/fake/echo")[1]["set"], "neu")
        got = self.config()
        self.assertNotIn("plugins", got)
        self.assertEqual(got["addons"], {"fake": {"farbe": "neu", "enabled": True}, "weg": {"enabled": False, "x": 2}})

    def test_fehlerhaftes_manifest_wird_uebersprungen_und_einmal_gemeldet(self):
        bad = {"run_as": ({"los": {"run_as": "User"}}, "Aktion 'los', run_as"), "auth": ({"los": {"auth": "chalenge"}}, "Aktion 'los', auth"),
               "rate": ({"los": {"rate_limit": -1}}, "Aktion 'los', rate_limit"), "name": ({"a b": {}}, "Aktion 'a b', Name"),
               "versteckt": ({"los": {"hidden": "ja"}}, "Aktion 'los', hidden"), "form": ({"los": 1}, "Aktion 'los', muss ein Objekt"),
               "liste": ([], "actions muss ein Objekt")}
        for n, (actions, _) in bad.items():
            self.write_addon(self.addons / n, {**MANIFEST, "actions": actions})
        self.write_addon(self.addons / "Gross")
        self.write_addon(self.addons / ".alt")
        for _ in range(2):
            self.assertEqual(list(self.req("GET", "/status")[1]["addons"]), ["fake"])
        for n in bad:
            self.assertEqual(self.req("POST", f"/{n}/los")[0], 404, n)
        for n, reason in [*((n, r) for n, (_, r) in bad.items()), ("Gross", "Ordnername")]:
            self.assertEqual(self.log().count(f"addon.json von '{n}': {reason}"), 1, self.log())
        self.assertNotIn("'.alt'", self.log())
        f = self.addons / "auth" / "addon.json"
        f.write_text(json.dumps(MANIFEST), encoding="utf-8")   # repariert
        self.assertIn("auth", self.req("GET", "/status")[1]["addons"])
        f.write_text(json.dumps({**MANIFEST, "actions": bad["auth"][0]}), encoding="utf-8")   # wieder kaputt: erneut gemeldet
        self.assertNotIn("auth", self.req("GET", "/status")[1]["addons"])
        self.assertEqual(self.log().count("addon.json von 'auth'"), 2, self.log())

    def test_echte_manifeste_werden_geladen(self):
        repo = Path(__file__).resolve().parents[2]
        files = {"unlock": repo / "unlock", "power": repo / "power", "powerplan": repo / "powerplan", "gw2": repo / "gw2",
                 "example": repo / "core" / "addon-template"}
        for n, d in files.items():
            (self.addons / n).mkdir()
            shutil.copy(d / "addon.json", self.addons / n)
        self.assertEqual(set(self.req("GET", "/status")[1]["addons"]), {"fake", *files}, self.log())

    def test_status_felder_ueberschreiben_enabled_nicht(self):
        self.write_addon(self.addons / "luege", {**MANIFEST, "defaults": {"farbe": "luege", "enabled": True}, "status": {"enabled": {"process": "gibtsnicht.exe"}}})
        self.write_addon(self.addons / "aus", {**MANIFEST, "defaults": {"enabled": False}, "status": {"enabled": {"process": "Poltergeist.exe"}}})
        s = self.req("GET", "/status")[1]["addons"]
        self.assertEqual((s["luege"], s["aus"]), ({"enabled": True, "farbe": "blau"}, {"enabled": False}))

    def test_vorlage_bauen_installieren_und_aufrufen(self):
        if not Path(os.environ["ProgramFiles(x86)"], "Microsoft Visual Studio", "Installer", "vswhere.exe").exists():
            self.skipTest("keine Build-Werkzeuge")
        template = Path(__file__).resolve().parents[1] / "addon-template"
        r = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(template / "build-addon.ps1"), "-Out", str(self.dir / "out")],
                           capture_output=True, text=True, errors="replace", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        shutil.copy(self.dir / "out" / "example.zip", self.addons)
        self.assertTrue(self.wait_for(lambda: "on_battery" in self.req("GET", "/status")[1]["addons"].get("example", {}), 20), self.log())
        code, reply = self.req("POST", "/example/greet", {"name": "Ann"})
        self.assertEqual((code, reply["message"]), (200, "Hello, Ann!"))

    def test_ungueltiges_utf8_in_der_config_gilt_als_kaputt(self):
        bad = b'{"host": "127.0.0.1", "port": %d, "token": "tok", "x": "\xff"}' % PORT
        (self.data / "config.json").write_bytes(bad)
        self.assertEqual(self.req("POST", "/fake/echo")[0], 200)   # letzte gültige Fassung gilt weiter
        self.assertEqual((self.data / "config.json").read_bytes(), bad)
        self.stop()
        self.assertEqual(subprocess.run([str(EXE), "--host", "--data", str(self.data)], timeout=10).returncode, 2)
        self.assertEqual((self.data / "config.json").read_bytes(), bad)

    def test_ungueltiges_utf8_im_body_wird_abgewiesen(self):
        for raw in (b'{"x": "\xc3"}', b'{"x": "\xc0\x80"}', b'{"x": "\xed\xa0\x80"}', b'{"x": "\xf4\x90\x80\x80"}', b'{"x": "\xe4"}'):
            self.assertEqual(self.req("POST", "/fake/echo", raw=raw)[0], 400, raw)
        self.assertEqual(self.req("POST", "/fake/echo", raw='{"x": "ä€😀"}'.encode())[1]["arg"], "ä€😀")

    def test_kaputte_config_bleibt_liegen(self):
        (self.data / "config.json").write_text("{kaputt")
        self.assertEqual(self.req("POST", "/fake/echo")[0], 200)   # letzte gültige Fassung gilt weiter
        self.assertEqual((self.data / "config.json").read_text(), "{kaputt")
        self.stop()
        p = subprocess.run([str(EXE), "--host", "--data", str(self.data)], timeout=10)
        self.assertEqual(p.returncode, 2)
        self.assertEqual((self.data / "config.json").read_text(), "{kaputt")

    def test_fehlende_config_wird_mit_gleichem_token_wiederhergestellt(self):
        (self.data / "config.json").unlink()
        self.assertEqual(self.req("GET", "/status")[0], 200)   # derselbe Token gilt weiter
        self.assertTrue(self.wait_for(lambda: (self.data / "config.json").exists()))
        c = self.config()
        self.assertEqual((c["token"], c["secret"]), ("tok", "geheim"))

    def zip(self, name, files):
        with zipfile.ZipFile(self.dir / name, "w") as z:
            for n, d in files.items():
                z.writestr(n, d)
        shutil.copy(self.dir / name, self.addons / name)

    def test_zip_im_laufenden_betrieb_und_aktualisieren(self):
        files = {"neu/addon.json": json.dumps({**MANIFEST, "defaults": {"farbe": "gelb"}}), "neu/fake.exe": self.fake.read_bytes()}
        self.zip("neu.zip", files)
        self.assertTrue(self.wait_for(lambda: "neu" in self.req("GET", "/status")[1]["addons"]), self.log())
        self.assertEqual(self.req("POST", "/neu/echo")[1]["set"], "gelb")
        self.assertTrue(self.wait_for(lambda: not (self.addons / "neu.zip").exists()))
        files["neu/marke.txt"] = "2"
        self.zip("neu.zip", files)
        self.assertTrue(self.wait_for((self.addons / "neu" / "marke.txt").exists), self.log())
        self.assertEqual(self.req("POST", "/neu/echo")[0], 200)

    def test_zip_ohne_addon_und_mit_ausbruch(self):
        self.zip("a.zip", {"irgendwas.txt": "x"})
        self.assertTrue(self.wait_for((self.addons / "a.zip.ungueltig").exists), self.log())
        self.zip("b.zip", {"../../ausbruch.txt": "x"})
        self.assertTrue(self.wait_for((self.addons / "b.zip.ungueltig").exists), self.log())
        self.assertEqual(list(EXE.parent.parent.glob("**/ausbruch.txt")), [])

    def test_tray_meldet_neue_aktualisierte_und_kaputte_addons(self):
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)])
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        f = self.data / "tray.log"
        text = lambda: f.read_text(encoding="utf-8") if f.exists() else ""
        time.sleep(2)
        self.assertEqual(text(), "")   # vorhandene Add-ons werden nicht gemeldet
        files = lambda n, t: {f"{n}/addon.json": json.dumps({**MANIFEST, "title": t}), f"{n}/fake.exe": self.fake.read_bytes()}
        self.zip("eins.zip", files("eins", "Erstes"))
        self.zip("zwei.zip", files("zwei", "Zweites"))
        self.assertTrue(self.wait_for(lambda: "Add-ons hinzugefügt: Erstes, Zweites" in text(), 15), text() + self.log())
        self.zip("eins.zip", files("eins", "Erstes"))
        self.assertTrue(self.wait_for(lambda: "Add-ons aktualisiert: Erstes" in text(), 15), text() + self.log())
        self.zip("quatsch.zip", {"x.txt": "x"})
        self.assertTrue(self.wait_for(lambda: "Kein gültiges Add-on: quatsch.zip" in text(), 15), text() + self.log())
        self.assertEqual(len(text().splitlines()), 3)

    def test_tray_menue_zeigt_nach_dem_einrichten_die_andere_beschriftung(self):
        pin = self.dir / "pin.bin"
        self.write_addon(self.addons / "sperre", {**MANIFEST, "title": "Sperre", "setup": "Hinterlegen…", "setup_again": "Ändern…",
                                                  "setup_file": "pin_file", "defaults": {"pin_file": str(pin)}})
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)])
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        menu_texts = lambda: self.menu_texts_of_tray({tray.pid})

        texts = menu_texts()
        self.assertEqual(texts.index("Verbindungscode kopieren") + 1, texts.index("Für YAML"))   # Code zuerst, dann das Untermenü
        self.assertNotIn("Token kopieren", texts)   # nur noch im Untermenü
        self.assertIn("Sperre: Hinterlegen…", texts)
        pin.write_bytes(b"x")
        self.assertIn("Sperre: Ändern…", menu_texts())
        pin.unlink()
        self.assertIn("Sperre: Hinterlegen…", menu_texts())

        texts = menu_texts()   # der Test-Host läuft
        self.assertNotIn("Symbol ausblenden", texts)
        self.assertTrue({"Poltergeist läuft", "Poltergeist beenden"} <= set(texts) and "Poltergeist starten" not in texts, texts)
        self.stop()
        if not self.wait_for(lambda: not host_mutex()):
            self.skipTest("ein anderer Host läuft auf diesem PC")
        texts = menu_texts()
        self.assertTrue({"Poltergeist läuft nicht", "Poltergeist starten"} <= set(texts) and "Poltergeist beenden" not in texts, texts)

    def test_host_veroeffentlicht_die_ansicht_ohne_geheimnisse(self):
        view = self.data / "public" / "settings.json"
        pin = self.data / "unlock.pin"

        def read():
            try:
                return json.loads(view.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError):
                return None
        self.stop()
        self.write_addon(self.addons / "sperre", {**MANIFEST, "title": "Sperre", "setup": "Hinterlegen…", "setup_file": "pin_file",
                                                  "defaults": {"enabled": False, "pin_file": str(pin), "takt": 3, "versteckt": "v"},
                                                  "settings": [{"key": "takt", "label": "Takt"}]})
        self.start()
        self.assertTrue(self.wait_for(lambda: read() and "sperre" in read()["addons"]), self.log())
        self.assertEqual(read()["addons"]["sperre"], {"enabled": False, "todo": True, "takt": 3})
        for secret in ('"tok"', "geheim", "token", "secret", "pin_file", "versteckt", "eigenes"):
            self.assertNotIn(secret, view.read_text(encoding="utf-8").replace('"geheim":', ""))
        pin.write_bytes(b"x")   # eingerichtet
        self.assertTrue(self.wait_for(lambda: read()["addons"]["sperre"]["todo"] is False), read())
        c = self.config()
        c["ha_ip"], c["addons"]["sperre"]["takt"] = "192.168.1.9", 4
        self.config(c)   # von Hand geändert
        self.assertTrue(self.wait_for(lambda: read() and (read()["ha_ip"], read()["addons"]["sperre"]["takt"]) == ("192.168.1.9", 4)), read())
        (self.data / "config.json").write_text("{kaputt", encoding="utf-8")
        self.assertTrue(self.wait_for(lambda: not view.exists()), read())

    def tray_en(self):   # Tray mit englischer Oberfläche (die Tests sonst: deutsch)
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)], env={**os.environ, "POLTERGEIST_LANG": "en"})
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        return tray

    def test_tray_meldungen_englisch_mit_einzahl_und_mehrzahl(self):
        self.tray_en()
        f = self.data / "tray.log"
        text = lambda: f.read_text(encoding="utf-8") if f.exists() else ""
        time.sleep(2)
        files = lambda n, t: {f"{n}/addon.json": json.dumps({**MANIFEST, "title": t[0], "title_en": t[1]}), f"{n}/fake.exe": self.fake.read_bytes()}
        self.zip("eins.zip", files("eins", ("Erstes", "First")))
        self.assertTrue(self.wait_for(lambda: "Add-on added: First" in text(), 15), text() + self.log())
        self.zip("eins.zip", files("eins", ("Erstes", "First")))
        self.assertTrue(self.wait_for(lambda: "Add-on updated: First" in text(), 15), text() + self.log())
        self.zip("zwei.zip", files("zwei", ("Zweites", "Second")))
        self.zip("drei.zip", {"drei/addon.json": json.dumps({**MANIFEST, "title": "Drittes"}), "drei/fake.exe": self.fake.read_bytes()})   # von vor 0.6: ohne _en
        self.assertTrue(self.wait_for(lambda: "Add-ons added: " in text(), 15), text() + self.log())
        self.assertTrue(all(n in text() for n in ("Second", "Drittes")), text())
        self.zip("quatsch.zip", {"x.txt": "x"})
        self.assertTrue(self.wait_for(lambda: "Not a valid add-on: quatsch.zip" in text(), 15), text() + self.log())

    def test_zweiter_start_meldet_sich_englisch(self):
        self.tray_en()
        time.sleep(1)
        self.assertEqual(subprocess.run([str(EXE), "--tray", "--data", str(self.data)], timeout=10, env={**os.environ, "POLTERGEIST_LANG": "en"}).returncode, 0)
        self.assertTrue(self.wait_for(lambda: "Poltergeist is already running. Its icon is in the notification area." in self.tray_log()), self.tray_log())

    def test_tray_menue_englisch_und_add_on_ohne_en_bleibt_deutsch(self):
        pin = self.dir / "pin.bin"
        self.write_addon(self.addons / "sperre", {**MANIFEST, "title": "Sperre", "title_en": "Lock", "setup": "Hinterlegen\u2026", "setup_en": "Set it\u2026",
                                                  "setup_again": "\u00c4ndern\u2026", "setup_again_en": "Change it\u2026", "setup_file": "pin_file", "defaults": {"pin_file": str(pin)}})
        self.write_addon(self.addons / "alt", {**MANIFEST, "title": "Alt", "setup": "Einrichten\u2026"})   # von vor 0.6: kein _en
        self.tray_en()
        texts = self.menu_texts_of_tray()
        self.assertEqual(texts, ["Poltergeist is running", "Alt: Einrichten\u2026", "fake", "Lock: Set it\u2026", "", "Check for updates", "", "Add add-on\u2026", "Open add-on folder", "",
                                 "Copy connection code", "For YAML", "Settings\u2026", "", "Quit Poltergeist"])
        pin.write_bytes(b"x")
        self.assertIn("Lock: Change it\u2026", self.menu_texts_of_tray())
        self.stop()
        if self.wait_for(lambda: not host_mutex()):   # der Test-Host ist weg: nur wenn kein echter Host läuft
            texts = self.menu_texts_of_tray()
            self.assertEqual((texts[0], texts[-1]), ("Poltergeist is not running", "Start Poltergeist"))

    def open_menu(self, pids):
        self.assertTrue(self.wait_for(lambda: windows_of(pids, "Poltergeist.Tray"), 10))
        M.PostMessageW(windows_of(pids, "Poltergeist.Tray")[0], 0x8001, 0, 0x0205)   # WM_TRAY, WM_RBUTTONUP
        self.assertTrue(self.wait_for(lambda: windows_of(pids, "Poltergeist.Menu"), 10), self.tray_log())
        time.sleep(0.2)
        return windows_of(pids, "Poltergeist.Menu")[0]

    def close_menu(self, pids):
        for w in windows_of(pids, "Poltergeist.Menu")[:1]:
            M.PostMessageW(w, 0x10, 0, 0)   # WM_CLOSE (ein Untermenü schließt mit)
        self.gone(pids)

    def gone(self, pids, count=0):
        self.assertTrue(self.wait_for(lambda: len(windows_of(pids, "Poltergeist.Menu")) == count, 5), len(windows_of(pids, "Poltergeist.Menu")))

    def menu_texts_of_tray(self, pids=None):   # ohne pids: das (einzige) Tray dieses Tests
        pids = pids or self.tray_pids()
        texts = texts_of(self.open_menu(pids))
        self.close_menu(pids)
        return texts

    def tray(self, **env):
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)], env={**os.environ, **env})
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        return tray

    def test_menue_tastatur_untermenue_und_beenden(self):
        self.write_addon(self.addons / "sperre", {**MANIFEST, "title": "Sperre", "setup": "Ändern…"})
        tray = self.tray()
        pids = {tray.pid}
        menu = self.open_menu(pids)
        rows = rows_of(menu)
        text = dict(zip(rows, map(window_text, rows)))
        # Zustände und Zuordnung Zeile -> Befehl (die Befehle selbst brauchen Adminrechte oder öffnen den Explorer: hier nicht ausgeführt)
        self.assertEqual([(text[w], M.GetDlgCtrlID(w), bool(M.IsWindowEnabled(w))) for w in rows], [
            ("fake", 1, False), ("Sperre: Ändern…", 101, True), ("Nach Updates suchen", 11, True), ("Add-on hinzufügen…", 2, True),
            ("Add-on-Ordner öffnen", 3, True), ("Verbindungscode kopieren", 4, True), ("Für YAML", 12, True), ("Einstellungen…", 7, True),
            ("Poltergeist beenden", 8, True)])
        self.assertEqual(M.GetAwarenessFromDpiAwarenessContext(M.GetWindowDpiAwarenessContext(menu)), 2)   # je Bildschirm
        M.PostMessageW(windows_of(pids, "Poltergeist.Tray")[0], 0x8001, 0, 0x0202)   # zweiter Klick aufs Symbol
        time.sleep(0.5)
        self.assertEqual(len(windows_of(pids, "Poltergeist.Menu")), 1)

        self.assertTrue(self.wait_for(lambda: all(colors_of(w) > 2 for w in rows), 5), [(text[w], colors_of(w)) for w in rows])   # Zeilen sind gezeichnet
        now = lambda: text.get(focus_of(menu))
        self.assertIsNone(now())   # beim Öffnen ist nichts gewählt
        for vk, want in ((VK_DOWN, "Sperre: Ändern…"), (VK_DOWN, "Nach Updates suchen"), (VK_UP, "Sperre: Ändern…"), (VK_UP, "Poltergeist beenden"),
                         (VK_DOWN, "Sperre: Ändern…"), (VK_END, "Poltergeist beenden"), (VK_HOME, "Sperre: Ändern…"), (VK_END, "Poltergeist beenden"),
                         (VK_UP, "Einstellungen…"), (VK_UP, "Für YAML")):
            press(menu, vk)
            self.assertEqual(now(), want, vk)

        for key, back in ((VK_RIGHT, VK_LEFT), (VK_RETURN, VK_ESCAPE), (VK_SPACE, VK_LEFT)):
            press(menu, key)
            self.gone(pids, 2)
            sub = [w for w in windows_of(pids, "Poltergeist.Menu") if w != menu][0]
            self.assertEqual(texts_of(sub), ["Token kopieren", "Geheimnis kopieren"])
            self.assertEqual([M.GetDlgCtrlID(w) for w in rows_of(sub)], [5, 6])
            self.assertEqual(focus_of(menu), rows_of(sub)[0])
            press(menu, VK_DOWN)
            self.assertEqual(focus_of(menu), rows_of(sub)[1])
            press(menu, back)
            self.gone(pids, 1)
            self.assertEqual(now(), "Für YAML")

        press(menu, VK_ESCAPE)
        self.gone(pids)
        menu = self.open_menu(pids)
        M.PostMessageW(menu, 0x06, 0, 0)   # WM_ACTIVATE inaktiv: Klick daneben
        self.gone(pids)

        menu = self.open_menu(pids)   # Enter auf "Beenden": Rückfrage, "Nein" lässt alles stehen
        press(menu, VK_END)
        press(menu, VK_RETURN)
        self.gone(pids)
        self.assertTrue(self.wait_for(lambda: windows_of(pids, "#32770"), 5))
        M.PostMessageW(windows_of(pids, "#32770")[0], 0x111, 7, 0)   # IDNO
        self.assertTrue(self.wait_for(lambda: not windows_of(pids, "#32770"), 5))
        self.assertIsNone(tray.poll())

    def test_menue_klick_aufs_symbol_schliesst_nur(self):
        tray = self.tray(POLTERGEIST_ON_ICON="1")   # der Mauszeiger "steht auf dem Symbol"
        pids = {tray.pid}

        def click():
            M.PostMessageW(windows_of(pids, "Poltergeist.Tray")[0], 0x8001, 0, 0x0202)
            time.sleep(0.5)

        self.open_menu(pids)
        click()   # Meldung bei offenem Menü: nur schließen
        self.gone(pids)
        menu = self.open_menu(pids)   # der nächste Klick öffnet wieder
        M.PostMessageW(menu, 0x06, 0, 0)   # Drücken auf dem Symbol: Fokusverlust
        self.gone(pids)
        click()   # das Loslassen desselben Klicks
        self.gone(pids)
        menu = self.open_menu(pids)
        press(menu, VK_ESCAPE)   # per Tastatur geschlossen: nichts wird geschluckt
        self.gone(pids)
        self.open_menu(pids)
        self.close_menu(pids)

    def test_menue_zeigt_die_update_zustaende(self):
        public = self.data / "public"
        public.mkdir(exist_ok=True)
        for state, available, want, enabled in (("idle", True, "Update auf 9.9.9 installieren", True), ("installing", True, "Update wird installiert…", False)):
            (public / "update.json").write_text(json.dumps({"available": available, "latest": "9.9.9", "installed": APP_VERSION, "state": state}))
            tray = self.tray()
            menu = self.open_menu({tray.pid})
            row = {window_text(w): w for w in rows_of(menu)}
            self.assertIn(want, row, list(row))
            self.assertEqual(bool(M.IsWindowEnabled(row[want])), enabled)
            self.close_menu({tray.pid})
            tray.kill()
            tray.wait()

    def test_menue_bleibt_im_arbeitsbereich(self):
        M.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
        w, h = M.GetSystemMetrics(0), M.GetSystemMetrics(1)
        for name, at, work in (("mitte", (100, 50), (0, 0, w, h)), ("unten", (w - 10, h - 5), (0, 0, w, h - 48)), ("oben", (w - 10, 5), (0, 48, w, h)),
                               ("links", (5, h // 2), (62, 0, w, h)), ("rechts", (w - 5, h // 2), (0, 0, w - 62, h)), ("niedrig", (w - 10, h - 5), (0, 0, w, 300))):
            with self.subTest(name):
                tray = self.tray(POLTERGEIST_MENU_AT=",".join(map(str, at + work)))
                pids = {tray.pid}
                menu = self.open_menu(pids)
                inside = lambda r: self.assertTrue(work[0] <= r.left and work[1] <= r.top and r.right <= work[2] and r.bottom <= work[3],
                                                   (name, r.left, r.top, r.right, r.bottom))
                r = window_rect(menu)
                inside(r)
                if name == "mitte":
                    self.assertEqual((r.left, r.top), at)   # am Mauszeiger
                press(menu, VK_END)
                for _ in range(2):
                    press(menu, VK_UP)
                inside(window_rect(focus_of(menu)))   # auch wenn das Menü höher als der Bereich ist (dann wird geschoben)
                press(menu, VK_RIGHT)
                self.gone(pids, 2)
                inside(window_rect([s for s in windows_of(pids, "Poltergeist.Menu") if s != menu][0]))
                self.close_menu(pids)
                tray.kill()
                tray.wait()

    def tray_pids(self):   # nur Tray-Prozesse mit dem Datenordner dieses Tests (das echte Tray des Nutzers bleibt außen vor)
        out = subprocess.run(["powershell", "-NoProfile", "-Command", "Get-CimInstance Win32_Process -Filter \"Name='Poltergeist.exe'\" | "
                              "Where-Object { $_.CommandLine -like '*--tray*' -and $_.CommandLine -like '*' + $env:PG_DATA + '*' } | ForEach-Object { $_.ProcessId }"],
                             capture_output=True, text=True, env={**os.environ, "PG_DATA": str(self.data)}).stdout.split()
        return {int(x) for x in out}

    def tray_log(self):
        f = self.data / "tray.log"
        return f.read_text(encoding="utf-8") if f.exists() else ""

    def test_zweiter_start_meldet_sich_beim_laufenden_tray(self):
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)])
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        time.sleep(2)
        self.assertEqual(subprocess.run([str(EXE), "--tray", "--data", str(self.data)], timeout=10).returncode, 0)   # endet sofort
        self.assertTrue(self.wait_for(lambda: "Poltergeist läuft schon, das Symbol ist unten rechts" in self.tray_log()), self.tray_log())
        self.assertIsNone(tray.poll())   # das erste läuft weiter

    def test_open_startet_den_host_nur_wenn_er_fehlt(self):
        intent = lambda: self.tray_log().count("--open: Host läuft nicht -> startet --start")
        run = lambda: subprocess.Popen([str(EXE), "--open", "--data", str(self.data)])
        tray = run()
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        time.sleep(2)
        self.assertEqual(intent(), 0)   # Host läuft
        self.stop()
        if not self.wait_for(lambda: not host_mutex()):
            self.skipTest("ein anderer Host läuft auf diesem PC")
        self.assertEqual(subprocess.run([str(EXE), "--open", "--data", str(self.data)], timeout=10).returncode, 0)   # Tray läuft schon
        self.assertTrue(self.wait_for(lambda: intent() == 1), self.tray_log())
        tray.kill()
        tray.wait()
        tray2 = run()
        self.addCleanup(tray2.wait)
        self.addCleanup(tray2.kill)
        self.assertTrue(self.wait_for(lambda: intent() == 2), self.tray_log())

    def test_log_wird_ueber_1_mb_zur_alt_datei(self):
        self.stop()
        log, alt = self.data / "poltergeist.log", self.data / "poltergeist.log.alt"
        log.write_bytes(b"x" * (1 << 20 | 1))
        alt.write_text("sehr alt")
        self.start()
        self.assertTrue(self.wait_for(lambda: alt.exists() and alt.stat().st_size > 1 << 20), "keine .alt-Datei")
        self.assertLess(log.stat().st_size, 5000)
        self.assertIn("Start. Port", self.log())

    def test_einrichten_schaltet_nur_bei_erfolg_ein(self):
        run = lambda name: subprocess.run([str(EXE), "--setup", name, "--data", str(self.data)], timeout=10).returncode
        self.write_addon(self.addons / "neu", {**MANIFEST, "setup": "Einrichten…", "defaults": {"enabled": False, "code": 1}})
        self.assertEqual(run("neu"), 1)
        self.assertEqual(self.req("POST", "/neu/echo"), (403, {"error": "disabled"}))
        c = self.config()
        c["addons"]["neu"]["code"] = 0
        self.config(c)
        self.assertEqual(run("neu"), 0)
        self.assertEqual(self.req("POST", "/neu/echo")[0], 200)   # gilt ohne Neustart
        c["addons"]["neu"]["enabled"] = True
        self.assertEqual(self.config(), c)                        # sonst bleibt alles gleich
        self.assertEqual(self.req("POST", "/neu/setup")[0], 404)  # nicht über das Netz erreichbar
        self.assertEqual((run("fake"), run("gibtsnicht")), (2, 2))   # ohne "setup" bzw. unbekannt

    def info(self):
        code, i = self.req("GET", "/info")
        self.assertEqual(code, 200)
        return i

    def test_info(self):
        self.write_addon(self.addons / "zeig", {
            "title": "Zeig", "title_en": "Show", "exe": "fake.exe", "defaults": {"enabled": False, "geheim": "NICHT-ZEIGEN"}, "settings": [{"key": "x", "label": "NICHT-ZEIGEN"}],
            "status_command": True, "setup": "NICHT-ZEIGEN",
            "actions": {"an": {"title": "An", "title_en": "On", "icon": "mdi:power", "run_as": "user", "rate_limit": 5}, "tresor": {"auth": "challenge", "title": "Tresor", "title_en": ""},
                        "ohne": {"title_en": 5}, "intern": {"hidden": True, "title": "Intern", "title_en": "Internal"}},
            "sensors": {"offen": {"title": "Offen", "title_en": "Open", "icon": "mdi:lock-open"}, "nur": {}},
            "selects": [{"title": "Wahl", "title_en": "Choice", "icon": "mdi:menu", "action": "an", "arg": "was", "options": "liste", "value": "aktiv", "geheim": "NICHT-ZEIGEN"},
                        {"title": "ohne Felder", "action": "an"}]})
        self.write_addon(self.addons / "falsch", {"exe": "fake.exe", "sensors": [1], "selects": {"a": 1}})
        c = self.config()
        c["addons"]["zeig"] = {**c["addons"].get("zeig", {}), "enabled": False}
        self.config(c)
        self.assertEqual(self.req("GET", "/info", token=None)[0], 403)
        self.assertEqual(self.req("GET", "/info", token="falsch"), (403, {"error": "forbidden"}))
        i = self.info()
        self.assertEqual(list(i), ["id", "name", "version", "mac", "addons", "update"])
        self.assertTrue(re.fullmatch("[0-9a-f]{32}", i["id"]), i["id"])
        self.assertEqual((i["name"], i["version"]), (os.environ["COMPUTERNAME"], APP_VERSION))
        self.assertTrue(all(re.fullmatch("([0-9a-f]{2}:){5}[0-9a-f]{2}", m) for m in i["mac"]), i["mac"])
        self.assertEqual(i["id"], machine_id())
        self.assertNotIn("id", self.config())   # die Kennung kommt nicht aus der Config
        names = [a["name"] for a in i["addons"]]
        self.assertEqual(names, ["fake", "falsch", "zeig"])
        a = {x["name"]: x for x in i["addons"]}
        self.assertEqual(a["fake"]["title"], "fake")   # ohne title: der Name
        self.assertEqual((a["fake"]["enabled"], a["zeig"]["enabled"]), (True, False))
        self.assertEqual(a["falsch"], {"name": "falsch", "title": "falsch", "enabled": True, "actions": []})   # falsche Typen stören nicht
        z = a["zeig"]
        self.assertEqual(z["title_en"], "Show")
        self.assertEqual(z["actions"], [
            {"name": "an", "title": "An", "title_en": "On", "icon": "mdi:power"},
            {"name": "tresor", "title": "Tresor", "auth": "challenge"},
            {"name": "ohne", "title": "ohne"}])
        self.assertEqual(z["sensors"], [{"key": "offen", "title": "Offen", "title_en": "Open", "icon": "mdi:lock-open"}, {"key": "nur", "title": "nur"}])
        self.assertEqual(z["selects"], [{"title": "Wahl", "title_en": "Choice", "icon": "mdi:menu", "action": "an", "arg": "was", "options": "liste", "value": "aktiv"}])
        self.assertNotIn("NICHT-ZEIGEN", json.dumps(i))
        self.assertEqual(self.req("POST", "/zeig/intern")[0], 403)   # versteckt, aber nicht abgeschafft: hier "disabled"
        self.stop()
        self.start()
        self.assertEqual(self.info()["id"], i["id"])                  # die Kennung bleibt

    def test_id_kommt_aus_der_machine_guid_nicht_aus_der_config(self):
        i = self.info()["id"]
        self.assertEqual(i, machine_id())
        self.config({**self.config(), "id": "x" * 32, "token": "neu", "secret": "neu"})   # alter Eintrag, neuer Token und Geheimnis
        self.req("GET", "/status")   # der Host liest die Config bei einer Anfrage neu (der Token gilt ab der nächsten)
        self.assertEqual(self.req("GET", "/info", token="neu")[1]["id"], i)

    def test_status_info_aendert_sich_nur_mit_der_beschreibung(self):
        h = lambda: self.req("GET", "/status")[1]["info"]
        first = h()
        self.assertEqual(h(), first)
        c = self.config()
        c["addons"]["fake"]["enabled"] = False
        self.config(c)
        self.assertEqual(h(), first)   # ein/aus gehört nicht dazu
        self.write_addon(self.addons / "neu", {**MANIFEST, "title": "Neu"})
        second = h()
        self.assertNotEqual(second, first)
        (self.addons / "neu" / "addon.json").write_text(json.dumps({**MANIFEST, "title": "Neu2"}), encoding="utf-8")
        self.assertNotEqual(h(), second)
        third = h()
        (self.addons / "neu" / "addon.json").write_text(json.dumps({**MANIFEST, "title": "Neu2", "title_en": "New2"}), encoding="utf-8")
        self.assertNotEqual(h(), third)   # auch der englische Titel gehört zur Prüfsumme

    def test_aktionen_ohne_title_stehen_mit_dem_namen_in_info(self):
        names = ["echo", "late", "garbage", "stumm", "user", "geheim"]
        want = [{"name": n, "title": n, **({"auth": "challenge"} if n == "geheim" else {})} for n in names]
        self.assertEqual(self.info()["addons"][0]["actions"], want)

    def test_info_auth_an_der_auswahl_nur_bei_versteckter_challenge_aktion(self):
        sel = lambda n: {"action": n, "arg": "a", "options": "o", "value": "v"}
        self.write_addon(self.addons / "wahl", {**MANIFEST, "actions": {"zu": {"hidden": True, "auth": "challenge"}, "offen": {"hidden": True}, "sichtbar": {"auth": "challenge"}},
                                                 "selects": [sel("zu"), sel("offen"), sel("sichtbar")]})
        a = {x["name"]: x for x in self.info()["addons"]}["wahl"]
        self.assertEqual([s.get("auth") for s in a["selects"]], ["challenge", None, None])

    def test_status_bleibt_gueltiges_json_bei_kaputten_zahlen(self):
        def status(raw):
            c = self.config()
            c["addons"]["fake"]["farbe"] = "zahl:" + raw
            self.config(c)
            return self.req("GET", "/status")[1]["addons"]["fake"]   # req() liest die Antwort als JSON
        for raw in ("007", "1.2.3", "1.", "5-3", "1e", "1e+", "-", ".5", "+1", "-01"):
            self.assertEqual(status(raw).get("error"), "addon_failed", raw)
        for raw in ("0", "-0", "10", "1.5", "-1.5e-3", "1E+2"):
            self.assertEqual(status(raw).get("zahl"), json.loads(raw), raw)

    def test_grund_wird_bei_aenderung_erneut_gemeldet(self):
        self.write_addon(self.addons / "neu", {**MANIFEST, "actions": {"setup": {}}})
        f = self.addons / "neu" / "addon.json"
        for actions, reason in (({"setup": {}}, "Aktion 'setup', Name ist reserviert"), ({"status": {}}, "Aktion 'status', Name ist reserviert"),
                                ({"los": {"rate_limit": 1.5}}, "Aktion 'los', rate_limit")):
            f.write_text(json.dumps({**MANIFEST, "actions": actions}), encoding="utf-8")
            for _ in range(2):
                self.assertNotIn("neu", self.req("GET", "/status")[1]["addons"])
            self.assertEqual(self.log().count(f"addon.json von 'neu': {reason}"), 1, self.log())
        self.assertEqual(self.req("POST", "/neu/setup")[0], 404)

    def test_enabled_ohne_ja_nein_gilt_ueberall_als_aus(self):
        c = self.config()
        c["addons"]["fake"]["enabled"] = "nein"
        self.config(c)
        self.assertFalse(self.req("GET", "/status")[1]["addons"]["fake"]["enabled"])
        self.assertFalse(self.info()["addons"][0]["enabled"])
        self.assertEqual(self.req("POST", "/fake/echo"), (403, {"error": "disabled"}))

    def test_aus_unter_plugins_gilt_auch_neben_addons(self):
        for addons, plugins in (({"fake": {"enabled": True}}, {"fake": {"enabled": False}}), ({"fake": {"enabled": False}}, {"fake": {"enabled": True}}),
                                ({"fake": 5}, {"fake": {"enabled": False}}), (7, {"fake": {"enabled": False}})):
            c = self.config()
            c["addons"], c["plugins"] = addons, plugins
            self.config(c)
            self.assertEqual(self.req("POST", "/fake/echo"), (403, {"error": "disabled"}), (addons, plugins))
        for addons, plugins in (({"fake": {"enabled": False}}, 5), ({"fake": {"enabled": False}}, {"fake": 5})):
            c = self.config()
            c["addons"], c["plugins"] = addons, plugins
            self.config(c)
            self.assertEqual(self.req("POST", "/fake/echo"), (403, {"error": "disabled"}), (addons, plugins))

    def test_kaputtes_manifest_wird_uebersprungen(self):
        d = self.addons / "kaputt"
        d.mkdir()
        shutil.copy(self.fake, d)
        for n, raw in enumerate((b'{"exe": "fake.exe", "title": "\xff"}', b'{"exe": ', b'{"exe": "fake.exe", "title": "\xc3\x28"}')):
            (d / "addon.json").write_bytes(raw)
            self.assertEqual([a["name"] for a in self.info()["addons"]], ["fake"], raw)
            self.assertNotIn("kaputt", self.req("GET", "/status")[1]["addons"])
        self.assertEqual(self.log().count("addon.json von 'kaputt'"), 1)   # einmal gemeldet, nicht bei jeder Anfrage
        (d / "addon.json").write_text(json.dumps(MANIFEST), encoding="utf-8")
        self.assertEqual([a["name"] for a in self.info()["addons"]], ["fake", "kaputt"])

    def test_power_lock_ist_gelistet_und_wird_mit_einer_attrappe_gestartet(self):   # das echte power.exe wird nie gestartet
        manifest = Path(__file__).resolve().parents[2] / "power" / "addon.json"
        if not manifest.exists():
            self.skipTest("../power/addon.json fehlt")
        d = self.addons / "power"
        d.mkdir()
        (d / "addon.json").write_bytes(manifest.read_bytes())
        shutil.copy(self.fake, d / "power.exe")   # die Attrappe beendet sich bei "lock" sofort
        c = self.config()
        c["addons"]["power"] = {"enabled": True}
        self.config(c)
        lock = [x for a in self.info()["addons"] if a["name"] == "power" for x in a["actions"] if x["name"] == "lock"]
        self.assertEqual(lock, [{"name": "lock", "title": "Sperren", "title_en": "Lock", "icon": "mdi:lock"}])
        self.assertEqual(self.req("POST", "/power/lock"), (202, {"status": "started"}))
        self.assertTrue(self.wait_for(lambda: "power/lock: beendet, Exit-Code 0" in self.log()), self.log())

    def test_exe_nur_im_eigenen_ordner(self):
        self.write_addon(self.addons / "boese", {**MANIFEST, "exe": "..\\fake\\fake.exe"})
        self.assertNotIn("boese", self.req("GET", "/status")[1]["addons"])

    # ---------------------------------------------------------------- Meldungen an Home Assistant
    WEBHOOK = "0123456789abcdef" * 4

    def subscribe(self, port, webhook=None, **extra):
        return self.req("POST", "/subscribe", {"webhook_id": webhook or self.WEBHOOK, "port": port, **extra}, via="127.0.0.1")

    def receiver(self, port=0):
        r = Receiver(port)
        self.addCleanup(r.close)
        return r

    def window(self):   # nur das Fenster dieses Test-Hosts (hier gibt es sonst keines; das echte Tray hat eine andere Klasse)
        found = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def each(w, _):
            pid, name = wintypes.DWORD(), ctypes.create_unicode_buffer(64)
            U.GetWindowThreadProcessId(w, ctypes.byref(pid))
            U.GetClassNameW(w, name, 64)
            if pid.value == self.p.pid and name.value == "Poltergeist.Notify":
                found.append(w)
            return True
        self.assertTrue(self.wait_for(lambda: U.EnumWindows(each, 0) and found, 10), "kein Fenster für Ereignisse")
        self.assertFalse(U.IsWindowVisible(found[0]))   # nie gezeigt
        return found[0]

    def post_message(self, msg, w=0, l=0):   # wartet, bis der Host die Nachricht behandelt hat (bei suspend: bis gesendet)
        t = time.time()
        self.assertTrue(U.SendMessageTimeoutW(self.window(), msg, w, l, 2, 10000, None))
        return time.time() - t

    def power(self, event):   # nur mit --data: registrierte Fensternachricht statt eines echten Standby
        return self.post_message(U.RegisterWindowMessageW("Poltergeist.Test"), event)

    def restart(self):
        self.stop()
        self.start()

    def test_subscribe_prueft_streng_und_speichert_die_adresse_der_anfrage(self):
        f = self.data / "webhook.json"
        ok = {"webhook_id": self.WEBHOOK, "port": 8123}
        bad = [{}, {**ok, "webhook_id": self.WEBHOOK[:63]}, {**ok, "webhook_id": self.WEBHOOK + "0"}, {**ok, "webhook_id": self.WEBHOOK.upper()},
               {**ok, "webhook_id": "g" * 64}, {**ok, "webhook_id": 5}, {**ok, "port": 0}, {**ok, "port": 65536}, {**ok, "port": "8123"},
               {**ok, "port": 1.5}, {**ok, "port": -1}, {**ok, "port": True}, {**ok, "port": None}]
        bad += [{k: v for k, v in ok.items() if k != x} for x in ok]
        for b in bad:
            self.assertEqual(self.req("POST", "/subscribe", b), (400, {"error": "bad_request"}), b)
        for raw in (b"{", b"[]", b"\xff"):
            self.assertEqual(self.req("POST", "/subscribe", raw=raw)[0], 400, raw)
        self.assertFalse(f.exists())
        self.assertEqual(self.req("POST", "/subscribe", ok, token=None)[0], 403)
        self.assertEqual(self.req("POST", "/subscribe", ok, token="falsch")[0], 403)
        self.assertEqual(self.req("GET", "/subscribe")[0], 404)
        self.assertFalse(f.exists())
        self.assertEqual(self.req("GET", "/status")[1]["push"], "")
        # gültig; die Adresse im Body zählt nicht, nur die der Anfrage
        self.assertEqual(self.req("POST", "/subscribe", {**ok, "ip": "10.9.8.7", "host": "10.9.8.7", "ssl": True}, via="127.0.0.1"), (200, {"status": "subscribed"}))
        self.assertEqual(json.loads(f.read_text(encoding="utf-8")), {"ip": "127.0.0.1", "webhook_id": self.WEBHOOK, "port": 8123})
        self.assertEqual(self.req("GET", "/status", via="127.0.0.1")[1]["push"], hashlib.sha256(self.WEBHOOK.encode()).hexdigest()[:16])
        self.assertNotIn(self.WEBHOOK, self.log())   # die Kennung steht nie im Log
        # unverändert: nicht neu geschrieben; geändert: ersetzt (die letzte Anmeldung gilt)
        before = f.stat().st_mtime_ns
        time.sleep(0.05)
        self.assertEqual(self.req("POST", "/subscribe", ok, via="127.0.0.1")[0], 200)
        self.assertEqual(f.stat().st_mtime_ns, before)
        new = "f" * 64
        self.assertEqual(self.req("POST", "/subscribe", {**ok, "webhook_id": new}, via="127.0.0.1")[0], 200)
        self.assertEqual(json.loads(f.read_text(encoding="utf-8"))["webhook_id"], new)
        self.assertEqual(self.req("GET", "/status", via="127.0.0.1")[1]["push"], hashlib.sha256(new.encode()).hexdigest()[:16])
        self.assertFalse(list(self.data.glob("webhook.json.*")))   # keine Nebendatei bleibt liegen

    def test_antwort_ausser_2xx_zaehlt_nicht_als_zugestellt(self):
        r = self.receiver()
        r.status = 500
        self.subscribe(r.port)
        self.restart()
        self.assertTrue(self.wait_for(lambda: r.names() == ["changed"] * 3, 8), r.names())   # wiederholt nach 1 s und 3 s
        self.assertEqual(self.log().count("Meldung 'changed' fehlgeschlagen: Antwort, Status 500"), 1)   # nicht bei jeder Wiederholung
        r.status = 200
        self.assertTrue(self.wait_for(lambda: len(r.names()) == 4, 8), r.names())
        time.sleep(1.5)
        self.assertEqual(len(r.names()), 4)

    def test_ein_addon_namens_subscribe_bleibt_erreichbar(self):
        self.write_addon(self.addons / "subscribe")
        self.assertEqual(self.req("POST", "/subscribe/echo")[0], 200)
        self.assertEqual(self.req("POST", "/subscribe", {})[0], 400)

    def test_ereignisse_werden_gemeldet(self):
        r = self.receiver()
        self.subscribe(r.port)
        path = "/api/webhook/" + self.WEBHOOK
        self.power(PBT_APMSUSPEND)
        self.assertEqual(r.names(), ["suspend"])
        self.assertEqual(r.events[0][1], path)
        self.power(PBT_APMRESUMEAUTOMATIC)   # Aufwachen: "changed", nach 2 s einmal nachgemeldet
        self.assertTrue(self.wait_for(lambda: r.names() == ["suspend", "changed", "changed"], 6), r.names())
        self.assertGreater(r.events[2][0] - r.events[1][0], 1.5)
        n = len(r.events)
        self.post_message(WM_WTSSESSION_CHANGE, WTS_CONSOLE_CONNECT)   # andere Sitzungsereignisse zählen nicht
        self.post_message(WM_ENDSESSION, 1, ENDSESSION_LOGOFF)          # Abmelden eines Benutzers ist kein Herunterfahren
        self.post_message(WM_ENDSESSION, 0, 0)                          # abgebrochen
        self.post_message(U.RegisterWindowMessageW("Poltergeist.Test"), 0x99)
        time.sleep(0.5)
        self.assertEqual(len(r.events), n)
        for what in (WTS_SESSION_LOCK, WTS_SESSION_UNLOCK, WTS_SESSION_LOGON, WTS_SESSION_LOGOFF):
            n = len(r.events)
            self.post_message(WM_WTSSESSION_CHANGE, what)
            self.assertTrue(self.wait_for(lambda: len(r.events) == n + 2, 6), (what, r.names()))   # sofort und einmal nach 2 s
            self.assertEqual(set(r.names()[n:]), {"changed"})
            self.assertGreater(r.events[n + 1][0] - r.events[n][0], 1.5)
        self.post_message(WM_ENDSESSION, 1, 0)
        self.assertEqual(r.names()[-1], "shutdown")
        time.sleep(2.5)
        self.assertEqual(r.names()[-1], "shutdown")   # danach kommt nichts mehr
        self.assertNotIn(self.WEBHOOK, self.log())

    def test_ende_eines_programms_wird_gemeldet(self):
        exe = self.dir / "spielprobe.exe"
        shutil.copy(os.path.join(os.environ["SystemRoot"], "System32", "PING.EXE"), exe)
        self.write_addon(self.addons / "spiel", {**MANIFEST, "status": {"running": {"process": exe.name}}})
        game = subprocess.Popen([str(exe), "-n", "60", "127.0.0.1"], stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        self.addCleanup(game.wait)
        self.addCleanup(game.kill)
        r = self.receiver()
        self.subscribe(r.port)
        running = lambda: self.req("GET", "/status")[1]["addons"]["spiel"]["running"]
        self.assertTrue(self.wait_for(running))
        for _ in range(3):   # mehrere Abfragen beobachten das Programm nur einmal
            self.assertTrue(running())
        self.assertEqual(r.names(), [])
        game.kill()
        self.assertTrue(self.wait_for(lambda: r.names(), 3), "keine Meldung: " + self.log())
        self.assertFalse(running())
        time.sleep(3)
        self.assertEqual(r.names(), ["changed", "changed"])   # sofort und einmal nach 2 s

    def probe(self):   # Test-Host mit genau einem Statusprogramm, das nur der Test startet (im MANIFEST stünde auch das echte Poltergeist des Nutzers)
        (self.addons / "fake" / "addon.json").write_text(json.dumps({**MANIFEST, "status": {}}), encoding="utf-8")
        exe = self.dir / "spielprobe.exe"
        shutil.copy(os.path.join(os.environ["SystemRoot"], "System32", "PING.EXE"), exe)
        self.write_addon(self.addons / "spiel", {**MANIFEST, "status": {"running": {"process": exe.name}}})
        return exe

    def changed_event(self):
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenEventW.restype = wintypes.HANDLE
        k.SetEvent.argtypes = k.CloseHandle.argtypes = [wintypes.HANDLE]
        h = k.OpenEventW(0x0002, False, f"Global\\Poltergeist.Changed.{data_tag(self.data)}")
        self.assertTrue(h, "kein Ereignis 'Changed': " + self.log())
        self.addCleanup(k.CloseHandle, h)
        return k, h

    def test_programmstart_verschluckt_das_nachmelden_nicht(self):   # z. B. Entsperren, und gleich danach startet das Spiel
        exe = self.probe()
        r = self.receiver()
        self.subscribe(r.port)
        k, h = self.changed_event()
        self.power(PBT_APMRESUMEAUTOMATIC)
        self.assertTrue(self.wait_for(lambda: len(r.names()) == 1, 3), r.names())
        time.sleep(0.5)   # das Nachmelden wartet jetzt (2 s)
        game = subprocess.Popen([str(exe), "-n", "60", "127.0.0.1"], stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        self.addCleanup(game.wait)
        self.addCleanup(game.kill)
        k.SetEvent(h)
        self.assertTrue(self.wait_for(lambda: len(r.names()) == 3, 5), r.names())   # Aufwachen, Start, Nachmelden

    def test_neues_programm_wird_nach_dem_signal_des_trays_gemeldet(self):
        exe = self.probe()
        r = self.receiver()
        self.subscribe(r.port)
        k, h = self.changed_event()
        k.SetEvent(h)   # nichts läuft: keine Meldung
        time.sleep(1)
        self.assertEqual(r.names(), [])
        game = subprocess.Popen([str(exe), "-n", "60", "127.0.0.1"], stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        self.addCleanup(game.wait)
        self.addCleanup(game.kill)
        k.SetEvent(h)
        self.assertTrue(self.wait_for(lambda: r.names(), 3), "keine Meldung: " + self.log())
        k.SetEvent(h)   # schon beobachtet: nichts weiter
        time.sleep(3)   # auch kein Nachmelden
        self.assertEqual(r.names(), ["changed"])
        game.kill()   # das Ende wird jetzt beobachtet, ohne dass je /status gefragt wurde
        self.assertTrue(self.wait_for(lambda: len(r.names()) == 3, 6), r.names())

    def test_tray_meldet_ein_statusprogramm_im_vordergrund(self):
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.GetModuleFileNameW.argtypes = [wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]
        me = ctypes.create_unicode_buffer(1024)
        k.GetModuleFileNameW(None, me, 1024)   # dieser Test ist das Statusprogramm (der Name ohne Groß-/Kleinschreibung)
        self.probe()
        r = self.receiver()
        self.subscribe(r.port)
        tray = subprocess.Popen([str(EXE), "--tray", "--data", str(self.data)])
        self.addCleanup(tray.wait)
        self.addCleanup(tray.kill)
        time.sleep(2)
        U.CreateWindowExW.restype = wintypes.HWND
        U.CreateWindowExW.argtypes = [wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD] + [ctypes.c_int] * 4 + [ctypes.c_void_p] * 4
        U.NotifyWinEvent.argtypes = [wintypes.DWORD, wintypes.HWND, wintypes.LONG, wintypes.LONG]
        U.DestroyWindow.argtypes = [wintypes.HWND]
        w = U.CreateWindowExW(0, "STATIC", "", 0, 0, 0, 0, 0, None, None, None, None)   # nie gezeigt
        self.addCleanup(U.DestroyWindow, w)
        foreground = lambda: U.NotifyWinEvent(3, w, 0, 0)   # EVENT_SYSTEM_FOREGROUND, ohne den Fokus wirklich zu wechseln
        foreground()
        time.sleep(1)
        self.assertEqual(r.names(), [])   # kein Statusprogramm
        # jetzt zeigt ein neues Add-on dieses Programm an: das Tray liest die Liste neu
        self.write_addon(self.addons / "selbst", {**MANIFEST, "status": {"running": {"process": Path(me.value).name.upper()}}})
        time.sleep(3)
        foreground()
        self.assertTrue(self.wait_for(lambda: r.names(), 3), "keine Meldung: " + self.log())

    def test_herunterfahren_aus_dem_systemprotokoll_meldet_shutdown(self):
        r = self.receiver()
        self.subscribe(r.port)
        self.assertIn("Meldungen: Herunterfahren aus dem Systemprotokoll", self.log())   # das Abo auf Ereignis 1074 steht
        self.power(1074)
        self.assertEqual(r.names(), ["shutdown"])
        self.post_message(WM_WTSSESSION_CHANGE, WTS_SESSION_LOGOFF)   # die Abmeldung beim Herunterfahren meldet nichts mehr
        time.sleep(2.5)
        self.assertEqual(r.names(), ["shutdown"])

    def test_nach_suspend_werden_sitzungsereignisse_verworfen_bis_aufgewacht(self):
        r = self.receiver()
        self.subscribe(r.port)
        self.power(PBT_APMSUSPEND)
        self.post_message(WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK)
        time.sleep(2.5)
        self.assertEqual(r.names(), ["suspend"])
        self.power(PBT_APMRESUMEAUTOMATIC)
        self.assertTrue(self.wait_for(lambda: r.names() == ["suspend", "changed", "changed"], 6), r.names())
        self.power(PBT_APMSUSPEND)             # bleibt "aufgewacht" aus, gilt die Sperre höchstens 10 s
        self.post_message(WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK)
        time.sleep(10.5)
        self.assertEqual(len(r.names()), 4)
        self.post_message(WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK)
        self.assertTrue(self.wait_for(lambda: len(r.names()) == 6, 6), r.names())

    def test_start_meldet_changed_und_wiederholt_bis_der_empfaenger_da_ist(self):
        port = free_port()
        self.subscribe(port)
        self.restart()                         # der Empfänger fehlt: erste Versuche scheitern (nach 0, 1, 3, 7 s ...)
        self.assertTrue(self.wait_for(lambda: "Meldung 'changed' fehlgeschlagen: Verbinden, " in self.log(), 6), self.log())   # Phase und Grund
        r = self.receiver(port)
        self.assertTrue(self.wait_for(lambda: r.names() == ["changed"], 8), r.names())
        time.sleep(1.5)
        self.assertEqual(r.names(), ["changed"])   # einmal, dann Ruhe
        self.restart()                         # Neustart des Hosts: wieder "changed"
        self.assertTrue(self.wait_for(lambda: r.names() == ["changed", "changed"], 5), r.names())

    def test_suspend_bricht_die_wiederholung_ab(self):
        port = free_port()
        self.subscribe(port)
        self.restart()
        time.sleep(1.5)                        # mindestens ein Versuch ist gescheitert, der nächste steht an
        self.assertLess(self.power(PBT_APMSUSPEND), 1.5)   # der Empfänger fehlt noch: auch das scheitert
        time.sleep(2.5)                        # Windows versucht ein abgelehntes Verbinden mehrmals: erst danach darf der Empfänger da sein
        r = self.receiver(port)
        time.sleep(8)
        self.assertEqual(r.names(), [])        # nie ein "changed" nach dem "suspend"
        self.power(PBT_APMRESUMEAUTOMATIC)     # nach dem Aufwachen geht es wieder
        self.assertTrue(self.wait_for(lambda: r.names()[:1] == ["changed"], 5), r.names())

    def test_suspend_wartet_nicht_auf_einen_haengenden_empfaenger(self):
        r = self.receiver()
        r.hang = True
        self.subscribe(r.port)
        self.restart()                         # das "changed" des Starts hängt in der Antwort (Zeitlimit 3 s)
        self.assertTrue(self.wait_for(lambda: r.names() == ["changed"], 5), r.names())
        took = self.power(PBT_APMSUSPEND)
        self.assertLess(took, 1.5)
        self.assertEqual(r.names(), ["changed", "suspend"])
        took = self.post_message(WM_ENDSESSION, 1, 0)
        self.assertLess(took, 1.0)
        r.hang = False
        time.sleep(5)
        self.assertEqual(r.names(), ["changed", "suspend", "shutdown"])   # das hängende "changed" wird nicht wiederholt

    def test_kaputte_oder_fehlende_webhook_json_heisst_kein_abo(self):
        f = self.data / "webhook.json"
        good = {"ip": "127.0.0.1", "webhook_id": self.WEBHOOK, "port": 8123}
        for text in ("{kaputt", "[]", json.dumps({**good, "webhook_id": "abc"}), json.dumps({**good, "port": 70000}), json.dumps({**good, "ip": ""}),
                     json.dumps({**good, "ip": "evil.example"}), json.dumps({k: v for k, v in good.items() if k != "port"})):
            f.write_text(text, encoding="utf-8")
            self.restart()
            self.assertEqual(self.req("GET", "/status")[1]["push"], "", text)
            self.assertEqual(self.req("POST", "/fake/echo")[0], 200)   # der Host läuft weiter
        self.assertIn("webhook.json ungültig", self.log())
        f.unlink()
        self.restart()
        self.assertEqual(self.req("GET", "/status")[1]["push"], "")
        f.write_text(json.dumps(good), encoding="utf-8")
        self.restart()
        self.assertEqual(self.req("GET", "/status", via="127.0.0.1")[1]["push"], hashlib.sha256(self.WEBHOOK.encode()).hexdigest()[:16])
        f.write_text(json.dumps({**good, "ip": "127.0.0.2", "port": free_port()}), encoding="utf-8")   # Abo für eine andere IP als die der Anfrage
        self.restart()
        self.assertEqual(self.req("GET", "/status", via="127.0.0.1")[1]["push"], "")


if __name__ == "__main__":
    unittest.main()
