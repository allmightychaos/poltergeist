# Poltergeist (core)

Kleines Windows-Programm, über das Home Assistant (HA) einen PC bedient. Es kann selbst nichts, alle Funktionen kommen als Add-ons:
`unlock` (entsperren), `power` (herunterfahren, Standby, abmelden), `powerplan` (Energieplan), `gw2` (Spiel starten).

Nativ in C++ ohne Abhängigkeiten, eine exe (ca. 0,4 MB), im Leerlauf rund 10 bis 13 MB RAM für den Host (mit den Meldungen an HA) und 0 % CPU.

## Aufbau

```
HA ──HTTP/LAN──► Poltergeist.exe --host   (SYSTEM, Aufgabe "beim Systemstart", Port 8766, http.sys)
                   ├─ Token, Challenge-Response, Rate-Limit, Log
                   ├─ Add-on als SYSTEM            (unlock, power, powerplan)
                   └─ Add-on in der Benutzersitzung (gw2, Abmelden)
                 Poltergeist.exe                (Tray-Symbol, normaler Benutzer)
                 Poltergeist-Setup.exe          (dieselbe exe, außerhalb des Programmordners gestartet: Installation)
```

| Ort | Inhalt |
|---|---|
| `C:\Program Files\Poltergeist` | Programm und `addons\` (nur Administratoren dürfen schreiben, denn der Host läuft als SYSTEM) |
| `C:\ProgramData\Poltergeist` | `config.json` (Token, Geheimnis, Einstellungen), `poltergeist.log`, PIN-Datei (nur SYSTEM + Administratoren) |
| `C:\ProgramData\Poltergeist\logs\child.log` | Log der Add-ons in der Benutzersitzung |

## Installieren

1. `Poltergeist-Setup.exe` öffnen, lokale IP-Adresse von HA eingeben, "Installieren". Nur diese Adresse darf danach auf den Port.
2. Tray-Symbol → "Add-on hinzufügen…" und die Zip-Dateien wählen, oder sie in den Add-on-Ordner kopieren. Kein Neustart nötig.
3. Tray-Symbol → "Verbindungscode kopieren" (für die [HA-Integration](https://github.com/allmightychaos/poltergeist-ha)). Für YAML: Untermenü "Für YAML" → "Token kopieren" und "Geheimnis kopieren".
4. Nur für `unlock`: Tray-Symbol → "Entsperren: PIN hinterlegen…". Das schaltet das Entsperren auch ein.

**Beenden und Starten:** Tray-Symbol → "Poltergeist beenden" (Rückfrage, Windows-Abfrage) hält Aufgabe, Host, Add-ons und Tray an (das Tray beendet sich nur, wenn das
Beenden gelang, und entfernt sein Symbol selbst); Home Assistant erreicht den PC dann nicht, bis er neu gestartet wird oder Poltergeist im Startmenü
geöffnet wird (Schnellstart: das Herunterfahren ist kein Neustart). Läuft der Host nicht, heißt der Eintrag "Poltergeist starten"; er wartet, bis der Host läuft, und meldet sonst einen Fehler.
Die Aufgabe startet beim Systemstart und zusätzlich bei jeder Anmeldung (falls der Systemstart bei aktivem Schnellstart nicht auslöst; eine Instanz). Der Startmenü-Eintrag "Poltergeist" ruft
die exe mit `--open` auf: wie ein normaler Tray-Start, startet aber zusätzlich den Host, falls er nicht läuft (Windows-Abfrage; abgelehnt: nur das Tray läuft).
Der Autostart bei der Anmeldung nutzt kein Argument, dort erscheint nie eine Abfrage. Ein zweiter Start bei laufendem Tray zeigt dort "Poltergeist läuft schon…".
`poltergeist.log` wird ab 1 MB zu `poltergeist.log.alt`.

Aktualisieren: ab 0.7 meldet Poltergeist neue Versionen selbst (Abschnitt "Updates"), installiert wird auf Klick. Oder von Hand: neues Setup öffnen (ist dieselbe Version schon installiert und läuft, bietet es "Schließen" oder "Neu installieren"). Die exe wird erst als
`Poltergeist.exe.neu` kopiert und dann atomar ersetzt; schlägt das fehl, bleibt die alte heil. Es merkt sich die HA-Adresse aus der Config und fragt nur danach, wenn sie fehlt. Ist die Config beschädigt, bricht
das Setup vor jeder Änderung ab; ein späterer Fehler startet den bisherigen Host wieder. Fehlt `config.json` beim Aktualisieren, gilt die zuerst gelesene
Fassung (kein neuer Token). Fehlt sie bei laufendem Host, stellt der Host sie aus seiner letzten gültigen Fassung wieder her (gleicher Token und Geheimnis).
Ist das Programm weg, aber Daten oder Add-ons da und `config.json` fehlt, sagt das Setup, dass Token und Geheimnis neu erzeugt werden. Deinstallieren: Windows-Einstellungen → Apps.

**Einstellungen:** Tray-Symbol → "Einstellungen…" (ohne Windows-Abfrage; sie kommt erst bei "Speichern", wenn sich etwas geändert hat, und bei "Datei öffnen"). Das Fenster zeigt die HA-Adresse, die Suche nach Updates (Schalter, "Täglich"/"Wöchentlich", letzte Suche), je Add-on einen Schalter "ein/aus" und die Felder
aus `settings` im Manifest. Gespeichert wird nur, was geändert wurde, und nur mit gültigen Werten. Eine geänderte HA-Adresse stellt auch die Firewall-Regel um.
Token und Geheimnis zeigt das Fenster nie. "Datei öffnen" öffnet `config.json` im Editor.

Änderungen an `config.json` wirken sofort, nur `host` und `port` brauchen einen Neustart der Aufgabe "Poltergeist". Per Skript bearbeitet muss `config.json` UTF-8 sein (kein ANSI; ungültiges UTF-8 gilt als beschädigt und wird nie überschrieben). Wer `config.json` ändert
(Host, Setup, Einstellungsfenster, Aktualisieren), nimmt vorher die Sperrdatei `config.lock` im Datenordner, damit keine Änderung verloren geht.

## HTTP-API

Alle Aufrufe brauchen den Header `X-Token`. Die Strecke HA → PC ist unverschlüsseltes HTTP im LAN.

| Endpunkt | Antwort |
|---|---|
| `GET /status` | `{"addons": {"unlock": {"enabled", "locked"}, …}, "busy": [], "info": "…", "push": "…"}`; `info`: 16 Hex-Zeichen, Prüfsumme der Add-on-Beschreibung (wie in `/info`, ohne `enabled` und MACs) und der Version. Ändert sie sich, holt Home Assistant `/info` neu. `push`: siehe unten (seit 0.5). `update`: siehe "Updates" (seit 0.7). `plugins`: Kopie von `addons` für ältere Clients (vor 1.0 hieß der Schlüssel so). |
| `GET /info` | Beschreibung für Home Assistant (startet keinen Add-on-Prozess): `{"id", "name", "version", "mac": [..], "addons": [{"name", "title", "title_en", "enabled", "actions": [{"name", "title", "title_en", "icon", "auth"}], "sensors": [{"key", "title", "title_en", "icon"}], "selects": [{"title", "title_en", "icon", "action", "arg", "options", "value"}]}]}`. `id`: die ersten 32 Hex-Zeichen von sha256("poltergeist" + MachineGuid) (`HKLM\SOFTWARE\Microsoft\Cryptography`; ist sie nicht lesbar, der Computername). Sie steht nicht in `config.json` und bleibt bei Neuinstallation und neuem Token gleich. `name`: Computername. `update`: dasselbe Objekt wie in `/status`. `mac`: aktive Ethernet-/WLAN-Karten mit IPv4-Gateway oder LAN-Adresse, klein mit Doppelpunkten; virtuelle (VPN, Hyper-V, VMware …) werden am Namen aussortiert. `title_en`, `icon`, `auth` (nur `challenge`), `sensors` und `selects` stehen nur, wenn vorhanden. Eine Aktion ohne `title` heißt wie die Aktion. `auth` steht an einer Auswahl nur, wenn ihre Aktion versteckt ist und eine Challenge verlangt. |
| `POST /subscribe` | Body `{"webhook_id": "<64 Hex, a-f>", "port": 1..65535}` (Unbekanntes wird ignoriert) → `200 {"status": "subscribed"}`, bei ungültigen Feldern `400 {"error": "bad_request"}`. Siehe "Meldungen an Home Assistant". |
| `GET /challenge` | `{"nonce": ".."}`, gilt einmal und 30 s; eine neue ersetzt die alte |
| `POST /update/install` | Installiert das geprüfte Update (seit 0.7, siehe "Updates"): `202 {"status": "started"}` sofort, `404 no_update`, `409 busy` (eine Aktion oder ein Update läuft), `429 rate_limited`. Solange es installiert wird, antworten Add-on-Aktionen mit `409 {"error": "updating"}`. Ein Add-on mit dem Namen `update` ist dadurch nicht über diesen Pfad erreichbar. |
| `POST /<add-on>/<aktion>` | Antwort des Add-ons; in der Benutzersitzung `202 started` / `200 busy`; sonst `403`, `404`, `429` |

Fehler: falscher Token `403 {"error": "forbidden"}`; Add-on aus `403 {"error": "disabled"}`; falsche, fehlende oder abgelaufene Challenge-Antwort bei gültigem Token
`403 {"error": "bad_response"}` (so kann Home Assistant ein geändertes Geheimnis erkennen); Rate-Limit `429 {"error": "rate_limited"}`.
Ein Body, der kein JSON-Objekt in gültigem UTF-8 ist oder über 4096 Bytes hat: `400 {"error": "bad_request"}` (ein leerer Body ist erlaubt); es startet keine Aktion.

### Meldungen an Home Assistant (seit 0.5)

Der PC meldet Änderungen selbst, damit Home Assistant nicht nur abfragen muss (Abfragen bleiben als Rückfall).

- **Anmelden:** `POST /subscribe` (mit Token). Ziel ist immer die IP der Anfrage, nie etwas aus dem Body. Die letzte Anmeldung gilt. Gespeichert in `webhook.json` im Datenordner (Kennung, IP, Port); der Ordner ist nur für SYSTEM und Administratoren lesbar (wie `config.json`, das setzt das Setup per Vererbung). Fehlt die Datei oder ist sie ungültig, gibt es kein Abo, und der Host läuft normal weiter.
- **`push` in `/status`:** erste 16 Hex-Zeichen von sha256(Kennung), ohne Abo und für jede andere Anfrage-IP als die gespeicherte `""`. Ältere Hosts haben das Feld nicht.
- **Melden:** `POST /api/webhook/<Kennung>` mit `{"event": "changed" | "suspend" | "shutdown"}` über einen einfachen Winsock-Socket (Klartext-HTTP/1.1 mit `Connection: close`, kein WinHTTP, kein https, kein Proxy, keine Umleitungen). Es gibt EINEN Endzeitpunkt für Verbinden, Senden und Statuszeile; nur die Statuszeile zählt (2xx), höchstens 256 Byte werden gelesen. Läuft Home Assistant mit https, meldet sich die Integration nicht an, und es bleibt beim Abfragen. IPv6 geht, aber ohne Scope-Id (link-lokale Ziele nicht).
  - `changed`: gesperrt/entsperrt, an-/abgemeldet, Host gestartet, aufgewacht, ein Programm aus dem `status` eines Add-ons (z. B. ein Spiel) gestartet oder beendet. Den Start bemerkt das Tray, sobald ein Fenster des Programms in den Vordergrund kommt (`SetWinEventHook`, kein Polling), und setzt das Ereignis `Global\Poltergeist.Changed`; der Host prüft selbst nach und meldet nur ein Programm, das er noch nicht beobachtet. Ohne Tray oder ohne Fenster im Vordergrund bleibt es bei der Abfrage. Nach Start und Aufwachen wird bis zu 5 Minuten mit wachsendem Abstand wiederholt (1, 2, 4, 8, dann 15 s), sonst gibt es einen Versuch. Fehlschläge stehen mit Phase und Grund im Log ("Verbinden/Senden/Antwort, Fehler N" bzw. "Status N"; erster Fehlschlag und jeder neue Grund, nie die Kennung); nach einem Fehlschlag schließt der Socket hart (`SO_LINGER` 0), damit Windows nichts verspätet zustellt. Nach Sperr-/Anmelde-Ereignissen und Aufwachen kommt einmal nach 2 s eine zweite Meldung, weil `locked` (Add-on `unlock`) daran hängt, ob `LogonUI.exe` läuft, und Windows das Ereignis früher melden kann.
  - `suspend` (Standby) und `shutdown` (Herunterfahren, Neustart): brechen eine wartende Wiederholung ab, werden synchron mit hartem Limit gesendet (1,3 s bzw. 0,8 s; Windows gibt rund 2 s) und nie wiederholt. Danach werden Sitzungsereignisse (Sperren usw.) bis "aufgewacht", höchstens 10 s lang, verworfen; sie brechen ein sendendes `suspend` nicht ab.
- **Quellen:** `WTSRegisterSessionNotification` (Sperren, Entsperren, An-, Abmelden), `PowerRegisterSuspendResumeNotification` (Standby, Aufwachen), `WM_ENDSESSION` (Herunterfahren; kein Abmelden eines Benutzers). Unbelegt, ob ein Prozess in Sitzung 0 ohne Dienst die beiden letzten bekommt, und bei Modern Standby gibt es kein Suspend-Ereignis: dann bleibt es bei den Abfragen.
- **Test:** Nur mit `--data` versteht das Ereignisfenster (Klasse `Poltergeist.Notify`) die registrierte Nachricht `Poltergeist.Test` (`wParam` = `PBT_APMSUSPEND` oder `PBT_APMRESUMEAUTOMATIC`). `test_native.py` nutzt sie sowie `WM_WTSSESSION_CHANGE` und `WM_ENDSESSION` an dieses Fenster.
- **Leerlauf:** kein Timer, kein Polling; ein Timer läuft nur während einer Wiederholung oder des Nachmeldens. Gemessen (Host allein mit `--data` auf einem verborgenen Desktop): 8,1 MB Working Set mit 0.4.1; 0.5.0 10,5 MB Working Set und 1,9 MB private Bytes ohne Abo, unverändert nach 5 Meldungen; 0 ms CPU in 10 s. Der Rest ist gemeinsam genutzter DLL-Speicher des Fensters (user32/IMM32/MSCTF/uxtheme) sowie powrprof und wtsapi32.

`POST /unlock` (= `/unlock/unlock`) verlangt im Body `{"response": sha256(secret + nonce)}` als Hex, höchstens ein Aufruf pro 60 s.

## Updates (seit 0.7)

Poltergeist prüft die GitHub-Releases und meldet neue Versionen. **Installiert wird nur auf Klick**, nie von selbst.

- **Prüfen:** automatisch laut `update_check` in `config.json` (Einstellungsfenster, Abschnitt "Updates"): `"daily"` (Standard, auch bei fehlendem oder ungültigem Wert) 10 min nach dem Start des Hosts, dann alle 24 h; `"weekly"` erst 7 Tage nach der letzten Suche, frühestens 10 min nach dem Start; `"off"` gar nicht. Eine Änderung wirkt ohne Neustart, spätestens nach einer Stunde. Immer möglich ist Tray → "Nach Updates suchen". Der Host startet dafür kurz `Poltergeist.exe --update-check`; nur dieser Hilfsprozess lädt WinHTTP, der Host bleibt so klein wie vorher. Quelle fest im Code: `releases/latest` von `allmightychaos/poltergeist`. Vorabversionen nur mit `"update_channel": "pre"` in `config.json`.
- **Melden:** Tray-Benachrichtigung einmal je neuer Version und Menüpunkt "Update auf X installieren"; `update` in `/status` und `/info` (`installed`, `latest`, `available`, `notes_url`, `checked`, `error`, `state`, `result`); in Home Assistant die Update-Entität der Integration 0.7.
- **Installieren:** Tray-Menü oder `POST /update/install` (HA). Tray und Host sprechen über zwei benannte Ereignisse (`Global\Poltergeist.UpdateCheck`, `...UpdateInstall`), die normale Benutzer nur setzen dürfen, ohne Windows-Abfrage; mehr als "prüfe" oder "installiere das schon geprüfte Update" kann damit niemand auslösen. Antworten stehen in `public\update.json` im Datenordner (Ordner `public`, der einzige Teil, den Benutzer lesen dürfen).
- **Echtheit:** Allein die **Signatur** beweist sie (die Prüfung der Download-Adresse ist nur eine zusätzliche Hürde: WinHTTP folgt Umleitungen). Jedes Release enthält `SHA256SUMS` und `SHA256SUMS.sig` (ECDSA P-256 über SHA-256 von `SHA256SUMS`). Zwei öffentliche Schlüssel (Alltags- und Ersatzschlüssel, jeder gilt allein) stecken in der exe; ohne gültige Signatur, bei falscher Prüfsumme oder nicht höherer Version wird nichts installiert, nur ins Log geschrieben und im Tray gemeldet. Die Prüfung läuft nach dem Download und vor dem Entpacken bzw. Ersetzen; Downloads liegen in `ProgramData\Poltergeist\updates` (nur SYSTEM und Administratoren), exe höchstens 5 MB, Add-on-Zip höchstens 200 MB.
- **Was:** `Poltergeist.exe` (Datei `Poltergeist-Setup.exe` des Releases) und jedes **installierte** Add-on, für das das Release `<name>.zip` enthält. Nicht installierte Add-ons kommen nie dazu. Einstellungen, Token, Geheimnis, PIN und Webhook bleiben unberührt.
- **Austausch** (SYSTEM, ohne Fenster): erst alles laden und prüfen, die neue exe muss einen **Selbsttest** (`--selftest`) bestehen, dann Add-ons (je Ordner atomar), dann die exe (die laufende wird zu `Poltergeist.exe.alt`, die neue nimmt ihren Platz), Host über die Aufgabe neu starten. Das Tray startet sich bei geänderter exe selbst neu. **Zurückrollen:** meldet sich der neue Host nicht binnen 60 s, kommen alte exe und alte Add-ons zurück (Meldung im Log und im Tray). Nach Erfolg werden `.alt` und Downloads gelöscht. Während der Installation lehnt der Host Aktionen mit `409 {"error":"updating"}` ab und startet kein `status_command` (`/status` zeigt den letzten Wert).

**Von Hand wiederherstellen** (nur wenn ein Update mittendrin abgebrochen ist und Poltergeist nicht mehr startet; der Host stellt Add-on-Ordner beim Start selbst zurück):
`Poltergeist.exe.alt` im Programmordner ist die alte Fassung. Fehlt `Poltergeist.exe`, oder ist sie kaputt (`Poltergeist.exe.fehler` ist die als fehlerhaft erkannte neue): in einer Administrator-PowerShell
`Rename-Item "C:\Program Files\Poltergeist\Poltergeist.exe.alt" "Poltergeist.exe"` (eine vorhandene kaputte `Poltergeist.exe` vorher löschen oder umbenennen), danach liegt ein Add-on-Ordner noch in `addons\.update-alt\<Name>`,
und `addons\<Name>` fehlt oder ist neu: den Ordner `addons\<Name>` löschen und den aus `.update-alt` zurückverschieben. Dann `Poltergeist.exe --start` (oder Neustart des PCs). Das Log: `C:\ProgramData\Poltergeist\poltergeist.log`, Zeilen mit `[update]`.
Im Zweifel das Setup einer früheren Version noch einmal ausführen: es behält Token und PIN. Bei einer Version vor 1.0 fallen die Add-on-Einstellungen aber auf den Standard zurück, sobald die Config schon neu gespeichert wurde (dann heißt der Abschnitt `addons` statt `plugins`).

Nur mit `--data` (Tests) gelten die Einstellungen `update_url` (statt GitHub, auch http), `update_pubkey` und `update_pubkey2` (statt der einkompilierten Schlüssel), `update_check_delay`, `update_check_interval`, `update_ack_seconds`, `update_test_no_ack` (der neue Host meldet sich nicht: löst das Zurückrollen aus) und `update_strict_owner` (auch der eigene Besitzer eines vorab angelegten Ereignisses gilt als fremd).
Eine Testversion der exe baut `build-native.ps1 -TestVersion 0.7.1` (nur für die Tests, nie für ein Release).

## Add-ons schreiben

Die verbindliche Beschreibung ab 1.0 ist [ADDONS.md](ADDONS.md) (Englisch).

Ein Add-on ist ein Ordner mit `addon.json` und einer exe (beliebige Sprache), verteilt als Zip mit genau diesem Ordner. Name: `a-z 0-9 _ -`.

```json
{
  "title": "Beispiel",
  "title_en": "Example",
  "exe": "beispiel.exe",
  "defaults": {"enabled": true, "farbe": "rot"},
  "actions": {"los": {"auth": "token", "run_as": "system", "rate_limit": 0, "title": "Los", "title_en": "Go", "icon": "mdi:play"}, "pruefen": {"hidden": true}},
  "status": {"laeuft": {"process": "notepad.exe"}},
  "sensors": {"laeuft": {"title": "Läuft", "title_en": "Running", "icon": "mdi:check"}},
  "selects": [{"title": "Plan", "title_en": "Plan", "icon": "mdi:menu", "action": "setzen", "arg": "plan", "options": "plaene", "value": "aktiv"}],
  "status_command": false,
  "settings": [
    {"key": "farbe", "label": "Farbe"},
    {"key": "wartezeit", "label": "Wartezeit (Sekunden)", "min": 1, "max": 60},
    {"key": "pfad", "label": "Programmdatei", "type": "file"}
  ]
}
```

- Aufruf: `beispiel.exe los`. Einstellungen kommen als Umgebungsvariablen `SET_FARBE`, Felder aus dem JSON-Body als `ARG_<NAME>`.
  Token und Geheimnis bekommt ein Add-on nie.
- Antwort: erste Zeile auf stdout `<HTTP-Code> <JSON>`, z. B. `202 {"status": "started"}`. Danach darf es weiterarbeiten; weitere Zeilen landen im Log.
- `auth`: `token` oder `challenge`. `run_as`: `system` oder `user` (Sitzung des Benutzers; keine stdout-Antwort, Log über `SET_LOG_FILE`).
- Sprache der Oberfläche: Tray, Setup, Einstellungen und die PIN-Fenster der Add-ons sind deutsch oder englisch, je nach Windows-Anzeigesprache des Benutzers,
  der sie öffnet (`GetUserDefaultUILanguage`: Deutsch in jeder Region → Deutsch, sonst Englisch; keine Auswahl). Texte aus dem Manifest, die das Tray oder das Fenster zeigt
  (`title`, `setup`, `setup_again`, Einstellungen `label`), haben optional eine Entsprechung mit `_en`; fehlt sie (Add-ons von vor 0.6), gilt der deutsche Text.
  Der Host (SYSTEM) erzeugt keine Texte für die Oberfläche; Logs und HTTP-Antworten bleiben unverändert. Nur mit `--data` erzwingt die Umgebungsvariable `POLTERGEIST_LANG=de|en`
  die Sprache (Tests); `POLTERGEIST_PROGRAMFILES` (ebenfalls nur mit `--data`) setzt den Programmordner für Tests des Installationsfensters. `--data ORDNER` allein öffnet das Installationsfenster.
- Für `GET /info` (nur diese Felder, nie `defaults` oder Einstellungswerte): `title_en` (optional, englischer Titel; neben jedem `title` erlaubt, am Add-on, an Aktionen, Anzeigen und Auswahlen; die HA-Integration zeigt ihn, wenn Home Assistant nicht auf Deutsch läuft, sonst `title`; gehört zur Prüfsumme), je Aktion `title` (sonst der Name), `icon` (mdi:…) und `hidden: true`
  (Aktion fehlt in `/info`, bleibt aber aufrufbar, z. B. `diag`); `sensors` (Objekt: Status-Feld → `title`, `icon`) macht aus Ja/Nein-Feldern von `/status` Anzeigen;
  `selects` (Liste) beschreibt eine Auswahl: `action` ist die Aktion, `arg` das Body-Feld mit der gewählten Kennung, `options` das Feld in `/status` mit der Liste
  `[{"id", "name"}]` und `value` das Feld mit der aktiven Kennung (z. B. `powerplan`: `plans` und `active`). Ein Add-on mit ungültigem Manifest (Regeln in
  [ADDONS.md](ADDONS.md)) wird übersprungen und mit Grund im Log gemeldet.
- `status` prüft, ob ein Programm läuft. Mit `status_command: true` liefert zusätzlich `beispiel.exe status` eigene Felder.
- `"setup": "PIN hinterlegen…"` macht aus dem Add-on einen Menüpunkt im Tray. Er startet `beispiel.exe setup` mit Adminrechten und den
  `SET_`-Variablen; das Add-on zeigt sein eigenes Fenster. Exit-Code 0 schaltet es ein, 1 heißt abgebrochen. Übers Netz nicht erreichbar.
  Optional: `"setup_en": "Set PIN…"` und `"setup_again_en": "Change PIN…"` für die englische Oberfläche (fehlen sie, gilt der deutsche Text). `"setup_again": "PIN ändern…"` ist die Beschriftung des Menüpunkts, sobald das Add-on eingerichtet ist. `"setup_file": "pin_file"`
  nennt die Einstellung, deren Standardpfad auf Existenz geprüft wird: Gibt es die Datei, gilt das Add-on als eingerichtet. Ohne
  `setup_again` bleibt es bei `setup`. Beispiel `unlock`: erst "Entsperren: PIN hinterlegen…", danach "Entsperren: PIN ändern…".
  Ist das Add-on laut `setup_file` schon eingerichtet, öffnet der Menüpunkt zuerst ohne Windows-Abfrage ein kleines Fenster mit dem Text
  aus `"setup_done"` (`"setup_done_en"`, sonst "Bereits eingerichtet.") und einem Knopf mit der Beschriftung `setup_again`; erst er startet `setup`.
- `settings` (optional) legt fest, was das Einstellungsfenster zeigt: `key` (muss in `defaults` stehen), `label` (optional `label_en` für die englische Oberfläche; fehlt es, gilt `label`), `type` (nur `"file"`: Feld mit
  "Durchsuchen…") sowie `min` und `max` für Zahlen. Der Typ (Zahl, Text, ja/nein) folgt dem Wert in `defaults`; Listen und Objekte werden nicht gezeigt.
  Das Kästchen "ein/aus" hat jedes Add-on, auch ohne `defaults`.
- Add-ons mit `run_as: system` haben volle Rechte auf dem PC: nur aus vertrauenswürdiger Quelle installieren.

## Entwickeln

```powershell
.\build-native.ps1
```
```powershell
py tests/unsichtbar.py -m unittest tests.test_native
py tests/unsichtbar.py -m unittest tests.test_settings
py tests/unsichtbar.py -m unittest tests.test_update
```

Der Build braucht Visual Studio 2022 mit C++ und landet in `%USERPROFILE%\poltergeist-build\native`. Die Tests starten die echte exe auf Port 8798
(nur localhost). Add-ons: `build-addon.ps1` im jeweiligen Ordner. Icon: `native\icon\build_icon.py`.
`tests/unsichtbar.py` startet die Tests auf einem eigenen, unsichtbaren Windows-Desktop: Fenster, Meldungen und Fokus stören niemanden, der
am PC arbeitet. Am Ende steht, wie viele Fenster trotzdem auf dem sichtbaren Desktop erschienen sind (soll 0 sein). Für `unlock`:
`py ..\core\tests\unsichtbar.py -m unittest tests.test_pin_dialog` im Ordner `unlock`. Immer nur ein Lauf gleichzeitig.
**Ohne Adminrechte ansehen, mit Adminrechten ändern** (`native/changes.cpp`): Der Host schreibt `public\settings.json` (HA-Adresse, `update_check`, je
Add-on `enabled`, `todo` = noch einzurichten, und die Felder aus `settings`; nie Token, Geheimnis oder andere Schlüssel), sobald sich im Datenordner
etwas ändert. Das Einstellungsfenster liest nur das. Werte in `settings` sind damit für alle Benutzer des PCs lesbar: keine Geheimnisse dort ablegen.
"Speichern" startet `--apply` mit den Änderungen in der Befehlszeile; der erhöhte Prozess nimmt nur bekannte Schlüssel mit passendem Typ in den
Grenzen des Manifests an, sonst gar nichts. "Add-on hinzufügen…" wählt ohne Adminrechte aus; `--add-files` kopiert eine Datei nur mit unveränderter
SHA-256-Prüfsumme. Der Host selbst nimmt keine Änderungen von normalen Benutzern an. Fehlt die Ansicht (Host nie gelaufen, Config kaputt), öffnet sich
das Fenster wie früher mit Windows-Abfrage.

API lokal prüfen (Admin-PowerShell): `scripts\test-api.ps1`.

## Home Assistant

`secrets.yaml` (Werte aus dem Tray; `poltergeist_secret` ist das **Geheimnis**, nie das Token):
```yaml
poltergeist_token: "..."
poltergeist_secret: "..."
```

`configuration.yaml` (`<PC-IP>` durch die IP des PCs ersetzen, Port `8766`):
```yaml
rest_command:
  poltergeist_status:
    url: "http://<PC-IP>:8766/status"
    method: get
    headers:
      X-Token: !secret poltergeist_token
  poltergeist_challenge:
    url: "http://<PC-IP>:8766/challenge"
    method: get
    headers:
      X-Token: !secret poltergeist_token
  poltergeist_unlock:
    url: "http://<PC-IP>:8766/unlock"
    method: post
    headers:
      X-Token: !secret poltergeist_token
    content_type: "application/json"
    payload: '{"response": "{{ answer }}"}'
  poltergeist_gw2_start:
    url: "http://<PC-IP>:8766/gw2/start"
    method: post
    headers:
      X-Token: !secret poltergeist_token
