<p align="center"><img src="core/native/icon/poltergeist.svg" alt="Poltergeist" width="96" height="96"></p>

# Poltergeist

Kleines Windows-Programm, über das Home Assistant (HA) einen PC bedient: entsperren, Spiel starten, Energieplan wechseln, herunterfahren.
Einschalten muss den PC weiterhin HA selbst (Wake-on-LAN oder Strom).
Der Kern kann selbst nichts, alle Funktionen kommen als Add-ons. Poltergeist ist nativ in C++ geschrieben (eine exe, im Leerlauf rund 7 MB RAM
für Host und Tray zusammen, 0 % CPU). Das Projekt hieß vorher Poltergeist.

Beispiel für einen Ablauf, ausgelöst durch einen HA-Button:

```
HA-Button → PC startet (WoL oder Strom) → Windows entsperren (PIN) → Guild Wars 2 starten
```

Der PC bleibt sonst gesperrt: Es gibt kein Autologon, entsperrt wird nur auf HA-Befehl.

## Add-ons

| Add-on | Was es tut |
|---|---|
| `unlock` | Tippt die Windows-Hello-PIN auf den Sperrbildschirm. Standardmäßig aus; die PIN wird über das Tray hinterlegt und liegt nur verschlüsselt auf dem PC. |
| `power` | Herunterfahren, Energiesparmodus (S3), Abmelden. |
| `powerplan` | Windows-Energieplan umschalten (`high`, `balanced`, `saver`) und den aktiven Plan melden. |
| `gw2` | Startet den Guild-Wars-2-Launcher und klickt per Bilderkennung "Anmelden" und "Spielen". Nur für den Nutzer des Projekts gedacht (Spielpfad und Bilder sind seine). |

## Herunterladen und installieren

Die Dateien stehen unter **Releases** des Repos: `Poltergeist-Setup.exe` und je Add-on eine Zip (`unlock`, `power`, `powerplan`, `gw2`).

1. `Poltergeist-Setup.exe` öffnen, die lokale IP-Adresse von Home Assistant eingeben, "Installieren" und die Windows-Abfrage bestätigen.
   Nur diese Adresse darf danach auf den Port 8766.
2. Tray-Symbol → "Add-on hinzufügen…", die gewünschten Zip-Dateien wählen. Kein Neustart nötig.
3. Tray-Symbol → "Verbindungscode kopieren" und in der HA-Integration einfügen (für YAML: Untermenü "Für YAML" → Token und Geheimnis).
4. Nur für `unlock`: Tray-Symbol → "Entsperren: PIN hinterlegen…". Das schaltet das Entsperren auch ein.

Einstellungen (HA-Adresse, Add-ons ein/aus, Werte je Add-on): Tray-Symbol → "Einstellungen…".
Aktualisieren: neues Setup öffnen, die HA-Adresse bleibt erhalten. Deinstallieren: Windows-Einstellungen → Apps.

Die exe ist **nicht signiert**. Windows SmartScreen kann warnen, und Virenschutz kann sie fälschlich melden (ein Scanner meldete einen
frühen Build generisch). Der Quellcode liegt im Repo, bauen geht selbst (siehe unten).

## Home Assistant

HA ruft den PC per HTTP im LAN auf (`rest_command`), Header `X-Token`. Das Entsperren verlangt zusätzlich eine Challenge-Antwort, damit
ein mitgelesener Aufruf wertlos ist. YAML für `secrets.yaml`, `configuration.yaml` und das Skript "Entsperren und Spiel starten", API und
Add-on-Format stehen in [`core/README.md`](core/README.md). Die Schlüssel in HA heißen weiterhin `poltergeist_*`.

## Ordner

Jeder Ordner ist eigenständig und soll später ein eigenes Repo werden ([`docs/SPLIT-INTO-REPOS.md`](docs/SPLIT-INTO-REPOS.md)).

| Ordner | Inhalt |
|---|---|
| [`core/`](core/) | Hauptprogramm `Poltergeist.exe` in C++: Host (HTTP-API, Auth, Add-ons), Tray, Setup, Icon. Enthält noch die abgelöste Python-Fassung. |
| [`unlock/`](unlock/) | Add-on `unlock` (C++): Sperrbildschirm entsperren, PIN-Fenster. Dazu der Python-PoC und die ältere Python-Fassung. |
| [`power/`](power/) | Add-on `power` (C++): Herunterfahren, Energiesparmodus, Abmelden. |
| [`powerplan/`](powerplan/) | Add-on `powerplan` (C++): Energieplan umschalten. |
| [`gw2/`](gw2/) | Add-on `gw2` (Python mit OpenCV, als eigene exe gepackt) und das ältere eigenständige Tray-Programm. |
| [`docs/`](docs/) | Übergabe, Architektur, Aufteilung in Repos, Entwicklungs-PC. |

## Bauen und testen

Windows mit Visual Studio 2022 (C++). Kern: `core\build-native.ps1`, Add-ons: `build-addon.ps1` im jeweiligen Ordner (Ergebnis je eine Zip).
`gw2` braucht zusätzlich Python mit PyInstaller. Die Build-Ausgabe liegt bewusst außerhalb des Repos (`%USERPROFILE%\poltergeist-build`).
Tests: `py tests/unsichtbar.py -m unittest tests.test_native` in `core\` (startet die gebaute exe auf localhost, auf einem unsichtbaren Desktop). Einzelheiten: [`core/README.md`](core/README.md).
Die Releases entstehen bisher aus lokalen Builds, nicht aus einer CI.

## Stand (2026-12-14, Version 0.3.0)

Auf dem Windows-PC des Nutzers bestätigt (native Fassung):
- Installation und Aktualisieren über das Setup, Add-ons über das Tray, Umzug von Poltergeist zu Poltergeist
- Entsperren mit echter PIN auf dem Sperrbildschirm, PIN hinterlegen über das Tray mit Adminrechten
- Start von Guild Wars 2 über den HA-Button
- Verbrauch: Host und Tray zusammen 7,0 bis 7,5 MB RAM, im Leerlauf 0 ms CPU

Noch nicht auf einem echten PC geprüft:
- `power` (Herunterfahren, Energiesparmodus, Abmelden) und `powerplan` mit der nativen Fassung
- Neustart, Start aus Standby (WoL) und aus dem Herunterfahren (Strom), jeweils bis zum Spielstart
- Deinstallation
- der Menüpunkt "PIN ändern…" in der installierten Fassung
- neu in 0.3.0 (nur in Tests auf einem unsichtbaren Desktop geprüft): Einstellungsfenster, Setup merkt sich die HA-Adresse, auswählbarer Spielpfad für `gw2`
- Entsperren aus Kaltstart, Standby und bei ausgeschaltetem Monitor
- die HA-Skripte beim Antworten auf HTTP 403/429 (`rest_command` mit `response_variable`)

Bekannte Grenzen: Die Strecke HA → PC ist unverschlüsseltes HTTP im LAN. `unlock` und alle Add-ons mit `run_as: system` haben volle Rechte
auf dem PC, deshalb nur aus vertrauenswürdiger Quelle installieren. Offene Aufgaben: [`core/TASKS.md`](core/TASKS.md).
Lizenz und englische Doku fehlen noch.
