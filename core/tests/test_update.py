"""Tests der Auto-Updates (core/native/update.cpp): echte Poltergeist.exe, lokaler Testserver auf 127.0.0.1, eigener Test-Schlüssel.
Nichts davon berührt das installierte Poltergeist: eigener Datenordner (--data), eigener Installationsordner unter %USERPROFILE%\\poltergeist-build\\update-test
(dort gilt die Ausnahme im Virenschutz), kein Aufgabenplaner, keine Registry, kein Internet. Die Installation, den Neustart und das Zurückrollen
stellt der Test mit dem Testhost nach (update_ack_seconds, update_check_delay und update_pubkey gelten nur mit --data).
Vorher bauen: core\\build-native.ps1. Aufruf (im Ordner core/):  py tests/unsichtbar.py -m unittest tests.test_update
Die zweite, höhere exe (nächste Patch-Version nach version.h) baut der Test selbst nach poltergeist-build\\native-<Version>, falls sie fehlt."""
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
import winreg
import zipfile
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

os.environ["POLTERGEIST_LANG"] = "de"
from tests.test_native import APP_VERSION as V, EXE, BUILD, MANIFEST, build_fake, remove_tree  # noqa: E402

_major, _minor, _patch = map(int, V.split("."))
V1, V2 = (f"{_major}.{_minor}.{_patch + n}" for n in (1, 2))   # nächsthöhere und übernächste Version
VPRE = f"{_major}.{_minor + 1}.0"   # Vorabversion (-rc1) der nächsten Nebenversion

ROOT = Path(__file__).resolve().parents[2]
NEW_EXE = BUILD / f"native-{V1}" / "Poltergeist.exe"
WORK = BUILD / "update-test"
PORT = 8797
NOWIN = 0x08000000  # CREATE_NO_WINDOW

K = ctypes.WinDLL("kernel32", use_last_error=True)
K.OpenEventW.restype = wintypes.HANDLE
K.OpenEventW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
K.SetEvent.argtypes = [wintypes.HANDLE]
K.CloseHandle.argtypes = [wintypes.HANDLE]
K.CreateEventW.restype = wintypes.HANDLE
K.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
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
        self.releases, self.latest, self.delay, self.hits, self.replace, self.upper = [], None, 0, [], {}, False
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
                "assets": [{"name": n, "browser_download_url": (lambda u: "HTTP" + u[4:] if self.upper else u)(f"{self.base}/dl/{r['tag']}/{n}"), "size": len(b)}
                           for n, b in r["assets"].items()]}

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
    r = ps("-File", str(ROOT / "intern" / "sign-release.ps1"), "-Dir", str(d), "-KeyDir", str(keydir), "-TestModus")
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


