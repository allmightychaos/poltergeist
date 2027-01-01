<div align="center">

<img src="core/native/icon/poltergeist.svg" width="120" alt="Poltergeist-Geistersymbol">

# Poltergeist

**Ein kleines natives Windows-Programm, mit dem Home Assistant deinen PC bedient: entsperren, sperren, Energiesparmodus, herunterfahren, Energieplan wechseln, Spiel starten.**

[English](README.md) · Deutsch

[![Release](https://img.shields.io/github/v/release/allmightychaos/poltergeist)](https://github.com/allmightychaos/poltergeist/releases)
[![Lizenz: GPL-3.0](https://img.shields.io/github/license/allmightychaos/poltergeist)](LICENSE)
[![Windows](https://img.shields.io/badge/Windows-0078D4?logo=windows&logoColor=white)](#schnellstart)
[![Home-Assistant-Integration](https://img.shields.io/badge/Home%20Assistant-Integration-18bcf2.svg)](https://github.com/allmightychaos/poltergeist-ha)

</div>

> [!NOTE]
> Das Programm (Tray-Menü, Setup, Einstellungen) gibt es auf **Deutsch und Englisch**, je nach Windows-Anzeigesprache des angemeldeten Benutzers (Deutsch → Deutsch, sonst Englisch). Getestet auf Windows 11.

## Merkmale

- **Sparsam:** im Leerlauf rund 10 bis 13 MB RAM für den Host und keine messbare CPU-Last (auf einem PC gemessen). Eine exe von rund 0,4 MB, geschrieben in C++.
- **Keine Cloud:** Home Assistant spricht direkt über dein lokales Netz mit dem PC.
- **Add-ons:** Der Kern kann selbst nichts. Jede Funktion ist ein Add-on (Zip), das du über das Tray installierst, ohne Neustart.
- **Entsperren am Sperrbildschirm** mit deiner Windows-Hello-PIN, die verschlüsselt gespeichert wird und den PC nie verlässt.

Den PC einschalten muss weiterhin Home Assistant (Wake-on-LAN oder Steckdose).

## Schnellstart

1. `Poltergeist-Setup.exe` und die gewünschten Add-on-Zips aus den [Releases](https://github.com/allmightychaos/poltergeist/releases) laden. Das Setup öffnen.
2. Die **lokale IP-Adresse von Home Assistant** eingeben, "Installieren" klicken und die Windows-Abfrage bestätigen. Danach darf nur diese Adresse den PC erreichen.
3. Tray-Symbol (Geist neben der Uhr) → **"Add-on hinzufügen…"** und die Zips wählen.
4. Nur für `unlock`: Tray-Symbol → **"Entsperren: PIN hinterlegen…"**. Die echte PIN tippst du selbst an deinem PC ein.
5. Tray-Symbol → **"Verbindungscode kopieren"** und in der [Home-Assistant-Integration](https://github.com/allmightychaos/poltergeist-ha) einfügen.

Einstellungen (HA-Adresse, Add-ons ein/aus): Tray-Symbol → "Einstellungen…". Poltergeist prüft einmal am Tag, ob es eine neue Version gibt, und meldet sie im Tray und in Home Assistant; installiert wird nur auf Klick auf "Update installieren" (Releases sind signiert, eine unsignierte oder ältere Datei wird nie installiert). Du kannst auch das neue Setup öffnen, die HA-Adresse bleibt erhalten.

## Add-ons

| Add-on | Was es tut |
|---|---|
| [`unlock`](unlock/) | Tippt die Windows-Hello-PIN auf den Sperrbildschirm. Standardmäßig aus; das Hinterlegen der PIN schaltet es ein. |
| [`power`](power/) | Sperren, Energiesparmodus (S3), Herunterfahren, Abmelden. |
| [`powerplan`](powerplan/) | Windows-Energieplan umschalten (`high`, `balanced`, `saver`) und den aktiven Plan melden. |
| [`gw2`](gw2/) | Startet den Guild-Wars-2-Launcher und klickt per Bilderkennung "Anmelden" und "Spielen" (Launcher Deutsch oder Englisch). Bedient nur den Launcher, im Spiel selbst wird nichts automatisiert. |

Keine Verbindung zu Guild Wars 2 oder ArenaNet.

![Poltergeist-Gerät in Home Assistant mit Buttons, Energieplan-Auswahl und Anzeigen](https://raw.githubusercontent.com/allmightychaos/poltergeist-ha/main/docs/images/device.png)

> Der Screenshot zeigt die englische Oberfläche der Integration.

## Einzelheiten

<details>
<summary>Virenscanner und SmartScreen</summary>

Die exe ist **nicht signiert** und ein neues, unbekanntes Programm. Windows SmartScreen kann warnen, und ein Virenscanner kann sie fälschlich melden (ein Scanner meldete einen frühen Build einmal generisch). Bei kleinen unsignierten Programmen kommt das vor, ich kann aber nicht versprechen, dass es dir nicht passiert.

Wenn du dich entscheidest, ihr zu vertrauen, nimm eine Ausnahme **nur für die zwei Dateien** `Poltergeist.exe` und `Poltergeist-Setup.exe` und nur, wenn du der Quelle vertraust. Der Quellcode liegt in diesem Repository, du kannst ihn lesen und das Programm selbst bauen (siehe "Selbst bauen" unten).

</details>

<details>
<summary>Sicherheit</summary>

> **Warnung:** Add-ons, die als SYSTEM laufen (`unlock` und andere), haben volle Rechte auf dem PC. Installiere Add-ons nur aus einer Quelle, der du vertraust. Gib den Port nie ins Internet frei.

- Jeder Aufruf braucht ein **Token** (Header `X-Token`). Das Entsperren verlangt zusätzlich eine **einmalige Challenge** (30 s gültig), ein mitgelesener Entsperr-Aufruf lässt sich also nicht wiederholen. Höchstens ein Entsperren pro 60 s.
- Die Firewall-Regel erlaubt auf Port 8766 **nur die eine IP-Adresse** von Home Assistant.
- Die Verbindung ist unverschlüsseltes **HTTP im Heimnetz**. Wer dort mitlesen kann, sieht das Token (aber nie die PIN oder das Geheimnis fürs Entsperren).
- Die PIN wird mit Windows DPAPI verschlüsselt, ist nur für SYSTEM und Administratoren lesbar und **geht nie übers Netz**. Pro Auslösung gibt es einen PIN-Versuch, keine Wiederholung (eine falsche PIN zählt für Windows Hello).
- Der Host läuft als SYSTEM aus `C:\Program Files\Poltergeist`, das nur Administratoren ändern können.
- Notschalter: `addons.unlock.enabled` in `C:\ProgramData\Poltergeist\config.json` auf `false` setzen (in einer Config von vor 1.0 heißt der Abschnitt bis zum nächsten Speichern `plugins`) oder im Tray "Poltergeist beenden" wählen.

</details>

<details>
<summary>Eigenes Add-on schreiben</summary>

Ein Add-on ist ein Ordner mit `addon.json` und einer exe (beliebige Sprache), verteilt als Zip. Die exe wird mit dem Namen der Aktion aufgerufen, antwortet in der ersten stdout-Zeile mit `<HTTP-Code> <JSON>` und bekommt ihre Einstellungen als Umgebungsvariablen. Das ganze Format steht in [core/ADDONS.md](core/ADDONS.md) (Englisch).

</details>

<details>
<summary>Selbst bauen</summary>

Braucht Windows mit Visual Studio 2022 (C++). Kern: `core\build-native.ps1`. Add-ons: `build-addon.ps1` im jeweiligen Ordner (Ergebnis je eine Zip). Die Ausgabe landet in `%USERPROFILE%\poltergeist-build`. Mehr in [core/README.md](core/README.md).

</details>

<details>
<summary>Deinstallieren</summary>

Windows-Einstellungen → Apps → Poltergeist → Deinstallieren. Es fragt, ob auch die Einstellungen (Token, Geheimnis, hinterlegte PIN, Logs) gelöscht werden sollen, das lässt sich nicht rückgängig machen. Aufgabe, Firewall-Regel und Startmenü-Eintrag werden entfernt.

</details>

## Probleme?

[Issue öffnen](https://github.com/allmightychaos/poltergeist/issues).

> [!WARNING]
> Poste nie deinen Verbindungscode, dein Token oder deine PIN in einem Issue und lass sie auf Screenshots und in Logs weg.

## Lizenz

Copyright (C) 2026 allmightychaos. Lizenziert unter der [GPL-3.0](LICENSE), ohne jede Gewährleistung.

Poltergeist wird seit Oktober 2026 privat entwickelt; dieses Repository ist eine bereinigte, neu angelegte Fassung, deshalb ist die öffentliche Historie kurz.
