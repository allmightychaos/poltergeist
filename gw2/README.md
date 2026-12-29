# gw2 – Guild Wars 2 starten (Add-on für Poltergeist)

Add-on `gw2` für [Poltergeist](../README.md): `POST /gw2/start` startet `Gw2-64.exe`, klickt im Launcher per
Bilderkennung (OpenCV Template Matching) "Anmelden" und "Spielen". Bedient wird nur der **Launcher**, im Spiel selbst wird nichts automatisiert.
**Der Launcher darf Deutsch oder Englisch sein**, das erkennt das Add-on ohne Einstellung. Die Vorlagen in `images/` zeigen nur das Innere der Knöpfe ("Anmelden"/"Log in", "Spielen"/"Play") ohne Hintergrund, damit das Launcher-Theme keine Rolle spielen sollte (am Launcher noch nicht mit allen Themes geprüft).
Der PC muss angemeldet und entsperrt sein (dafür gibt es `unlock`).

| Datei | Zweck |
|---|---|
| `addon.json` | Manifest: Aktionen `start` und `diag` (beide `run_as: user`; `diag` ist `hidden` und fehlt als Button in Home Assistant), Titel/Symbole für `/info`, Anzeige `running`, Status `running` (`Gw2-64.exe` läuft), Einstellungen |
| `run_addon.py` | Einstieg von `gw2.exe` (`start`, `diag`, `check`); Einstellungen kommen als `SET_<NAME>`, Log nach `SET_LOG_FILE` |
| `poltergeist_gw2/` | Erkennungs- und Klicklogik (Python-Paket) |
| `build-addon.ps1` | baut mit PyInstaller `gw2.exe` samt Bildern aus `images\` und packt `gw2.zip` (Python mit PyInstaller nötig) |
| `images/` | Vorlagen der Buttons: `anmelden-gw2.png`, `login-gw2-en.png`, `spielen-gw2.png`, `play-gw2-en.png` |

Einstellungen (`plugins.gw2` in der `config.json`): `enabled`, `gw2_exe` (Standard: `C:\Program Files\Guild Wars 2\Gw2-64.exe`, anpassen),
`images_dir` (eigene Vorlagen unter denselben Namen, `.png` oder `.jpg`; eine Sprache je Knopf genügt), `threshold` (0,80), `login_timeout` (120 s), `play_timeout` (180 s). HA-YAML für `/gw2/start`: [core/README.md](../core/README.md).

Anmelden: "Anmelden" wird höchstens zweimal geklickt, je 20 s Wartezeit auf "Spielen" (ohne das Fenster nach vorn zu holen). Bleibt der Button, endet der
Lauf mit `login-failed` (im Launcher einmal von Hand anmelden und das Passwort speichern); wurde die Maus bewegt oder eine Taste gedrückt (nicht vom Add-on selbst,
auch nicht beim Entsperren davor), mit `user-active`, ohne weiter Fokus zu nehmen; schließt jemand das Spiel (zweimal hintereinander nicht gefunden), mit `closed`.
Als Fenster zählt nur der Launcher/das Spiel (Prozess `Gw2-64.exe`, ersatzweise Titel genau "Guild Wars 2"), es kommt höchstens zweimal in Phase 1 nach vorn
und gar nicht, wenn es schon vorn steht. Scheitert ein Klick, endet der Lauf mit `click-failed` (bei "Anmelden" in Phase 1 nach Ablauf von `login_timeout` mit `timeout-login`). Danach wartet es bis `play_timeout` auf "Spielen" (z. B. bei Updates).

Bauen: `.\build-addon.ps1`, Ergebnis ist eine Zip zum Hinzufügen über das Tray (rund 72 MB wegen Python und OpenCV). Den Ablauf ohne Klicks prüft
die Aktion `diag` (loggt Rechte, Desktop, Cursor).
