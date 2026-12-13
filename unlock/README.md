# unlock – Windows-Sperrbildschirm per HA entsperren (Plugin für Poltergeist)

Tippt die Windows-Hello-**PIN** auf den Sperrbildschirm, wenn Home Assistant es anfordert. Läuft im Host-Prozess von
`core` (SYSTEM, schon vor dem Login). Künftiges Repo `poltergeist-unlock`.

**Status:** Als Plugin in den Kern eingebunden, Logik mit Mocks getestet, im Host auf dem Entwicklungs-PC geladen
(ungesperrt: antwortet `not_locked`, tippt nichts). **Auf dem Sperrbildschirm als SYSTEM noch nicht gelaufen** (der PoC
davon hat `1234` getippt, siehe [`POC-RESULTS.md`](POC-RESULTS.md)). Einrichtung und Test: `../core/README.md`.

## Dateien

| Datei | Zweck |
|---|---|
| `poltergeist_unlock/__init__.py` | Plugin: Aktion `unlock` (Challenge-Auth, Rate-Limit 60 s), Status `locked`, Kindprozess `type_pin` |
| `poltergeist_unlock/winapi.py` | Windows-Schicht: Sperr-Erkennung, Hilfsprozess auf `winsta0\winlogon`, PIN aus DPAPI, Tasten per `SendInput` |
| `native/unlock.cpp` | Natives Add-on für Poltergeist (ersetzt `poltergeist_unlock/`): prüft die Sperre, tippt die PIN |
| `native/pin_dialog.cpp` | Fenster zum Hinterlegen der PIN (`unlock.exe setup`), im Tray unter "Entsperren: PIN hinterlegen…" |
| `set-pin.ps1` | Älterer Weg ohne Tray, Admin-PowerShell: PIN verschlüsselt hinterlegen und das Plugin einschalten |
| `tests/` | Unit-Tests (`py -m unittest discover -s tests` im Ordner `unlock/`), Windows-Aufrufe gemockt |
| `unlock_poc.py`, `POC-RESULTS.md` | Der ursprüngliche Proof of Concept und seine Ergebnisse |
| `TASKS.md` | Nächste Schritte |

## Ablauf von `/unlock`

Der Kern prüft Token, `enabled`, Rate-Limit (höchstens ein Aufruf pro 60 s, jeder zählt) und die Challenge-Antwort
(`sha256(secret + nonce)`, Nonce einmalig, 30 s). Dann:

1. Ist der PC nicht gesperrt (`LogonUI.exe` läuft nicht) → `200 not_locked`, es wird **nichts** getippt.
2. Sonst startet das Plugin einen Hilfsprozess als SYSTEM auf dem Desktop `winsta0\winlogon` (`poltergeist.exe --child unlock:type_pin`).
3. Der Helfer liest die PIN selbst aus `pin_file` (DPAPI, Machine-Scope, nur Ziffern), sendet die Leertaste, wartet bis der
   Eingabe-Desktop `Winlogon` ist (sonst: **nichts** tippen) und tippt die Ziffern. Kein zweiter Versuch, Enter nur mit `press_enter`.

## PoC (nur zum Nachvollziehen)

`unlock_poc.py` tippt Leertaste + Test-PIN `1234` (Enter nur mit `--enter`) und muss als SYSTEM laufen. Befehle (Admin-PowerShell,
Pfade anpassen; der Block erzeugt eine einmalige Aufgabe, danach innerhalb von 45 s mit Win+L sperren):

```powershell
$py = "%USERPROFILE%\AppData\Local\Python\pythoncore-3.14-64\python.exe"
$script = ".\unlock\unlock_poc.py"
$act = New-ScheduledTaskAction -Execute $py -Argument "`"$script`" --wait 45"
Register-ScheduledTask -TaskName "UnlockPoC" -Action $act -User "SYSTEM" -RunLevel Highest -Force | Out-Null
Remove-Item C:\ProgramData\unlock_poc.log -ErrorAction SilentlyContinue
Start-ScheduledTask -TaskName "UnlockPoC"

```

Danach (nach dem Entsperren): `Get-Content C:\ProgramData\unlock_poc.log -Encoding UTF8` und
`Unregister-ScheduledTask -TaskName "UnlockPoC" -Confirm:$false`.

## Sicherheit

- Der PoC tippt nur `1234`. Eine **falsche PIN zählt für Windows Hello**: nicht in Schleifen testen.
- Die PIN liegt nur DPAPI-verschlüsselt in `C:\ProgramData\poltergeist\unlock.pin` (ACL: SYSTEM + Administratoren), nie im Repo, nie im Log, nie im Netz.
- Kill-Switch: `plugins.unlock.enabled = false` in `C:\ProgramData\poltergeist\config.json`, Poltergeist neu starten (oder Aufgabe "Poltergeist" deaktivieren).
- Der SYSTEM-Prozess läuft aus `C:\Program Files\Poltergeist` (nur Administratoren beschreibbar), nicht aus dem Sync-Ordner.