@unittest.skipUnless((ROOT / "intern").exists(), "intern/ fehlt (Signierskripte gibt es nur im Arbeitsrepo)")
@unittest.skipUnless(EXE.exists(), "Poltergeist.exe nicht gebaut")
class Update(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        WORK.mkdir(parents=True, exist_ok=True)
        if not NEW_EXE.exists() or NEW_EXE.stat().st_mtime < EXE.stat().st_mtime:   # die zweite exe muss zum aktuellen Code gehören (Selbsttest, Austausch)
            r = ps("-File", str(ROOT / "core" / "build-native.ps1"), "-Out", str(NEW_EXE.parent), "-TestVersion", V1)
            assert NEW_EXE.exists(), r.stdout + r.stderr
        cls.fake = build_fake()
        cls.keydir, cls.pub = newkey("key-test")
        cls.otherdir, cls.otherpub = newkey("key-other")
        cls.new_exe = NEW_EXE.read_bytes()
        cls.keydir3, cls.pub3 = newkey("key-third")
        cls.zip_new = make_zip("unlock", "NEU")
        files = {"Poltergeist-Setup.exe": cls.new_exe, "unlock.zip": cls.zip_new, "other.zip": make_zip("other", "ANDERES")}
        cls.good = sign(files, cls.keydir)
        cls.wrong_key = sign(files, cls.otherdir)
        cls.garbage = sign({**files, "Poltergeist-Setup.exe": version_blob(V1)}, cls.keydir)
        cls.big_exe = cls.new_exe + b"\0" * (3 << 19)   # eine echte, lauffähige exe über 1 MB (angehängte Nullen ändern nichts)
        cls.big = sign({**files, "Poltergeist-Setup.exe": cls.big_exe}, cls.keydir)
        cls.third_key = sign(files, cls.keydir3)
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

    def release_good(self, tag=f"v{V1}"):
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
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0), self.log())
        u = self.upd()
        self.assertEqual((u["installed"], u["latest"], u["available"], u["notes_url"], u["error"], u["state"]), (V, V, False, "", "", "idle"))
        self.assertEqual(self.req("GET", "/info")[1]["update"]["available"], False)
        self.srv.add(f"v{V1}", self.good)
        u = self.check_now()
        self.assertEqual((u["latest"], u["available"], u["notes_url"]), (V1, True, f"{self.srv.base}/notes/v{V1}"))
        self.assertEqual(self.req("GET", "/info")[1]["update"]["latest"], V1)
        pub = json.loads((self.data / "public" / "update.json").read_text())   # das Tray liest diese Datei
        self.assertEqual((pub["latest"], pub["available"]), (V1, True))
        self.assertNotIn("winhttp.dll", modules(self.host.pid))   # nur der Hilfsprozess lädt WinHTTP

    def test_gleiche_oder_aeltere_version_ist_kein_update(self):
        self.srv.add("v0.6.9", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual((self.upd()["available"], self.upd()["latest"]), (False, V))
        self.assertEqual(self.req("POST", "/update/install")[0], 404)
        self.untouched()

    def test_server_nicht_erreichbar(self):
        self.srv.add(f"v{V1}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.srv.close()
        u = self.check_now()
        self.assertEqual(u["error"], "network")
        self.assertEqual((u["available"], u["latest"]), (True, V1))   # das letzte gute Ergebnis bleibt

    def test_vorabversionen_nur_im_kanal_pre(self):
        self.srv.add(f"v{V}", self.good)
        self.srv.add(f"v{VPRE}-rc1", self.good, pre=True)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual(self.upd()["available"], False)
        (self.data / "config.json").write_text(json.dumps({**self.cfg, "update_channel": "pre"}))
        u = self.check_now()
        self.assertEqual((u["available"], u["latest"]), (True, f"{VPRE}-rc1"))

    def test_release_ohne_signatur_ist_kein_update(self):
        self.srv.add(f"v{V1}", {k: v for k, v in self.good.items() if k != "SHA256SUMS.sig"})
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.assertEqual((self.upd()["available"], self.upd()["error"]), (False, "assets"))
        self.assertEqual(self.req("POST", "/update/install")[0], 404)
        self.untouched()

    # ---------------------------------------------------------------- Automatische Suche ("update_check")
    def set_cfg(self, **extra):
        (self.data / "config.json").write_text(json.dumps({**self.cfg, "update_check_interval": 1, **extra}))

    def test_off_sucht_nur_von_hand_und_die_aenderung_wirkt_ohne_neustart(self):
        self.srv.add(f"v{V1}", self.good)
        self.start(update_check="off", update_check_interval=1)
        time.sleep(3)
        self.assertEqual((self.srv.hits, self.upd()["checked"]), ([], 0))
        self.assertTrue(self.check_now()["available"])   # von Hand geht immer
        n = len(self.srv.hits)
        time.sleep(3)
        self.assertEqual(len(self.srv.hits), n)
        self.set_cfg(update_check="daily")
        self.assertTrue(self.wait_for(lambda: len(self.srv.hits) > n, 10), self.log())

    def test_weekly_sucht_erst_nach_7_tagen(self):
        self.srv.add(f"v{V1}", self.good)
        last = self.data / "update-check.json"
        last.write_text(json.dumps({"checked": int(time.time()) - 6 * 86400}))
        self.start(update_check="weekly", update_check_interval=1)
        time.sleep(3)
        self.assertEqual(self.srv.hits, [])
        last.write_text(json.dumps({"checked": int(time.time()) - 7 * 86400}))
        self.assertTrue(self.wait_for(lambda: self.upd()["available"], 10), self.log())
        n = len(self.srv.hits)
        time.sleep(3)
        self.assertEqual(len(self.srv.hits), n)   # gerade gesucht: eine Woche Ruhe

    def test_weekly_ohne_fruehere_suche_sucht_nach_dem_start(self):
        self.srv.add(f"v{V1}", self.good)
        self.start(update_check="weekly")
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]), self.log())

    def test_ungueltiger_wert_gilt_als_daily(self):
        self.srv.add(f"v{V1}", self.good)
        self.start(update_check=["off"])
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]), self.log())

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
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertEqual(self.exe.read_bytes(), self.new_exe)
        self.assertIn("NEU", (self.inst / "addons" / "unlock" / "addon.json").read_text())
        self.assertFalse((self.inst / "addons" / "other").exists())
        self.assertFalse(any("other.zip" in h for h in self.srv.hits))
        u = self.upd()
        self.assertEqual((u["installed"], u["available"], u["state"]), (V1, False, "idle"))
        self.assertEqual(self.wait_result("ok")["version"], V1)
        self.assertTrue(self.wait_for(lambda: not (self.inst / "Poltergeist.exe.alt").exists() and not (self.data / "updates").exists()
                                      and not (self.inst / "addons" / ".update-alt").exists(), 40), "Reste nicht gelöscht")
        cfg_after = json.loads((self.data / "config.json").read_text())
        for k in ("token", "secret", "port"):
            self.assertEqual(cfg_after[k], cfg_before[k])
        self.assertIn(f"Update auf {V1} erfolgreich", self.log())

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
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())

    def test_falsche_signatur_installiert_nichts(self):
        self.srv.add(f"v{V1}", self.wrong_key)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed")["message"], "signature")
        self.untouched()
        self.assertFalse((self.data / "updates").exists())
        self.assertIn("abgebrochen: signature", self.log())

    def test_der_testschluessel_gilt_nur_mit_der_config(self):
        self.srv.add(f"v{V1}", self.good)   # richtig mit dem Testschlüssel signiert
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
        self.srv.add(f"v{V2}", self.good)
        self.check_now()
        time.sleep(2.1)
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed", r["time"])["message"], "version")
        self.untouched()

    def poll_status(self):
        """Fragt /status alle 50 ms ab (wie Home Assistant bei Hochbetrieb): der Host startet dabei das status_command der Add-ons."""
        stop, count = threading.Event(), [0]

        def run():
            while not stop.is_set():
                try:
                    self.req("GET", "/status")
                    count[0] += 1
                except (OSError, ValueError):
                    pass
                time.sleep(0.05)
        t = threading.Thread(target=run, daemon=True)
        t.start()
        self.addCleanup(lambda: (stop.set(), t.join(5)))
        return count

    def test_rollback_wenn_der_neue_host_sich_nicht_meldet(self):
        self.srv.add(f"v{V1}", self.good)
        self.start(update_test_no_ack=True)   # der neue Host läuft, meldet sich aber nicht
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        polls = self.poll_status()
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        r = self.wait_result("rolled_back", seconds=60)
        self.assertEqual(r["message"], "no_ack")
        self.untouched()
        self.assertGreater(polls[0], 20)
        self.assertEqual(self.req("GET", "/info")[1]["version"], V)   # die alte Fassung läuft wieder
        self.assertFalse((self.inst / "Poltergeist.exe.fehler").exists())
        self.assertFalse((self.inst / "addons" / ".update-alt").exists())
        self.assertIn("alte Fassung wird zurückgestellt", self.log())
        self.assertEqual(self.req("GET", "/status")[1]["plugins"]["unlock"]["farbe"], "blau")   # das Add-on läuft aus dem alten Ordner

    def test_rollback_nicht_moeglich_behaelt_die_alte_fassung(self):
        self.srv.add(f"v{V1}", self.good)
        self.start(update_test_no_ack=True)
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        held = []

        def hold():   # hält die alte Datei im Add-on-Ordner nach dem Austausch fest: der neue Ordner lässt sich nicht entfernen
            while not held:
                try:
                    p = self.inst / "addons" / "unlock" / "addon.json"
                    if "NEU" in p.read_text():
                        f = open(p, "rb")
                        held.append(f)
                except OSError:
                    pass
                time.sleep(0.02)
        t = threading.Thread(target=hold, daemon=True)
        t.start()
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertTrue(self.wait_for(lambda: self.data.joinpath("update-run.json").exists() and "rollback_failed" in self.data.joinpath("update-run.json").read_text(), 60), self.log())
        self.assertTrue((self.inst / "addons" / ".update-alt" / "unlock").exists())   # die alte Fassung bleibt liegen
        self.assertIn("ALT", (self.inst / "addons" / ".update-alt" / "unlock" / "addon.json").read_text())
        self.assertTrue((self.inst / "Poltergeist.exe").exists())
        self.assertIn("nichts wird gelöscht", self.log())
        for f in held:
            f.close()
        held.append(None)   # beendet den Wächter
        self.assertTrue(self.wait_for(lambda: self.upd() is not None, 40))
        self.assertEqual(self.upd()["result"]["message"], "rollback_failed")
        time.sleep(3)
        self.assertTrue((self.inst / "addons" / ".update-alt" / "unlock").exists())   # auch ein Neustart des Hosts räumt das nicht weg

    def test_selbsttest_der_exe(self):
        r = subprocess.run([str(EXE), "--selftest"], creationflags=NOWIN, timeout=30)
        self.assertEqual(r.returncode, 0)

    def test_neue_exe_ohne_bestandenen_selbsttest_wird_nicht_eingesetzt(self):
        self.srv.add(f"v{V1}", self.garbage)   # trägt die richtige Version, ist aber kein Programm
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed")["message"], "selftest")
        self.untouched()
        self.assertEqual(self.req("GET", "/info")[1]["version"], V)   # der alte Host wurde nie angefasst
        self.assertFalse((self.inst / "addons" / ".update-alt").exists())

    def test_waehrend_der_installation_keine_aktionen_und_keine_status_prozesse(self):
        self.srv.delay = 4   # der Download des Zips dauert: so lange gilt "installing"
        self.release_good()
        self.assertEqual(self.req("GET", "/status")[1]["plugins"]["unlock"]["farbe"], "blau")   # merkt sich den letzten Wert
        (self.inst / "addons" / "unlock" / "fake.exe").rename(self.inst / "addons" / "unlock" / "weg.exe")   # ein neuer Start liefe ins Leere
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.req("POST", "/unlock/echo"), (409, {"error": "updating"}))
        s = self.req("GET", "/status")[1]
        self.assertEqual(s["update"]["state"], "installing")
        self.assertEqual(s["plugins"]["unlock"].get("farbe"), "blau")   # der letzte bekannte Wert, ohne Prozess
        self.assertNotIn("error", s["plugins"]["unlock"])
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertIn("Update läuft", self.log())

    def test_absturz_im_tausch_wird_beim_start_zurueckgestellt(self):
        addons = self.inst / "addons"
        (addons / ".update-alt").mkdir()
        shutil.move(str(addons / "unlock"), str(addons / ".update-alt" / "unlock"))   # wie nach einem Stromausfall zwischen den zwei Verschiebungen
        (self.data / "updates" / V1).mkdir(parents=True)
        (self.data / "updates" / V1 / "rest.bin").write_bytes(b"x")
        (self.data / "update-run.json").write_text(json.dumps({"version": V1, "state": "running", "message": "", "time": int(time.time())}))
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: (addons / "unlock" / "addon.json").exists(), 20), self.log())
        self.assertIn("ALT", (addons / "unlock" / "addon.json").read_text())
        r = self.wait_result("failed")
        self.assertEqual(r["message"], "interrupted")
        self.assertTrue(self.wait_for(lambda: not (addons / ".update-alt").exists() and not (self.data / "updates").exists(), 30), "Aufräumen läuft nicht wieder")
        self.assertEqual(self.req("GET", "/status")[1]["plugins"]["unlock"]["farbe"], "blau")

    def test_neuer_host_nach_absturz_im_stand_running_gilt_als_geklappt(self):
        (self.data / "update-run.json").write_text(json.dumps({"version": V, "state": "running", "message": "", "time": int(time.time())}))
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertEqual(self.wait_result("ok")["version"], V)   # die laufende exe trägt schon die Zielversion

    # ---------------------------------------------------------------- weitere Härtungen
    def test_grosse_exe_ueber_1_mb_wird_eingesetzt(self):
        self.assertGreater(len(self.big_exe), 1 << 20)
        self.srv.add(f"v{V1}", self.big)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertEqual(self.exe.read_bytes(), self.big_exe)

    def test_config_ueber_1_mb_wird_nicht_still_abgeschnitten(self):
        (self.data / "config.json").write_text(json.dumps(self.cfg) + " " * (1 << 21))   # gültiges JSON, aber größer als read_file liest
        p = subprocess.Popen([str(self.exe), "--host", "--data", str(self.data)], creationflags=NOWIN)
        self.procs.append(p)
        self.assertEqual(p.wait(15), 2)   # "config.json nicht lesbar" statt einer abgeschnittenen Fassung
        self.assertIn("config.json nicht lesbar", self.log())

    def test_beide_schluessel_gelten_ein_dritter_nicht(self):
        self.cfg["update_pubkey2"] = self.otherpub   # zweiter Schlüssel: die Signatur von "key-other" gilt jetzt
        self.srv.add(f"v{V1}", self.wrong_key)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertEqual(self.wait_result("ok")["version"], V1)

    def test_erster_schluessel_gilt_weiter_und_ein_dritter_wird_abgelehnt(self):
        self.cfg["update_pubkey2"] = self.otherpub
        self.srv.add(f"v{V1}", self.third_key)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]))
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertEqual(self.wait_result("failed")["message"], "signature")
        self.untouched()

    def test_download_adressen_ohne_gross_und_kleinschreibung(self):
        self.srv.upper = True   # "HTTP://127.0.0.1:…" statt "http://…"
        self.srv.add(f"v{V1}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]), self.log())

    def test_ereignis_abweisungen_werden_gedrosselt(self):
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.event("UpdateInstall")
        self.assertTrue(self.wait_for(lambda: self.log().count("Installation abgewiesen") == 1), self.log())
        for _ in range(5):
            self.event("UpdateInstall")
            time.sleep(0.3)
        self.assertEqual(self.log().count("Installation abgewiesen"), 1)   # der Rest wird still verworfen

    def test_ereignis_vom_eigenen_benutzer_vorab_angelegt_wird_benutzt(self):
        h = K.CreateEventW(None, False, False, f"Global\\Poltergeist.UpdateInstall.{data_tag(self.data)}")
        self.assertTrue(h)
        self.addCleanup(K.CloseHandle, h)
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        K.SetEvent(h)
        self.assertTrue(self.wait_for(lambda: "Installation abgewiesen" in self.log()), self.log())   # der Host wartet auf genau dieses Ereignis

    def test_vorab_angelegtes_ereignis_eines_fremden_besitzers_wird_nicht_benutzt(self):
        if ctypes.windll.shell32.IsUserAnAdmin():
            self.skipTest("mit erhöhten Rechten gehört das Ereignis den Administratoren, ein Fremder lässt sich nicht nachstellen")
        h = K.CreateEventW(None, False, False, f"Global\\Poltergeist.UpdateInstall.{data_tag(self.data)}")
        self.assertTrue(h)
        self.addCleanup(K.CloseHandle, h)
        self.srv.add(f"v{V}", self.good)
        self.start(update_strict_owner=True)   # nur Tests: auch der eigene Besitzer gilt als fremd
        self.assertTrue(self.wait_for(lambda: "gehört weder SYSTEM noch den Administratoren" in self.log()), self.log())
        K.SetEvent(h)
        time.sleep(1.5)
        self.assertNotIn("Installation abgewiesen", self.log())

    def helper(self, folder, pid, start):
        return subprocess.run([str(self.exe), "--update-apply", str(folder), str(pid), str(start), "--data", str(self.data)], creationflags=NOWIN, timeout=60).returncode

    def test_apply_beendet_nur_den_geprueften_host(self):
        self.release_good()
        folder = self.data / "updates" / V1
        folder.mkdir(parents=True)
        self.assertEqual(self.helper(folder, self.host.pid, 1), 1)   # falsche Startzeit: die PID gehört nicht (mehr) dem Host
        self.assertEqual(json.loads((self.data / "update-run.json").read_text())["message"], "host")
        self.assertEqual(self.req("GET", "/info")[1]["version"], V)   # der Host lebt noch
        self.untouched()

    def test_apply_loescht_nichts_ausserhalb_von_updates_und_ohne_lesbare_config(self):
        self.release_good()
        fremd = self.dir / "fremd" / V1
        fremd.mkdir(parents=True)
        (fremd / "wichtig.txt").write_text("x")
        self.assertEqual(self.helper(fremd, self.host.pid, 1), 1)
        self.assertTrue((fremd / "wichtig.txt").exists())
        self.assertIn("liegt nicht in", self.log())
        folder = self.data / "updates" / V1
        folder.mkdir(parents=True)
        (folder / "wichtig.txt").write_text("x")
        good_cfg = (self.data / "config.json").read_text()
        (self.data / "config.json").write_text("{kaputt")
        self.assertEqual(self.helper(folder, self.host.pid, 1), 1)
        (self.data / "config.json").write_text(good_cfg)
        self.assertTrue((folder / "wichtig.txt").exists())   # nichts gelöscht
        self.assertIn("config.json nicht lesbar, nichts verändert", self.log())
        self.untouched()

    def test_uninstall_eintrag_bekommt_die_neue_version(self):
        key = rf"Software\Poltergeist-Test\{data_tag(self.data)}"
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, key) as k:   # ein Testschlüssel, nie die echte Registry
            winreg.SetValueEx(k, "DisplayVersion", 0, winreg.REG_SZ, V)
        self.addCleanup(lambda: winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key))
        self.release_good()
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.wait_result("ok")
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
            self.assertEqual(winreg.QueryValueEx(k, "DisplayVersion")[0], V1)

    def test_hilfsprozess_meldet_ob_er_aus_dem_job_ausgebrochen_ist(self):
        self.release_good()
        self.assertEqual(self.req("POST", "/update/install")[0], 202)
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertRegex(self.log(), "Hilfsprozess (ist aus dem Job ausgebrochen|läuft trotz Ausbrechen noch in einem Job|konnte nicht aus dem Job ausbrechen)")

    # ---------------------------------------------------------------- Tray
    def test_tray_meldet_einmal_installiert_ueber_das_ereignis_und_startet_neu(self):
        self.release_good()
        tray = subprocess.Popen([str(self.exe), "--tray", "--data", str(self.data)], creationflags=NOWIN)
        self.procs.append(tray)
        f = self.data / "tray.log"
        text = lambda: f.read_text(encoding="utf-8") if f.exists() else ""
        self.assertTrue(self.wait_for(lambda: f"Update verfügbar: Poltergeist {V1} ist verfügbar" in text()), text())
        self.check_now()
        time.sleep(2)
        self.assertEqual(text().count("Update verfügbar"), 1)   # einmal je Version
        self.event("UpdateInstall")
        self.assertTrue(self.wait_for(lambda: self.req("GET", "/info")[1]["version"] == V1, 45), self.log())
        self.assertTrue(self.wait_for(lambda: "Programm hat sich geändert, das Tray startet neu" in text(), 20), text())
        self.assertTrue(self.wait_for(lambda: f"Poltergeist wurde auf {V1} aktualisiert." in text(), 20), text())
        self.assertEqual(self.exe.read_bytes(), self.new_exe)

    def test_ereignis_ohne_update_aendert_nichts(self):
        self.srv.add(f"v{V}", self.good)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["checked"] > 0))
        self.event("UpdateInstall")
        self.assertTrue(self.wait_for(lambda: self.upd().get("result", {}).get("message") == "no_update"), self.log())
        self.untouched()

    def test_tray_beobachtet_public_auch_wenn_der_host_erst_spaeter_startet(self):
        self.srv.add(f"v{V1}", self.good)
        tray = subprocess.Popen([str(self.exe), "--tray", "--data", str(self.data)], creationflags=NOWIN)   # public\ gibt es noch nicht
        self.procs.append(tray)
        f = self.data / "tray.log"
        text = lambda: f.read_text(encoding="utf-8") if f.exists() else ""
        time.sleep(1.5)
        self.start()
        self.assertTrue(self.wait_for(lambda: self.upd()["available"]), self.log())
        (self.inst / "addons" / "neu.txt").write_text("x")   # irgendeine Änderung im Add-on-Ordner weckt das Tray: es setzt die Beobachtung neu an
        self.assertTrue(self.wait_for(lambda: f"Update verfügbar: Poltergeist {V1} ist verfügbar" in text(), 15), text())

