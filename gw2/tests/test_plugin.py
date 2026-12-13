"""Tests des gw2-Plugins: Template-Matching auf Bilddateien und Plugin-Form. Läuft ohne Spiel.
Aufruf (im Ordner gw2/):  py -m unittest discover -s tests"""
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

import poltergeist_gw2 as g

IMAGES = Path(__file__).resolve().parents[1] / "images"


class Matching(unittest.TestCase):
    def setUp(self):
        self.tpl = g.load_template(IMAGES / "anmelden-gw2.jpg")
        rng = np.random.default_rng(1)
        self.screen = rng.integers(0, 255, (900, 1600), dtype=np.uint8)

    def test_treffer_an_bekannter_stelle(self):
        h, w = self.tpl.shape
        self.screen[300:300 + h, 500:500 + w] = self.tpl
        score, (x, y) = g.find(self.screen, self.tpl)
        self.assertGreaterEqual(score, 0.95)
        self.assertLessEqual(abs(x - (500 + w // 2)), 2)
        self.assertLessEqual(abs(y - (300 + h // 2)), 2)

    def test_kein_treffer_unter_schwelle(self):
        score, _ = g.find(self.screen, self.tpl)
        self.assertLess(score, g.DEFAULTS["threshold"])

    def test_zwei_buttons_nicht_verwechselt(self):
        play = g.load_template(IMAGES / "spielen-gw2.jpg")
        h, w = play.shape
        self.screen[100:100 + h, 100:100 + w] = play
        score, _ = g.find(self.screen, self.tpl)
        self.assertLess(score, g.DEFAULTS["threshold"])


class Ablauf(unittest.TestCase):
    """run_sequence mit gemockten Bildschirm-/Klick-/Prozessfunktionen: prüft nur die Ablauflogik."""

    def run_seq(self, scans, running=False, **cfg):
        c = {**g.DEFAULTS, "login_timeout": 5, "play_timeout": 5, **cfg}
        seq, clicks, started = iter(scans), [], []
        with mock.patch.object(g, "gw2_running", lambda: running), \
                mock.patch.object(g, "_user32", lambda: None), \
                mock.patch.object(g, "focus_gw2", lambda u, log: None), \
                mock.patch.object(g, "_templates", lambda cfg: {"login": 1, "play": 2}), \
                mock.patch.object(g, "scan", lambda u, t: next(seq)), \
                mock.patch.object(g, "click", lambda u, x, y, log=None: clicks.append((x, y))), \
                mock.patch.object(g.subprocess, "Popen", lambda *a, **k: started.append(a)), \
                mock.patch.object(g.time, "sleep", lambda s: None):
            return g.run_sequence(c, lambda m: None), clicks, started

    def test_login_dann_spielen(self):
        none, login, play = (0.1, None), (1.0, (10, 20)), (1.0, (30, 40))
        res, clicks, started = self.run_seq([{"login": login, "play": none}, {"login": none, "play": none}, {"login": none, "play": play}])
        self.assertEqual((res, clicks, len(started)), ("ok", [(10, 20), (30, 40)], 1))

    def test_spielen_direkt_ohne_login_klick(self):
        none, play = (0.1, None), (1.0, (30, 40))
        res, clicks, _ = self.run_seq([{"login": none, "play": play}, {"login": none, "play": play}])
        self.assertEqual((res, clicks), ("ok", [(30, 40)]))

    def test_laeuft_schon_startet_und_klickt_nichts(self):
        res, clicks, started = self.run_seq([], running=True)
        self.assertEqual((res, clicks, started), ("already-running", [], []))

    def test_timeout_ohne_buttons(self):
        res, clicks, _ = self.run_seq([], login_timeout=0)
        self.assertEqual((res, clicks), ("timeout-login", []))


class PluginForm(unittest.TestCase):
    def test_start_laeuft_als_kindprozess(self):
        act = g.PLUGIN["actions"]["start"]
        self.assertEqual((act["context"], act["child"]), ("user", "start"))
        self.assertIn("start", g.PLUGIN["children"])

    def test_standard_ist_an_und_bilder_vorhanden(self):
        self.assertIs(g.DEFAULTS["enabled"], True)
        for n in ("anmelden-gw2.jpg", "spielen-gw2.jpg"):
            self.assertTrue((IMAGES / n).exists())


if __name__ == "__main__":
    unittest.main()
