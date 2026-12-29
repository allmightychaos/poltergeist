"""Tests des gw2-Add-ons: Ablauflogik (mit Attrappen) und Bildvergleich auf Bilddateien, dazu die Add-on-Form. Läuft ohne Spiel,
ohne Eingaben und ohne Bildschirm. Baut dafür das Testprogramm pruefung.cpp (braucht Visual Studio 2022 mit C++).
Aufruf (im Ordner gw2/):  py -m unittest discover -s tests"""
import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

GW2 = Path(__file__).resolve().parents[1]
IMAGES = GW2 / "images"


def build(out):
    vs = subprocess.run([os.environ["ProgramFiles(x86)"] + r"\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-products", "*",
                         "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                        capture_output=True, text=True).stdout.strip()
    sources = " ".join(f'"{p}"' for p in (GW2 / "tests" / "pruefung.cpp", GW2 / "native" / "ablauf.cpp", GW2 / "native" / "bild.cpp"))
    bat = out / "build.bat"
    bat.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>nul\n@cl /nologo /utf-8 /std:c++17 /EHsc /W4 /O2 /MT '
                   f'/DUNICODE /D_UNICODE /Fo"{out}\\\\" /Fe"{out}\\pruefung.exe" {sources} /link user32.lib ole32.lib windowscodecs.lib\n',
                   encoding="mbcs")
    r = subprocess.run(["cmd", "/c", str(bat)], capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise RuntimeError(r.stdout + r.stderr)
    return out / "pruefung.exe"


def setUpModule():
    global OUT, EXE
    OUT = Path(tempfile.mkdtemp())
    EXE = build(OUT)


def tearDownModule():
    shutil.rmtree(OUT, ignore_errors=True)


def pruefung(*args):
    return subprocess.run([str(EXE), *map(str, args)], capture_output=True, text=True, errors="replace", timeout=60,
                          creationflags=subprocess.CREATE_NO_WINDOW)


class Pruefung(unittest.TestCase):
    """Jeder Testfall aus pruefung.cpp als eigener Unterfall."""

    def test_faelle(self):
        names = pruefung("liste").stdout.split()
        self.assertGreater(len(names), 25)
        for name in names:
            with self.subTest(name), tempfile.TemporaryDirectory() as tmp:
                r = pruefung("test", name, IMAGES, tmp)
                self.assertEqual(r.returncode, 0, r.stdout)


class AddonForm(unittest.TestCase):
    manifest = json.loads((GW2 / "addon.json").read_text(encoding="utf-8"))

    def test_start_laeuft_in_der_benutzersitzung(self):
        self.assertEqual(self.manifest["exe"], "gw2.exe")
        self.assertEqual(self.manifest["actions"]["start"]["run_as"], "user")

    def test_standardwerte_wie_in_der_exe(self):
        d = self.manifest["defaults"]
        with tempfile.TemporaryDirectory() as tmp:
            out = pruefung("test", "standardwerte", IMAGES, tmp).stdout.strip()
        self.assertEqual(out, f'{int(d["enabled"])} {d["threshold"]:.2f} {d["login_timeout"]} {d["play_timeout"]} {d["gw2_exe"]}|{d["images_dir"]}')

    def test_bilder_vorhanden(self):
        for n in ("anmelden-gw2", "login-gw2-en", "spielen-gw2", "play-gw2-en"):
            self.assertTrue((IMAGES / f"{n}.png").exists(), n)


if __name__ == "__main__":
    unittest.main()