@unittest.skipUnless((ROOT / "intern").exists(), "intern/ fehlt (Signierskripte gibt es nur im Arbeitsrepo)")
class KeyTools(unittest.TestCase):
    """intern/protect-update-key.ps1 und die Prüfungen von intern/sign-release.ps1: nur mit Testschlüsseln und Testpasswort in einem Scratch-Ordner.
    Das Passwort per Parameter gibt es nur mit -TestModus; der echte Schlüssel wird nie berührt."""
    PW = "test-passwort-123"

    @classmethod
    def setUpClass(cls):
        WORK.mkdir(parents=True, exist_ok=True)

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=WORK))
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.key, self.pub = newkey("key-tools-a")
        self.key2, self.pub2 = newkey("key-tools-b")

    def run_ps(self, script, *args, ok=True):
        r = ps("-File", str(ROOT / "intern" / script), *args)
        if ok:
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        else:
            self.assertNotEqual(r.returncode, 0, r.stdout)
        return r.stdout + r.stderr

    def test_verschluesseln_loescht_erst_nach_der_gegenprobe_und_signieren_fragt_das_passwort(self):
        blob = (self.key / "private.blob").read_bytes()
        self.run_ps("protect-update-key.ps1", "-Dir", str(self.key), "-TestModus", "-TestPassword", self.PW)
        self.assertFalse((self.key / "private.blob").exists())
        enc = (self.key / "private.blob.enc").read_bytes()
        self.assertTrue(enc.startswith(b"PGKEY1"))
        self.assertNotIn(blob[8:40], enc)   # nichts vom Schlüssel im Klartext
        rel = self.dir / "rel"
        rel.mkdir()
        (rel / "Poltergeist-Setup.exe").write_bytes(b"MZ")
        self.run_ps("sign-release.ps1", "-Dir", str(rel), "-KeyDir", str(self.key), "-TestModus", "-TestPassword", self.PW)
        self.assertEqual(len((rel / "SHA256SUMS.sig").read_bytes()), 64)
        out = self.run_ps("sign-release.ps1", "-Dir", str(rel), "-KeyDir", str(self.key), "-TestModus", "-TestPassword", "falsch-falsch-falsch", ok=False)
        self.assertIn("Falsches Passwort", out)
        self.run_ps("protect-update-key.ps1", "-Dir", str(self.key), "-TestModus", "-TestPassword", self.PW, ok=False)   # nichts überschreiben

    def test_passwort_per_parameter_nur_im_testmodus(self):
        self.assertIn("nur mit -TestModus", self.run_ps("protect-update-key.ps1", "-Dir", str(self.key), "-TestPassword", self.PW, ok=False))
        self.assertTrue((self.key / "private.blob").exists())   # nichts geändert
        self.assertIn("nur mit -TestModus", self.run_ps("sign-release.ps1", "-Dir", str(self.dir), "-KeyDir", str(self.key), "-TestPassword", self.PW, ok=False))

    def release_dir(self, exe, version=V, pubs=None):
        """Ein Scratch-'Repo' mit intern\\, core\\native\\version.h und update.cpp (mit den Test-Schlüsseln), damit die Prüfungen sich testen lassen."""
        repo = self.dir / "repo"
        shutil.rmtree(repo, ignore_errors=True)
        shutil.copytree(ROOT / "intern", repo / "intern", ignore=shutil.ignore_patterns("__pycache__"))
        (repo / "core" / "native").mkdir(parents=True)
        (repo / "core" / "native" / "version.h").write_text(f'#define APP_VERSION "{version}"\n')
        a, b = pubs or (self.pub, self.pub2)
        (repo / "core" / "native" / "update.cpp").write_text(f'static const char PUBKEY_HEX[] = "{a}";\nstatic const char PUBKEY2_HEX[] = "{b}";\n')
        rel = self.dir / "rel"
        shutil.rmtree(rel, ignore_errors=True)
        rel.mkdir()
        (rel / "Poltergeist-Setup.exe").write_bytes(exe)
        return repo, rel

    def sign(self, repo, rel, tag, ok=True, key=None):
        r = ps("-File", str(repo / "intern" / "sign-release.ps1"), "-Dir", str(rel), "-Tag", tag, "-KeyDir", str(key or self.key))
        if ok:
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        else:
            self.assertNotEqual(r.returncode, 0, r.stdout)
        return r.stdout + r.stderr

    def exe_with(self, version, *keys):
        return b"MZ" + b"".join(k.encode() + b"\0" for k in keys) + b"\x01PGVER\x02" + version.encode() + b"\x00" + b"\x01PGVER\x02" + b"\0"

    def test_signieren_prueft_tag_version_und_schluessel(self):
        good = self.exe_with(V, self.pub, self.pub2)
        repo, rel = self.release_dir(good)
        self.assertIn("Pruefung ok", self.sign(repo, rel, f"v{V}"))
        self.assertTrue((rel / "SHA256SUMS.sig").exists())
        for f in ("SHA256SUMS", "SHA256SUMS.sig"):
            (rel / f).unlink()
        self.assertIn(f"der Tag ist v{V1}", self.sign(repo, rel, f"v{V1}", ok=False))
        self.assertFalse((rel / "SHA256SUMS").exists())   # nichts signiert
        self.assertIn("-Tag fehlt", self.sign(repo, rel, "", ok=False))   # ohne Tag nie

    def test_signieren_lehnt_eine_test_exe_ab(self):
        repo, rel = self.release_dir(self.exe_with(V1, self.pub, self.pub2), version=V)   # gebaut mit -TestVersion (höhere Version)
        out = self.sign(repo, rel, f"v{V1}", ok=False)
        self.assertIn("version.h", out)
        self.assertFalse((rel / "SHA256SUMS.sig").exists())

    def test_signieren_lehnt_falschen_oeffentlichen_schluessel_ab(self):
        repo, rel = self.release_dir(self.exe_with(V, self.pub, self.pub2), pubs=(self.pub2, self.pub2))   # update.cpp kennt den Schlüssel von key-tools-a nicht
        self.assertIn("steht in update.cpp weder als PUBKEY_HEX", self.sign(repo, rel, f"v{V}", ok=False))
        repo, rel = self.release_dir(self.exe_with(V, self.pub), pubs=(self.pub, self.pub2))   # die exe enthält den zweiten Schlüssel nicht
        self.assertIn("steht nicht in der exe", self.sign(repo, rel, f"v{V}", ok=False))

    def test_signieren_mit_dem_zweiten_schluessel_ist_moeglich(self):
        repo, rel = self.release_dir(self.exe_with(V, self.pub, self.pub2))
        self.sign(repo, rel, f"v{V}", key=self.key2)
        self.assertEqual(len((rel / "SHA256SUMS.sig").read_bytes()), 64)

    def test_die_echte_test_exe_wird_vom_echten_skript_abgelehnt(self):
        """Gegen das echte Repo: die mit -TestVersion gebaute exe (höhere Version) passt nicht zu version.h. Die Prüfung bricht ab, bevor ein Schlüssel gelesen wird."""
        if not NEW_EXE.exists():
            self.skipTest(f"{V1}-Testexe nicht gebaut")
        rel = self.dir / "rel"
        rel.mkdir()
        shutil.copy(NEW_EXE, rel / "Poltergeist-Setup.exe")
        out = self.run_ps("sign-release.ps1", "-Dir", str(rel), "-Tag", f"v{V1}", "-KeyDir", str(self.key), ok=False)
        self.assertIn("version.h", out)
        self.assertFalse((rel / "SHA256SUMS.sig").exists())


if __name__ == "__main__":
    unittest.main()
