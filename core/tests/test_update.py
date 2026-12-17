"""Tests der Auto-Updates (core/native/update.cpp): echte Poltergeist.exe, lokaler Testserver auf 127.0.0.1, eigener Test-Schlüssel.
Nichts davon berührt das installierte Poltergeist: eigener Datenordner (--data), eigener Installationsordner unter %USERPROFILE%\\poltergeist-build\\update-test
(dort gilt die Ausnahme im Virenschutz), kein Aufgabenplaner, keine Registry, kein Internet. Die Installation, den Neustart und das Zurückrollen
stellt der Test mit dem Testhost nach (update_ack_seconds, update_check_delay und update_pubkey gelten nur mit --data).
Vorher bauen: core\\build-native.ps1. Aufruf (im Ordner core/):  py tests/unsichtbar.py -m unittest tests.test_update
Die zweite, höhere exe (0.7.1) baut der Test selbst nach poltergeist-build\\native-0.7.1, falls sie fehlt."""
import ctypes
import hashlib
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

os.environ["POLTERGEIST_LANG"] = "de"
from tests.test_native import EXE, BUILD, MANIFEST, build_fake, remove_tree  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
NEW_EXE = BUILD / "native-0.7.1" / "Poltergeist.exe"
WORK = BUILD / "update-test"
PORT = 8797
NOWIN = 0x08000000  # CREATE_NO_WINDOW

K = ctypes.WinDLL("kernel32", use_last_error=True)
K.OpenEventW.restype = wintypes.HANDLE
K.OpenEventW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
K.SetEvent.argtypes = [wintypes.HANDLE]
K.CloseHandle.argtypes = [wintypes.HANDLE]
K.OpenProcess.restype = wintypes.HANDLE
K.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
P = ctypes.WinDLL("psapi", use_last_error=True)
P.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.HMODULE), wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
P.GetModuleBaseNameW.argtypes = [wintypes.HANDLE, wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]


def ps(*args, **kw):
    return subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", *args], capture_output=True, text=True,
                          creationflags=NOWIN, timeout=120, **kw)


