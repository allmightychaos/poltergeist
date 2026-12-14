# unlock – Windows-Sperrbildschirm per HA entsperren (Add-on für Poltergeist)

Tippt die Windows-Hello-**PIN** auf den Sperrbildschirm, wenn Home Assistant es anfordert. Natives C++-Add-on (`unlock.exe`), läuft nur beim
Aufruf als SYSTEM, auch vor dem Login. Künftiges Repo `poltergeist-unlock`. Standardmäßig **aus**; Einschalten geschieht beim Hinterlegen der PIN.

**Status:** Auf dem PC des Nutzers bestätigt (2026-12-13): PIN über das Tray mit Adminrechten hinterlegen und danach mit dem neuen `unlock.exe`
entsperren. Nicht geprüft: Entsperren aus Kaltstart, aus Standby und bei ausgeschaltetem Monitor, andere Anmeldeoptionen als PIN.

## Dateien

| Datei | Zweck |
|---|---|
| `addon.json` | Manifest: Aktion `unlock` (Challenge, Rate-Limit 60 s), Status `locked`, Einrichten-Schritt, Einstellungen |
| `native/unlock.cpp` | `unlock.exe unlock` / `type`: Sperre prüfen, Helfer starten, PIN tippen |
| `native/pin_dialog.cpp` | `unlock.exe setup`: Fenster zum Hinterlegen der PIN |
| `build-addon.ps1` | baut `unlock.exe` und packt `unlock.zip` (Visual Studio 2022 mit C++) |
| `unlock_poc.py`, `POC-RESULTS.md` | der ursprüngliche Proof of Concept und seine Ergebnisse |
| `poltergeist_unlock/`, `set-pin.ps1`, `tests/` | **abgelöst:** ältere Python-Fassung (Plugin im Python-Host) und PIN-Setup per PowerShell. Nicht mehr verwenden. |
| `TASKS.md` | offene Schritte |

## Einstellungen (`config.json`, Abschnitt `plugins.unlock`)

| Einstellung | Standard | Bedeutung |
|---|---|---|
| `enabled` | `false` | Add-on an/aus. Das Einrichten über das Tray setzt es auf `true`. |
| `pin_file` | `C:\ProgramData\Poltergeist\unlock.pin` | DPAPI-verschlüsselte PIN (Machine-Scope) |
| `press_enter` | `false` | nach den Ziffern Enter drücken |

## PIN hinterlegen

Tray-Symbol → "Entsperren: PIN hinterlegen…" (danach "Entsperren: PIN ändern…"), Windows-Abfrage bestätigen, die PIN zweimal eingeben (4 bis 12 Ziffern).
Die PIN wird nur mit DPAPI (Machine-Scope) verschlüsselt gespeichert. Die Datei entsteht zuerst als Nebendatei mit den Rechten SYSTEM und Administratoren
und ersetzt dann die alte, sodass bei einem Fehler die alte PIN bleibt. Erfolg schaltet das Add-on ein.

## Ablauf von `POST /unlock`

Der Host prüft Token, `enabled`, Rate-Limit (höchstens ein Aufruf pro 60 s, jeder zählt) und die Challenge-Antwort
(`sha256(secret + nonce)`, Nonce einmalig, 30 s). Dann startet er `unlock.exe unlock`:

1. Ist der PC nicht gesperrt (`LogonUI.exe` läuft nicht) → `200 not_locked`, es wird **nichts** getippt.
2. Sonst antwortet es `202 started` und startet als SYSTEM einen Helfer (`unlock.exe type`) in der Konsolen-Sitzung auf dem Desktop `winsta0\winlogon`.
3. Der Helfer liest die PIN selbst aus `pin_file` (nur Ziffern, höchstens 12), sendet die Leertaste, wartet bis zu 5 s, bis der Eingabe-Desktop
   `Winlogon` ist (sonst: **nichts** tippen), und tippt die Ziffern. Vor jeder Taste prüft er Winlogon **und** `LogonUI.exe` (die Windows-Abfrage der
   Benutzerkontensteuerung nutzt denselben Desktop, aber nicht `LogonUI.exe`); sonst Abbruch. **Genau ein Versuch**, keine Wiederholung. Enter nur mit `press_enter`.
4. Das Ergebnis des Helfers (Klartext, nie die PIN) steht im Log des Hosts.

## Sicherheit

- Eine **falsche PIN zählt für Windows Hello**: nicht in Schleifen testen.
- Die PIN steht nie im Repo, im Log, in der Kommandozeile oder im Netz. Die Datei lesen nur SYSTEM und Administratoren.
- Kill-Switch: `plugins.unlock.enabled = false` in `C:\ProgramData\Poltergeist\config.json` (wirkt sofort) oder die Aufgabe "Poltergeist" deaktivieren.
- Der SYSTEM-Prozess läuft aus `C:\Program Files\Poltergeist` (nur Administratoren beschreibbar), nicht aus dem Sync-Ordner.

## Proof of Concept

`unlock_poc.py` (tippt Leertaste und die Test-PIN `1234`) und die Messergebnisse stehen in [`POC-RESULTS.md`](POC-RESULTS.md). Das Skript ist nur
zum Nachvollziehen gedacht und muss als SYSTEM laufen.
