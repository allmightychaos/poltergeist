"""Tests des gw2-Add-ons: Template-Matching auf Bilddateien und Add-on-Form. Läuft ohne Spiel.
Aufruf (im Ordner gw2/):  py -m unittest discover -s tests"""
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

import poltergeist_gw2 as g

IMAGES = Path(__file__).resolve().parents[1] / "images"


class Matching(unittest.TestCase):
    def setUp(self):
        self.tpl = g.load_template(IMAGES / "anmelden-gw2.png")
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
        play = g.load_template(IMAGES / "spielen-gw2.png")
        h, w = play.shape
        self.screen[100:100 + h, 100:100 + w] = play
        score, _ = g.find(self.screen, self.tpl)
        self.assertLess(score, g.DEFAULTS["threshold"])


class Vorlagen(unittest.TestCase):
    """Deutsch und Englisch, auf fremdem Hintergrund und skaliert."""

    def bildschirm(self, tpl, grau, scale):
        import cv2
        h, w = tpl.shape
        s = np.full((300, 500), grau, dtype=np.uint8)
        s[100:100 + h, 120:120 + w] = tpl
        return cv2.resize(s, None, fx=scale, fy=scale, interpolation=cv2.INTER_CUBIC)

    def test_jede_vorlage_trifft_nur_ihren_knopf(self):
        alle = g._templates({"images_dir": IMAGES})
        self.assertEqual([len(t) for t in alle.values()], [2, 2])
        for knopf, vorlagen in alle.items():
            for tpl in vorlagen:
                for grau in (20, 235):
                    for scale in (1.0, 1.25, 1.5):
                        screen = self.bildschirm(tpl, grau, scale)
                        with mock.patch.object(g, "screenshot", lambda u: (screen, 0, 0)):
                            r = g.scan(None, alle)
                        for name, (score, _) in r.items():
                            with self.subTest(knopf=knopf, name=name, grau=grau, scale=scale):
                                if name == knopf:
                                    self.assertGreaterEqual(score, 0.90)
                                else:
                                    self.assertLess(score, 0.70)

    def test_eigener_ordner_mit_nur_einer_sprache(self):
        import cv2
        bild = g.load_template(IMAGES / "anmelden-gw2.png")
        with tempfile.TemporaryDirectory() as d:
            cv2.imwrite(str(Path(d) / "anmelden-gw2.jpg"), bild)
            with self.assertRaises(FileNotFoundError):   # "Spielen" fehlt ganz
                g._templates({"images_dir": d})
            cv2.imwrite(str(Path(d) / "play-gw2-en.jpg"), bild)
            self.assertEqual([len(t) for t in g._templates({"images_dir": d}).values()], [1, 1])