```

Skript (YAML neu laden bzw. HA neu starten; dann im Dashboard einen Button mit Aktion `script.poltergeist_unlock_und_gw2`):
```yaml
script:
  poltergeist_unlock_und_gw2:
    alias: PC entsperren und GW2 starten
    mode: single
    sequence:
      # hier vorher dein WoL-/Strom-Schritt
      - variables:
          pc_secret: !secret poltergeist_secret
      - repeat:   # warten, bis Poltergeist antwortet (max. 5 Minuten)
          sequence:
            - action: rest_command.poltergeist_status
              response_variable: st
              continue_on_error: true
            - if: "{{ st is not defined or st.status != 200 }}"
              then:
                - delay: 5
          until: "{{ (st is defined and st.status == 200) or repeat.index >= 60 }}"
      - action: rest_command.poltergeist_challenge
        response_variable: ch
      - action: rest_command.poltergeist_unlock
        data:
          answer: "{{ (pc_secret ~ (ch.content if ch.content is mapping else ch.content | from_json).nonce) | sha256 }}"
        response_variable: un
      - if: "{{ un.status not in [200, 202] }}"
        then:
          - stop: "Poltergeist hat das Entsperren abgelehnt"
            error: true
      - repeat:   # warten, bis der PC entsperrt ist (max. 60 s)
          sequence:
            - delay: 3
            - action: rest_command.poltergeist_status
              response_variable: st2
          until: "{{ (st2.content if st2.content is mapping else st2.content | from_json).addons.unlock.locked == false or repeat.index >= 20 }}"
      - delay: 10   # Desktop fertig laden lassen
      - action: rest_command.poltergeist_gw2_start
```

**Aufwecken und Netzwerkkarte:** Home Assistant fragt den PC regelmäßig ab (alle 60 s, ohne Antwort alle 15 s). Manche Netzwerkkarten wecken den PC aus dem Standby, wenn solche Pakete eintreffen. Abhilfe: Geräte-Manager → Netzwerkadapter → Karte → Energieverwaltung → "Nur Magic Packet kann Computer aus dem Ruhezustand aktivieren". Nicht getestet.

**Unverifiziert (in HA zu prüfen):** dass `rest_command` die Antwort per `response_variable` liefert (`.status`, `.content`), dass
`continue_on_error` bei Verbindungsfehlern greift und ob `rest_command` bei HTTP 403/429 die Antwort zurückgibt oder einen Fehler wirft.
Bei Abweichungen das Log (`poltergeist.log`) lesen und die Skriptausgabe in HA (Entwicklerwerkzeuge → Aktionen) schicken.
