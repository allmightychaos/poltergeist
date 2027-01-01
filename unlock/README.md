# unlock – Windows-Sperrbildschirm per HA entsperren (Add-on für Poltergeist)

Tippt die Windows-Hello-**PIN** auf den Sperrbildschirm, wenn Home Assistant es anfordert. Natives C++-Add-on (`unlock.exe`), läuft nur beim
Aufruf als SYSTEM, auch vor dem Login. Standardmäßig **aus**; Einschalten geschieht beim Hinterlegen der PIN.

**Status:** Getestet unter Windows 11 Home (10.0.26200) mit Microsoft-Konto und Windows-Hello-PIN als Standardanmeldung: PIN über das Tray hinterlegen und danach
entsperren. Die Tasten kommen nur an, wenn der Eingabe-Desktop `Winlogon` ist; es gibt genau einen Versuch, weil eine falsche PIN für die Windows-Hello-Sperre zählt.
Nicht geprüft: Entsperren aus Kaltstart, aus Standby und bei ausgeschaltetem Monitor, andere Anmeldeoptionen als PIN.

## Dateien

| Datei | Zweck |
|---|---|
| `addon.json` | Manifest: Aktion `unlock` (Challenge, Rate-Limit 60 s), Status `locked`, Einrichten-Schritt, Einstellungen |
| `native/unlock.cpp` | `unlock.exe unlock` / `type`: Sperre prüfen, Helfer starten, PIN tippen |
| `native/pin_dialog.cpp` | `unlock.exe setup`: Fenster zum Hinterlegen der PIN |
| `native/unlock.rc`, `poltergeist.ico` | Symbol der exe und des Fensters (eigene Kopie) |
| `build-addon.ps1` | baut `unlock.exe` und packt `unlock.zip` (Visual Studio 2022 mit C++) |
| `tests/` | Tests für das PIN-Fenster |

## Einstellungen (`config.json`, Abschnitt `addons.unlock`)

| Einstellung | Standard | Bedeutung |
|---|---|---|
| `enabled` | `false` | Add-on an/aus. Das Einrichten über das Tray setzt es auf `true`. |
| `pin_file` | `C:\ProgramData\Poltergeist\unlock.pin` | DPAPI-verschlüsselte PIN (Machine-Scope) |
| `press_enter` | `false` | nach den Ziffern Enter drücken |

## PIN hinterlegen

Tray-Symbol → "Entsperren: PIN hinterlegen…" Windows-Abfrage bestätigen (danach "Entsperren: PIN ändern…": erst ein kleines Fenster
"PIN ist hinterlegt", die Windows-Abfrage kommt beim Knopf "PIN ändern…"), die PIN zweimal eingeben (4 bis 12 Ziffern).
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
- Kill-Switch: `addons.unlock.enabled = false` in `C:\ProgramData\Poltergeist\config.json` (wirkt sofort; in einer Config von vor 1.0 heißt der Abschnitt bis zum nächsten Speichern `plugins`) oder die Aufgabe "Poltergeist" deaktivieren.
- Der SYSTEM-Prozess läuft aus `C:\Program Files\Poltergeist` (nur Administratoren beschreibbar), nicht aus dem Sync-Ordner.
