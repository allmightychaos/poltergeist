# gw2 – Guild Wars 2 starten (Add-on für Poltergeist)

Add-on `gw2` für [Poltergeist](../README.md) (künftiges Repo `poltergeist-gw2`): `POST /gw2/start` startet `Gw2-64.exe`, klickt im Launcher per
Bilderkennung (OpenCV Template Matching) "Anmelden" und "Spielen". Bedient wird nur der **Launcher**, im Spiel selbst wird nichts automatisiert.
Der PC muss angemeldet und entsperrt sein (dafür gibt es `unlock`). Auf dem PC des Nutzers bestätigt (Start über den HA-Button).

| Datei | Zweck |
|---|---|
| `addon.json` | Manifest: Aktionen `start` und `diag` (beide `run_as: user`; `diag` ist `hidden` und fehlt als Button in Home Assistant), Titel/Symbole für `/info`, Anzeige `running`, Status `running` (`Gw2-64.exe` läuft), Einstellungen |
| `run_addon.py` | Einstieg von `gw2.exe` (`start`, `diag`, `check`); Einstellungen kommen als `SET_<NAME>`, Log nach `SET_LOG_FILE` |
| `poltergeist_gw2/` | Erkennungs- und Klicklogik (Python-Paket, vom Add-on weiter genutzt) |
| `build-addon.ps1` | baut mit PyInstaller `gw2.exe` samt Bildern aus `images\` und packt `gw2.zip` (Python mit PyInstaller nötig) |
| `images/` | Vorlagen der Buttons "Anmelden" und "Spielen" |

Einstellungen (`plugins.gw2` in der `config.json`): `enabled`, `gw2_exe` (Standard: Pfad des Nutzers `C:\Program Files\Guild Wars 2\Gw2-64.exe`, anpassen),
`images_dir`, `threshold` (0,80), `login_timeout` (120 s), `play_timeout` (180 s). HA-YAML für `/gw2/start`: `../core/README.md`.

Anmelden: "Anmelden" wird höchstens zweimal geklickt, je 20 s Wartezeit auf "Spielen" (ohne das Fenster nach vorn zu holen). Bleibt der Button, endet der
Lauf mit `login-failed` (im Launcher einmal von Hand anmelden und das Passwort speichern); wurde die Maus bewegt oder eine Taste gedrückt (nicht vom Add-on selbst,
auch nicht beim Entsperren davor), mit `user-active`, ohne weiter Fokus zu nehmen; schließt jemand das Spiel (zweimal hintereinander nicht gefunden), mit `closed`.
Als Fenster zählt nur der Launcher/das Spiel (Prozess `Gw2-64.exe`, ersatzweise Titel genau "Guild Wars 2"), es kommt höchstens zweimal in Phase 1 nach vorn
und gar nicht, wenn es schon vorn steht. Scheitert ein Klick, endet der Lauf mit `click-failed` (bei "Anmelden" in Phase 1 nach Ablauf von `login_timeout` mit `timeout-login`). Danach wartet es bis `play_timeout` auf "Spielen" (z. B. bei Updates).

Bauen: `.\build-addon.ps1`, Ergebnis ist eine Zip zum Hinzufügen über das Tray (rund 72 MB wegen Python und OpenCV). Den Ablauf ohne Klicks prüft
die Aktion `diag` (loggt Rechte, Desktop, Cursor).

---

## Älteres eigenständiges Tray-Programm (Legacy)

Alles unten beschreibt das frühere eigenständige Programm `gw2_autostart.py` (Port 8765, eigenes Tray, eigener Token). Es ist durch das
Add-on abgelöst und bleibt nur, bis es der Nutzer entfernt. Für neue Einrichtungen nicht verwenden.


Tray-Programm für Windows (Legacy), das Guild Wars 2 per Home Assistant (oder jedem HTTP-Aufruf) startet:
`Gw2-64.exe` starten → "Anmelden" klicken → "Spielen" klicken. Die Buttons werden per Bilderkennung
(OpenCV Template Matching) gefunden, es wird nur der **Launcher** bedient, im Spiel selbst nichts automatisiert.

- kein Konsolenfenster, Tray-Icon mit *Jetzt starten (Test)*, *Mit Windows starten*, *config.json öffnen*, *Log öffnen*, *Beenden*
- wartet auf die Buttons statt fester Pausen (mit Timeout), holt das Launcher-Fenster nach vorne
- startet nichts, wenn `Gw2-64.exe` schon läuft; parallele Trigger werden ignoriert
- Auth per Token (`X-Token`-Header oder `?token=`), Server nur im LAN (Firewall-Regel)

Voraussetzungen: Windows, Launcher mit gespeichertem Passwort ("Passwort speichern"), Python 3.10+ zum Bauen.
**Der PC muss eingeloggt und entsperrt sein**, sonst kommen die Klicks nicht an.

## Bauen

```powershell
.\build.ps1
```

Ergebnis: `dist\GW2Autostart\` (ca. 175 MB, wegen OpenCV). Den Ordner an einen festen Platz kopieren,
**nicht** in einen Sync-Ordner. `extract_icon.ps1` holt das Icon aus der lokalen Gw2-Installation
(nicht im Repo).

## Einrichten

1. `GW2Autostart.exe` starten. Beim ersten Start entsteht `config.json` mit einem zufälligen Token
   (Vorlage: `config.example.json`). Pfad zur `Gw2-64.exe`, Port und Schwelle stehen dort ebenfalls.
2. Firewall-Regel (Admin-PowerShell), nur fürs LAN:
   ```powershell
   New-NetFirewallRule -DisplayName "GW2 Autostart" -Direction Inbound -Protocol TCP -LocalPort 8765 -RemoteAddress 192.168.1.0/24 -Action Allow
   ```
3. Rechtsklick aufs Tray-Icon → *Mit Windows starten*.
4. Status prüfen:
   ```powershell
   curl.exe "http://localhost:8765/status?token=DEIN-TOKEN"
   ```
   Erwartet: `{"running": false, "busy": false}`

## Home Assistant

`secrets.yaml`:
```yaml
gw2_token: "DEIN-TOKEN"
```

`configuration.yaml` (`!secret` **ohne** Anführungszeichen, sonst wird der Text wörtlich gesendet → 403):
```yaml
rest_command:
  start_gw2:
    url: "http://<PC-IP>:8765/start-gw2"
    method: post
    headers:
      X-Token: !secret gw2_token