class Ablauf(unittest.TestCase):
    """run_sequence mit gemockten Bildschirm-/Klick-/Prozessfunktionen und falscher Uhr: prüft nur die Ablauflogik."""

    def run_seq(self, scans, running=False, mouse=None, closed_after=None, keys=None, click_ok=True, alive_seq=None, **cfg):
        """scans: Liste (je Scan ein Eintrag; der letzte bleibt stehen) oder Funktion Zeit -> Scan.
        mouse: Funktion (Zeit, Klickzahl) -> Position, Standard: Maus bleibt, wo geklickt wurde.
        closed_after: Zeit in s, ab der Gw2-64.exe nicht mehr läuft. keys: Funktion Zeit -> Tick der letzten Eingabe (Standard: seit dem Start nichts).
        click_ok: Rückgabe von click(). alive_seq: Antworten von gw2_running() nach dem Start (danach läuft es). Gezählte Fokus-Aufrufe: self.focus_calls."""
        c = {**g.DEFAULTS, "login_timeout": 5, "play_timeout": 300, **cfg}
        clock, clicks, started, calls = [0.0], [], [], [0]
        last = [(0, 0)]
        mouse = mouse or (lambda t, n: last[0])
        keys = keys or (lambda t: 1000)
        self.focus_calls = focus_calls = []
        alive_seq = list(alive_seq or [])

        def scan(u, t):
            if callable(scans):
                return scans(clock[0])
            i = min(calls[0], len(scans) - 1)
            calls[0] += 1
            return scans[i]

        def click(u, x, y, log=None):
            clicks.append((x, y))
            last[0] = (x, y)
            return click_ok

        def alive():
            if not started:
                return running
            if alive_seq:
                return alive_seq.pop(0)
            return closed_after is None or clock[0] < closed_after

        def sleep(s):
            clock[0] += s

        with mock.patch.object(g, "gw2_running", alive), \
                mock.patch.object(g, "_user32", lambda: None), \
                mock.patch.object(g, "focus_gw2", lambda u, log: focus_calls.append(clock[0]) or True), \
                mock.patch.object(g, "last_input", lambda u: keys(clock[0])), \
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


    def test_phase_1_nutzer_am_pc_fenster_kommt_nur_einmal_nach_vorn(self):
        res, clicks, _ = self.run_seq([{"login": self.NONE, "play": self.NONE}], login_timeout=30,
                                      keys=lambda t: 1000 if t < 1 else 5000)   # gemockte Uhr: läuft ohne Wartezeit
        self.assertEqual((res, clicks, len(self.focus_calls)), ("timeout-login", [], 1))

    def test_phase_1_niemand_da_fenster_wird_wieder_geholt(self):   # Kaltstart: andere Programme legen sich darüber
        res, _, _ = self.run_seq([{"login": self.NONE, "play": self.NONE}], login_timeout=30)
        self.assertEqual(res, "timeout-login")
        self.assertGreater(len(self.focus_calls), 5)

    def test_vor_dem_login_klick_noch_einmal(self):
        n, l = self.NONE, self.LOGIN
        res, clicks, _ = self.run_seq([{"login": n, "play": n}, {"login": n, "play": n}, {"login": l, "play": n}, {"login": n, "play": n}], play_timeout=5)
        self.assertEqual((res, clicks, len(self.focus_calls)), ("timeout-play", [(10, 20)], 3 + 1 + 3))   # Phase 1: je Runde und vor dem Klick, danach je Runde (Nutzer ruhig)

    def test_tastatur_des_nutzers_kein_fokus_und_kein_zweiter_klick(self):
        n, l = self.NONE, self.LOGIN
        res, clicks, _ = self.run_seq(lambda t: {"login": l, "play": n} if t < 6 else {"login": n, "play": n},
                                      keys=lambda t: 1000 if t < 8 else 5000, play_timeout=30)
        self.assertEqual((res, clicks, len(self.focus_calls)), ("timeout-play", [(10, 20)], 2 + 1))   # Phase 1: 2; Phase 2: nur vor der Eingabe

    def test_tastatur_waehrend_anmelden_sichtbar_user_active(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}], keys=lambda t: 1000 if t < 8 else 5000)
        self.assertEqual((res, clicks, len(self.focus_calls)), ("user-active", [(10, 20)], 2))

    def test_eigene_eingabe_beim_entsperren_zaehlt_nicht(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}], keys=lambda t: 1000)   # PIN-Tippen vor dem Start
        self.assertEqual((res, clicks), ("login-failed", [(10, 20), (10, 20)]))

    def test_klick_scheitert_ist_nicht_ok(self):
        res, clicks, _ = self.run_seq([{"login": self.NONE, "play": self.PLAY}], click_ok=False)
        self.assertEqual((res, clicks), ("click-failed", [(30, 40)]))

    def test_klick_auf_anmelden_scheitert_dauerhaft_timeout(self):
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}], click_ok=False)
        self.assertEqual(res, "timeout-login")

    def test_einmal_nicht_gefunden_ist_noch_nicht_beendet(self):
        n = self.NONE
        res, clicks, _ = self.run_seq([{"login": self.LOGIN, "play": n}, {"login": n, "play": n}, {"login": n, "play": n}, {"login": n, "play": self.PLAY}],
                                      alive_seq=[True, False, True])
        self.assertEqual(res, "ok")

    def test_zweimal_nicht_gefunden_ist_beendet(self):
        res, _, _ = self.run_seq([{"login": self.LOGIN, "play": self.NONE}, {"login": self.NONE, "play": self.NONE}], alive_seq=[True, False, False])
        self.assertEqual(res, "closed")


class Fokus(unittest.TestCase):
    def test_schon_im_vordergrund_kein_alt_tipp(self):
        u = mock.MagicMock()
        u.GetForegroundWindow.return_value = 77
        with mock.patch.object(g, "_gw2_windows", lambda user32: [77]):
            self.assertTrue(g.focus_gw2(u, lambda m: None))
        u.keybd_event.assert_not_called()
        u.SetForegroundWindow.assert_not_called()

    def test_anderes_fenster_vorn_wird_geholt(self):
        u = mock.MagicMock()
        u.GetForegroundWindow.return_value = 5
        with mock.patch.object(g, "_gw2_windows", lambda user32: [77]):
            g.focus_gw2(u, lambda m: None)
        u.SetForegroundWindow.assert_called_once_with(77)

    def test_kein_fenster_nichts_zu_tun(self):
        u = mock.MagicMock()
        with mock.patch.object(g, "_gw2_windows", lambda user32: []):
            self.assertFalse(g.focus_gw2(u, lambda m: None))
        u.keybd_event.assert_not_called()


class AddonForm(unittest.TestCase):
    def test_start_laeuft_als_kindprozess(self):
        act = g.ADDON["actions"]["start"]
        self.assertEqual((act["context"], act["child"]), ("user", "start"))
        self.assertIn("start", g.ADDON["children"])

    def test_standard_ist_an_und_bilder_vorhanden(self):
        self.assertIs(g.DEFAULTS["enabled"], True)
        for n in sum(g.TEMPLATES.values(), ()):
            self.assertTrue((IMAGES / f"{n}.png").exists(), n)


if __name__ == "__main__":
    unittest.main()
