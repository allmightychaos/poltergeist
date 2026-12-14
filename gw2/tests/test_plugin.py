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
    """run_sequence mit gemockten Bildschirm-/Klick-/Prozessfunktionen und falscher Uhr: prüft nur die Ablauflogik."""

    def run_seq(self, scans, running=False, mouse=None, closed_after=None, **cfg):
        """scans: Liste (je Scan ein Eintrag; der letzte bleibt stehen) oder Funktion Zeit -> Scan.
        mouse: Funktion (Zeit, Klickzahl) -> Position, Standard: Maus bleibt, wo geklickt wurde.
        closed_after: Zeit in s, ab der Gw2-64.exe nicht mehr läuft."""
        c = {**g.DEFAULTS, "login_timeout": 5, "play_timeout": 300, **cfg}
        clock, clicks, started, calls = [0.0], [], [], [0]
        last = [None]
        mouse = mouse or (lambda t, n: last[0])

        def scan(u, t):
            if callable(scans):
                return scans(clock[0])
            i = min(calls[0], len(scans) - 1)
            calls[0] += 1
            return scans[i]

        def click(u, x, y, log=None):
            clicks.append((x, y))
            last[0] = (x, y)

        def alive():
            if not started:
                return running
            return closed_after is None or clock[0] < closed_after

        def sleep(s):
            clock[0] += s

        with mock.patch.object(g, "gw2_running", alive), \
                mock.patch.object(g, "_user32", lambda: None), \
                mock.patch.object(g, "focus_gw2", lambda u, log: None), \
                mock.patch.object(g, "_templates", lambda cfg: {"login": 1, "play": 2}), \
                mock.patch.object(g, "scan", scan), mock.patch.object(g, "click", click), \
                mock.patch.object(g, "cursor_pos", lambda u: mouse(clock[0], len(clicks))), \
                mock.patch.object(g, "_now", lambda: clock[0]), \
                mock.patch.object(g.subprocess, "Popen", lambda *a, **k: started.append(a)), \
                mock.patch.object(g.time, "sleep", sleep):
            res = g.run_sequence(c, lambda m: None)
        return res, clicks, started

    NONE, LOGIN, PLAY = (0.1, None), (1.0, (10, 20)), (1.0, (30, 40))

    def test_login_dann_spielen(self):
        n, l, p = self.NONE, self.LOGIN, self.PLAY
        res, clicks, started = self.run_seq([{"login": l, "play": n}, {"login": n, "play": n}, {"login": n, "play": p}])
        self.assertEqual((res, clicks, len(started)), ("ok", [(10, 20), (30, 40)], 1))

    def test_spielen_direkt_ohne_login_klick(self):
        n, p = self.NONE, self.PLAY
        res, clicks, _ = self.run_seq([{"login": n, "play": p}])
        self.assertEqual((res, clicks), ("ok", [(30, 40)]))

    def test_laeuft_schon_startet_und_klickt_nichts(self):
        res, clicks, started = self.run_seq([], running=True)
        self.assertEqual((res, clicks, started), ("already-running", [], []))

    def test_timeout_ohne_buttons(self):
        res, clicks, _ = self.run_seq([{"login": self.NONE, "play": self.NONE}], login_timeout=0)
        self.assertEqual((res, clicks), ("timeout-login", []))

    def test_login_schlaegt_fehl_genau_zwei_klicks_dann_ende(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}])
        self.assertEqual((res, clicks), ("login-failed", [(10, 20), (10, 20)]))

    def test_maus_bewegt_kein_zweiter_klick(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}], mouse=lambda t, n: (10, 20) if t < 10 else (500, 500))
        self.assertEqual((res, clicks), ("user-active", [(10, 20)]))

    def test_spiel_beendet(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}], closed_after=8)
        self.assertEqual((res, clicks), ("closed", [(10, 20)]))

    def test_anmelden_weg_und_spielen_erst_nach_langem_update(self):
        n, l, p = self.NONE, self.LOGIN, self.PLAY
        res, clicks, _ = self.run_seq(lambda t: {"login": l, "play": n} if t < 6 else {"login": n, "play": p if t > 120 else n})
        self.assertEqual((res, clicks), ("ok", [(10, 20), (30, 40)]))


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