def modules(pid):
    h = K.OpenProcess(0x0410, False, pid)   # QUERY_INFORMATION | VM_READ
    arr = (wintypes.HMODULE * 1024)()
    need = wintypes.DWORD()
    P.EnumProcessModulesEx(h, arr, ctypes.sizeof(arr), ctypes.byref(need), 3)
    names = []
    for m in arr[: need.value // ctypes.sizeof(wintypes.HMODULE)]:
        b = ctypes.create_unicode_buffer(260)
        P.GetModuleBaseNameW(h, m, b, 260)
        names.append(b.value.lower())
    K.CloseHandle(h)
    return names


def data_tag(data):   # wie data_tag() im Host: FNV-1a über den kleingeschriebenen Pfad
    h = 1469598103934665603
    for c in str(data).lower():
        h = ((h ^ ord(c)) * 1099511628211) & (2**64 - 1)
    return h


def make_zip(name, title):
    import io
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        z.writestr(f"{name}/addon.json", json.dumps({**MANIFEST, "title": title}))
        z.write(build_fake(), f"{name}/fake.exe")
    return b.getvalue()


def version_blob(v, filler=b""):   # keine gültige exe, aber mit der Versionsmarkierung
    return b"MZ-kein-programm" + filler + b"\x01PGVER\x02" + v.encode() + b"\x00"


class Server:
    """Gibt sich als GitHub aus: /repo/releases/latest, /repo/releases (Liste), /dl/<tag>/<Datei>."""
    def __init__(self):
        self.releases, self.latest, self.delay, self.hits, self.replace = [], None, 0, [], {}
        outer = self

        class H(BaseHTTPRequestHandler):
            def do_GET(self):
                outer.hits.append(self.path)
                p = self.path.split("?")[0]
                body = None
                if p == "/repo/releases/latest":
                    body = json.dumps(outer.release(outer.latest)).encode() if outer.latest else None
                elif p == "/repo/releases":
                    body = json.dumps([outer.release(r) for r in outer.releases]).encode()
                elif p.startswith("/dl/"):
                    _, _, tag, name = p.split("/", 3)
                    r = next((r for r in outer.releases if r["tag"] == tag), None)
                    body = outer.replace.get(name, r["assets"].get(name) if r else None)
                    if body is not None and outer.delay and name.endswith(".zip"):
                        time.sleep(outer.delay)
                if body is None:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                try:
                    self.wfile.write(body)
                except OSError:
                    pass

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.srv.daemon_threads = True
        self.srv.handle_error = lambda *a: None
        self.port = self.srv.server_address[1]
        self.base = f"http://127.0.0.1:{self.port}"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def release(self, r):
        return {"tag_name": r["tag"], "html_url": f"{self.base}/notes/{r['tag']}", "prerelease": r.get("pre", False), "draft": False,
                "assets": [{"name": n, "browser_download_url": f"{self.base}/dl/{r['tag']}/{n}", "size": len(b)} for n, b in r["assets"].items()]}

    def add(self, tag, assets, pre=False, latest=True):
        r = {"tag": tag, "assets": dict(assets), "pre": pre}
        self.releases.append(r)
        if latest and not pre:
            self.latest = r
        return r

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


def sign(files, keydir):
    """Wie ein Release gemacht wird: intern/sign-release.ps1 erzeugt SHA256SUMS und SHA256SUMS.sig."""
    d = Path(tempfile.mkdtemp(dir=WORK))
    for n, b in files.items():
        (d / n).write_bytes(b)
    r = ps("-File", str(ROOT / "intern" / "sign-release.ps1"), "-Dir", str(d), "-KeyDir", str(keydir))
    assert r.returncode == 0, r.stdout + r.stderr
    out = {**files, "SHA256SUMS": (d / "SHA256SUMS").read_bytes(), "SHA256SUMS.sig": (d / "SHA256SUMS.sig").read_bytes()}
    shutil.rmtree(d, ignore_errors=True)
    return out


def newkey(name):
    d = WORK / name
    shutil.rmtree(d, ignore_errors=True)
    r = ps("-File", str(ROOT / "intern" / "new-update-key.ps1"), "-Dir", str(d))
    assert r.returncode == 0, r.stdout + r.stderr
    return d, (d / "public.hex").read_text().strip()


@unittest.skipUnless(EXE.exists(), "Poltergeist.exe nicht gebaut")
class Update(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        WORK.mkdir(parents=True, exist_ok=True)
        if not NEW_EXE.exists():
            r = ps("-File", str(ROOT / "core" / "build-native.ps1"), "-Out", str(NEW_EXE.parent), "-TestVersion", "0.7.1")
            assert NEW_EXE.exists(), r.stdout + r.stderr
        cls.fake = build_fake()
        cls.keydir, cls.pub = newkey("key-test")
        cls.otherdir, cls.otherpub = newkey("key-other")
        cls.new_exe = NEW_EXE.read_bytes()
        cls.zip_new = make_zip("unlock", "NEU")
        files = {"Poltergeist-Setup.exe": cls.new_exe, "unlock.zip": cls.zip_new, "other.zip": make_zip("other", "ANDERES")}
        cls.good = sign(files, cls.keydir)
        cls.wrong_key = sign(files, cls.otherdir)
        cls.garbage = sign({**files, "Poltergeist-Setup.exe": version_blob("0.7.1")}, cls.keydir)
        cls.old_exe = EXE.read_bytes()

    def setUp(self):
        self.srv = Server()
        self.addCleanup(self.srv.close)
        self.dir = Path(tempfile.mkdtemp(dir=WORK))
        self.inst, self.data = self.dir / "inst", self.dir / "data"
        self.inst.mkdir()
        self.data.mkdir()
        shutil.copy(EXE, self.inst / "Poltergeist.exe")
        self.exe = self.inst / "Poltergeist.exe"
        a = self.inst / "addons" / "unlock"
        a.mkdir(parents=True)
        (a / "addon.json").write_text(json.dumps({**MANIFEST, "title": "ALT"}))
        shutil.copy(self.fake, a)
        self.cfg = {"host": "127.0.0.1", "port": PORT, "token": "tok", "secret": "geheim", "update_url": self.srv.base + "/repo/releases",
                    "update_pubkey": self.pub, "update_check_delay": 1, "update_ack_seconds": 8}
        self.addCleanup(self.cleanup)
        self.procs = []

    def cleanup(self):
        for p in self.procs:
            p.kill()
        ps("-Command", "Get-Process -Name Poltergeist*,fake -ErrorAction SilentlyContinue | Where-Object { $_.Path -like ($env:PG_DIR + '\\*') } | Stop-Process -Force",
           env={**os.environ, "PG_DIR": str(self.dir)})
        for p in self.procs:
            p.wait()
        remove_tree(self.dir)

    def start(self, **extra):
        (self.data / "config.json").write_text(json.dumps({**self.cfg, **extra}))
        p = subprocess.Popen([str(self.exe), "--host", "--data", str(self.data)], creationflags=NOWIN)
        self.procs.append(p)
        self.host = p
        for _ in range(60):
            try:
                return self.req("GET", "/status")
            except OSError:
                time.sleep(0.1)
        self.fail("Host antwortet nicht: " + self.log())

    def log(self):
        f = self.data / "poltergeist.log"
        return f.read_text(encoding="utf-8", errors="replace") if f.exists() else ""

    def req(self, method, path, body=None, token="tok"):
        c = http.client.HTTPConnection("localhost", PORT, timeout=15)
        c.request(method, path, json.dumps(body).encode() if body is not None else (b"" if method == "POST" else None), {"X-Token": token} if token is not None else {})
        r = c.getresponse()
        out = r.status, json.loads(r.read())
        c.close()
        return out

    def upd(self):
        try:
            return self.req("GET", "/status")[1]["update"]
        except (OSError, KeyError, json.JSONDecodeError):
            return None

    def wait_for(self, f, seconds=30):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if f():
                    return True
            except (OSError, KeyError, json.JSONDecodeError):
                pass
            time.sleep(0.2)
        return False

    def event(self, base):
        h = K.OpenEventW(0x0002, False, f"Global\\Poltergeist.{base}.{data_tag(self.data)}")
        self.assertTrue(h, f"Ereignis {base} fehlt")
        K.SetEvent(h)
        K.CloseHandle(h)

    def check_now(self):
        old = self.upd()["checked"]
        time.sleep(1.1)
        self.event("UpdateCheck")
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > old), self.log())
        return self.upd()

    def release_good(self, tag="v0.7.1"):
        self.srv.add(tag, self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]), self.log())

    def wait_result(self, state, after=0, seconds=40):
        def done():
            u = self.upd()   # None, solange der Host neu startet
            return bool(u) and u["state"] == "idle" and u.get("result", {}).get("state") == state and u["result"]["time"] > after
        ok = self.wait_for(done, seconds)
        self.assertTrue(ok, f"{self.upd()}\n{self.log()}")
        return self.upd()["result"]

    def untouched(self):   # nichts wurde ersetzt
        self.assertEqual(self.exe.read_bytes(), self.old_exe)
        self.assertIn("ALT", (self.inst / "addons" / "unlock" / "addon.json").read_text())
        self.assertFalse((self.inst / "Poltergeist.exe.alt").exists())
        self.assertFalse((self.inst / "Poltergeist.exe.neu").exists())

    # ---------------------------------------------------------------- Prüfen
    def test_kein_update_und_neueres_update(self):
        self.srv.add("v0.7.0", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0), self.log())
        u = self.upd()
        self.assertEqual((u["installed"], u["latest"], u["available"], u["notes_url"], u["error"], u["state"]), ("0.7.0", "0.7.0", False, "", "", "idle"))
        self.assertEqual(self.req("GET", "/info")[1]["update"]["available"], False)
        self.srv.add("v0.7.1", self.good)
        u = self.check_now()
        self.assertEqual((u["latest"], u["available"], u["notes_url"]), ("0.7.1", True, f"{self.srv.base}/notes/v0.7.1"))
        self.assertEqual(self.req("GET", "/info")[1]["update"]["latest"], "0.7.1")
        pub = json.loads((self.data / "public" / "update.json").read_text())   # das Tray liest diese Datei
        self.assertEqual((pub["latest"], pub["available"]), ("0.7.1", True))
        self.assertNotIn("winhttp.dll", modules(self.host.pid))   # nur der Hilfsprozess lädt WinHTTP

    def test_gleiche_oder_aeltere_version_ist_kein_update(self):
        self.srv.add("v0.6.9", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual((self.upd()["available"], self.upd()["latest"]), (False, "0.7.0"))
        self.assertEqual(self.req("POST", "/update/install")[0], 404)
        self.untouched()

    def test_server_nicht_erreichbar(self):
        self.srv.add("v0.7.1", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.srv.close()
        u = self.check_now()
        self.assertEqual(u["error"], "network")
        self.assertEqual((u["available"], u["latest"]), (True, "0.7.1"))   # das letzte gute Ergebnis bleibt

    def test_vorabversionen_nur_im_kanal_pre(self):
        self.srv.add("v0.7.0", self.good)
        self.srv.add("v0.8.0-rc1", self.good, pre=True)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual(self.upd()["available"], False)
        (self.data / "config.json").write_text(json.dumps({**self.cfg, "update_channel": "pre"}))
        u = self.check_now()
        self.assertEqual((u["available"], u["latest"]), (True, "0.8.0-rc1"))

    def test_release_ohne_signatur_ist_kein_update(self):
        self.srv.add("v0.7.1", {k: v for k, v in self.good.items() if k != "SHA256SUMS.sig"})
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual((self.upd()["available"], self.upd()["error"]), (False, "assets"))
        self.assertEqual(self.req("POST", "/update/install")[0], 404)
        self.untouched()

    # ---------------------------------------------------------------- Installieren
    def test_install_braucht_token(self):
        self.release_good()
        for t in (None, "falsch", ""):
            self.assertEqual(self.req("POST", "/update/install", token=t)[0], 403)
        self.untouched()
        self.assertEqual(self.upd()["state"], "idle")

    def test_install_ersetzt_exe_und_nur_installierte_addons(self):
        self.release_good()
        cfg_before = json.loads((self.data / "config.json").read_text())
        t0 = time.time()
        self.assertEqual(self.req("POST", "/update/install"), (202, {"status": "started"}))
        self.assertLess(time.time() - t0, 3)   # antwortet sofort, die Arbeit läuft im Hintergrund
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == "0.7.1", 45), self.log())
        self.assertEqual(self.exe.read_bytes(), self.new_exe)
        self.assertIn("NEU", (self.inst / "addons" / "unlock" / "addon.json").read_text())
        self.assertFalse((self.inst / "addons" / "other").exists())
        self.assertFalse(any("other.zip" in h for h in self.srv.hits))
        u = self.upd()
        self.assertEqual((u["installed"], u["available"], u["state"]), ("0.7.1", False, "idle"))
        self.assertEqual(self.wait_result("ok")["version"], "0.7.1")
        self.assertTrue(self.wait_for(lambda: not (self.inst / "Poltergeist.exe.alt").exists() and not (self.data / "updates").exists()
                                      and not (self.inst / "addons" / ".update-alt").exists(), 40), "Reste nicht gelöscht")
        cfg_after = json.loads((self.data / "config.json").read_text())
        for k in ("token", "secret", "port"):
            self.assertEqual(cfg_after[k], cfg_before[k])
        self.assertIn("Update auf 0.7.1 erfolgreich", self.log())

    def test_409_bei_laufender_aktion(self):
        self.release_good()
        self.assertEqual(self.req("POST", "/unlock/user")[0], 202)   # Benutzer-Aktion, läuft 3 s
        self.assertEqual(self.req("POST", "/update/install"), (409, {"error": "busy"}))
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/status")[1]["busy"] == [], 10))
        self.untouched()

    def test_409_wenn_schon_ein_update_laeuft(self):
        self.srv.delay = 3
        self.release_good()
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.req("POST", "/update/install"), (409, {"error": "busy"}))
        self.assertEqual(self.upd()["state"], "installing")
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == "0.7.1", 45), self.log())

    def test_falsche_signatur_installiert_nichts(self):
        self.srv.add("v0.7.1", self.wrong_key)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed")["message"], "signature")
        self.untouched()
        self.assertFalse((self.data / "updates").exists())
        self.assertIn("abgebrochen: signature", self.log())

    def test_der_testschluessel_gilt_nur_mit_der_config(self):
        self.srv.add("v0.7.1", self.good)   # richtig mit dem Testschlüssel signiert
        self.cfg.pop("update_pubkey")       # ohne update_pubkey gilt der einkompilierte Schlüssel
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed")["message"], "signature")
        self.untouched()

    def test_manipulierte_datei_zu_grosse_datei_und_falsche_version(self):
        self.release_good()
        self.srv.replace["unlock.zip"] = self.zip_new + b"x"
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        r = self.wait_result("failed")
        self.assertEqual(r["message"], "hash")
        self.untouched()
        self.srv.replace = {"Poltergeist-Setup.exe": self.new_exe + b"x"}
        time.sleep(2.1)
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        r = self.wait_result("failed", r["time"])
        self.assertEqual(r["message"], "hash")
        self.srv.replace = {"Poltergeist-Setup.exe": b"0" * (6 << 20)}   # über 5 MB
        time.sleep(2.1)
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        r = self.wait_result("failed", r["time"])
        self.assertEqual(r["message"], "download")
        self.untouched()
        # ein echt signiertes, aber älteres Programm unter einem neueren Namen
        self.srv.replace = {}
        self.srv.add("v0.7.2", self.good)
        self.check_now()
        time.sleep(2.1)
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed", r["time"])["message"], "version")
        self.untouched()

    def test_rollback_wenn_der_neue_host_sich_nicht_meldet(self):
        self.srv.add("v0.7.1", self.garbage)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        r = self.wait_result("rolled_back", seconds=60)
        self.assertEqual(r["message"], "no_ack")
        self.untouched()
        self.assertEqual(self.req("GET", "/info")[1]["version"], "0.7.0")   # die alte Fassung läuft wieder
        self.assertFalse((self.inst / "Poltergeist.exe.fehler").exists())
        self.assertFalse((self.inst / "addons" / ".update-alt").exists())
        self.assertIn("alte Fassung wird zurückgestellt", self.log())

    # ---------------------------------------------------------------- Tray
    def test_tray_meldet_einmal_installiert_ueber_das_ereignis_und_startet_neu(self):
        self.release_good()
        tray = subprocess.Popen([str(self.exe), "--tray", "--data", str(self.data)], creationflags=NOWIN)
        self.procs.append(tray)
        f = self.data / "tray.log"
        text = lambda: f.read_text(encoding="utf-8") if f.exists() else ""
        self.assertTrue(self.wait_for(lambda: "Update verfügbar: Poltergeist 0.7.1 ist verfügbar" in text()), text())
        self.check_now()
        time.sleep(2)
        self.assertEqual(text().count("Update verfügbar"), 1)   # einmal je Version
        self.event("UpdateInstall")
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == "0.7.1", 45), self.log())
        self.assertTrue(self.wait_for(lambda: "Programm hat sich geändert, das Tray startet neu" in text(), 20), text())
        self.assertTrue(self.wait_for(lambda: "Poltergeist wurde auf 0.7.1 aktualisiert." in text(), 20), text())
        self.assertEqual(self.exe.read_bytes(), self.new_exe)

    def test_ereignis_ohne_update_aendert_nichts(self):
        self.srv.add("v0.7.0", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.event("UpdateInstall")
        self.assertTrue(self.wait_for(lambda: self.upd().get("result", {}).get("message") == "no_update"), self.log())
        self.untouched()


if __name__ == "__main__":
    unittest.main()