```

Dann einen Button mit der Aktion `rest_command.start_gw2` ins Dashboard. Dem PC per DHCP-Reservierung eine feste IP geben.

HTTP-Antworten: `202 started`, `200 busy` (läuft schon ein Durchlauf), `403` (Token falsch).
`GET /status` liefert `running` (Gw2 läuft) und `busy`.

## Wartung

- **Neues Launcher-Design** (nach einer Expansion): neue Screenshots der Buttons in `images\`
  (`anmelden-gw2.jpg`, `spielen-gw2.jpg`) ersetzen, kein Neustart nötig. Bei Fehl- oder Nichterkennung
  `threshold` in `config.json` anpassen (Testwerte: Treffer ≈ 1.00, ohne Launcher < 0.7).
- **Test ohne HA:** *Jetzt starten (Test)* im Tray-Menü. Log: `gw2_autostart.log` neben der exe.
- Kommandozeile (aus dem Quellcode): `py gw2_autostart.py test` zeigt die aktuellen Match-Scores,
  `py gw2_autostart.py run` macht einen kompletten Durchlauf.

## Hinweis zu Sicherheit

Der Token liegt im Klartext in `config.json` (nicht im Repo, steht in `.gitignore`). Wer ihn kennt und im
LAN ist, kann nur Gw2 starten lassen. Bei Bedarf Token in `config.json` ändern und Programm neu starten.
