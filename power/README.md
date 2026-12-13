# power – Herunterfahren, Energiesparmodus, Abmelden (Plugin für Poltergeist)

**Status:** Nativ in C++ (`native/`). Energiesparmodus mit der Python-Fassung vom Nutzer bestätigt (2026-12-13); mit der nativen Fassung
ist noch keine der drei Aktionen auf dem PC getestet.

| Endpunkt (Header `X-Token`) | Wirkung |
|---|---|
| `POST /power/shutdown` | fährt herunter; `500` mit Windows-Code, wenn Windows ablehnt |
| `POST /power/sleep` | Energiesparmodus (S3), ca. 2 s nach der Antwort; danach per WoL weckbar |
| `POST /power/logoff` | meldet den angemeldeten Benutzer ab (antwortet sofort, Ergebnis steht in `logs\child.log`) |

| Einstellung | Standard | Bedeutung |
|---|---|---|
| `enabled` | `true` | Plugin an/aus |
| `force` | `false` | `true`: Programme ohne Rückfrage beenden, **Ungespeichertes geht verloren**. `false`: ein Programm kann Herunterfahren und Abmelden aufhalten |
| `sleep_delay` | `2` | Sekunden zwischen Antwort und Einschlafen |

PCs mit Modern Standby (S0) statt S3 werden nicht unterstützt.

## Home Assistant

```yaml
rest_command:
  poltergeist_shutdown:
    url: "http://192.168.1.20:8766/power/shutdown"
    method: post
    headers:
      X-Token: !secret poltergeist_token
  poltergeist_sleep:
    url: "http://192.168.1.20:8766/power/sleep"
    method: post
    headers:
      X-Token: !secret poltergeist_token
  poltergeist_logoff:
    url: "http://192.168.1.20:8766/power/logoff"
    method: post
    headers:
      X-Token: !secret poltergeist_token
```

Bauen: `build-addon.ps1`, Ergebnis ist eine Zip-Datei zum Hinzufügen über das Tray.
