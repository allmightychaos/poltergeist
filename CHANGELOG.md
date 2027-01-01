# Änderungen

> Dieses Dokument wird KI-gestützt anhand der Änderungen des Autors gepflegt.

## 1.0.0 – 2027-01-01

Ab dieser Version bleibt die Schnittstelle stabil: 1.x ergänzt nur optionale Felder (siehe `core/ADDONS.md`).

- Enthält alle Änderungen von 0.9.1 (unten), das kein eigenes Release bekam.
- Die Deinstallation mit "Einstellungen löschen" entfernt auch den Registry-Eintrag `HKCU\Software\Poltergeist` (zuletzt gemeldete Update-Version).
- Oberfläche und Deinstallation auf englischem Windows 11 geprüft; Entsperren und die Windows-Abfrage nach Adminrechten dort nicht.
- READMEs und Add-on-Dokumentation gekürzt.

## 0.9.1 – 2027-01-01

Vorbereitung auf 1.0: Ab dann bleibt die Schnittstelle für Add-ons und Home Assistant stabil.

- Der Abschnitt `plugins` in `config.json` und in `GET /status` heißt jetzt `addons`. Alte Configs gelten weiter, in der Datei steht der neue Name erst nach dem nächsten Speichern. `/status` liefert `plugins` weiter als Kopie, ältere Integrationen und eigene YAML laufen unverändert.
- Steht ein Add-on in beiden Abschnitten, gilt `addons`; in einem der beiden ausgeschaltet bleibt es aus.
- Neue Anleitung für eigene Add-ons auf Englisch (`core/ADDONS.md`) mit einer Vorlage zum Kopieren (`core/addon-template`).
- Fehlerhafte `addon.json` werden strenger geprüft: Ein Add-on mit falschem `run_as`, `auth`, `rate_limit`, `hidden` oder Aktionsnamen wird übersprungen, der Grund steht im Log. Bisher lief ein Tippfehler bei `run_as` unbemerkt mit SYSTEM-Rechten. `setup` und `status` sind als Aktionsnamen nicht mehr erlaubt.
- Ein ungültiger Body ergibt `400 bad_request`, statt dass die Aktion ohne Angaben startet. Ein leerer Body bleibt erlaubt.
- Ein Add-on mit einer ungültigen Zahl in seiner Antwort macht `/status` nicht mehr für alle unlesbar. Für `config.json` gilt dieselbe Prüfung: Zahlen wie `007` sind dort ungültig.
- Aktionen ohne `title` erscheinen in Home Assistant mit dem Namen der Aktion.

## 0.9.0 – 2026-12-29

- **Add-on `gw2` in C++ statt Python:** Die Zip ist 0,16 statt 72 MB groß, die Suche auf dem Bildschirm rund sechsmal so schnell.
- Add-on `gw2` erkennt den deutschen und den englischen Launcher, unabhängig vom Launcher-Theme.
- Home Assistant erfährt sofort, wenn ein angezeigtes Programm (z. B. das Spiel) startet oder endet, auch wenn du es selbst am PC startest.
- Wird der Launcher vor dem Anmelden geschlossen, ist das Add-on nach rund 10 s wieder frei statt nach bis zu 2 Minuten.
- Release-Dateien baut jetzt GitHub Actions; signiert wird weiter lokal.
- Einzelheiten in den Einträgen 0.8.1 und 0.8.2 darunter (ohne eigenes Release).

## 0.8.2 – 2026-12-29

- Home Assistant erfährt auch sofort, wenn du ein angezeigtes Programm selbst am PC startest (z. B. das Spiel beim Add-on `gw2`), sobald sein Fenster in den Vordergrund kommt. Bisher fiel das erst bei der nächsten Abfrage auf, bis zu 60 s später.

## 0.8.1 – 2026-12-29

- Home Assistant erfährt sofort, wenn ein angezeigtes Programm endet (z. B. "Spiel läuft" beim Add-on `gw2`). Bisher fiel das erst bei der nächsten Abfrage auf, bis zu 60 s später.
- Add-on `gw2` ist jetzt in C++ statt Python: Die Zip ist 0,16 statt 72 MB groß, die Suche auf dem Bildschirm rund sechsmal so schnell. Ablauf und Einstellungen sind gleich.
- Add-on `gw2` erkennt den deutschen und den englischen Launcher, unabhängig vom Hintergrund des Launcher-Themes.
- Add-on `gw2`: Wird der Launcher vor dem Anmelden geschlossen, endet die Aktion nach rund 10 s. Bisher suchte sie bis zu 120 s weiter, und Home Assistant meldete solange "Die Aktion läuft schon."
- Release-Dateien baut jetzt GitHub Actions; signiert wird weiter lokal.

## 0.8.0 – 2026-12-19

- **Neue Oberfläche im Windows-11-Stil**, hell und dunkel: Tray-Menü, Einstellungen, Installationsfenster und PIN-Fenster.
- Einstellungen und "Add-on hinzufügen…" öffnen ohne Windows-Abfrage; sie kommt erst, wenn etwas geändert wird.
- Die automatische Update-Suche ist einstellbar (aus, täglich, wöchentlich).
- Home Assistant erfährt sofort, wenn der PC heruntergefahren oder neu gestartet wird.
- Etwas weniger Speicher (Segment-Heap).
- Einzelheiten in den Einträgen 0.7.1 bis 0.7.10 darunter (ohne eigenes Release).

## 0.7.10 – 2026-12-19

- Einstellungen und "Add-on hinzufügen…" öffnen ohne Windows-Abfrage. Sie kommt erst, wenn etwas geändert wird: bei "Speichern" (mit Schild; ohne Änderung keine Abfrage) bzw. nach der Dateiauswahl zum Kopieren. "Abbrechen" und Schließen fragen nie.
- Dafür schreibt der Host die nicht geheimen Werte (HA-Adresse, Update-Häufigkeit, je Add-on ein/aus und die Felder aus "settings") nach `public\settings.json`; Token, Geheimnis, Verbindungscode und PIN stehen dort nie. Die Änderungen gehen in der Befehlszeile an den erhöhten Prozess, der alles neu prüft; Add-on-Dateien kopiert er nur, wenn ihre Prüfsumme noch zur Auswahl passt.
- Ist ein Add-on schon eingerichtet (PIN hinterlegt), öffnet "… ändern…" zuerst ein kleines Fenster; die Windows-Abfrage kommt erst beim Knopf darin. Neu im Manifest, optional: `setup_done` / `setup_done_en` (Text dieses Fensters).
- Add-on Entsperren: Das PIN-Fenster hat jetzt das Poltergeist-Symbol in Titelleiste und Taskleiste.

## 0.7.9 – 2026-12-19

- Installationsfenster und PIN-Fenster (Add-on Entsperren) sind im Windows-11-Stil neu gezeichnet: hell und dunkel nach der Windows-Einstellung samt dunkler Titelleiste, hoher Kontrast mit den Systemfarben, Knopfleiste unten. Felder, Prüfungen, Installation und das Speichern der PIN sind unverändert.
- Das Installationsfenster richtet seine Höhe nach dem Text; längere Meldungen werden dadurch nicht mehr abgeschnitten.

## 0.7.8 – 2026-12-19

- Menü: Zeilen in der Größe der Windows-11-Menüs (Hervorhebung 40 px, Abstand 4 px); das Menü ist dadurch höher.

## 0.7.7 – 2026-12-19

- Menü: Die Hervorhebung einer Zeile ist höher (30 statt 28 px), der Abstand dazwischen kleiner; das Menü bleibt gleich groß.
- Einstellungen: Die Ausklappliste hat keinen blauen Systemrahmen mehr.
- "Keine URL" steht nicht mehr bei der HA-Adresse (Einstellungen, Setup, Fehlermeldung).

## 0.7.6 – 2026-12-19

- Das Einstellungsfenster ist neu gezeichnet (Windows-11-Stil, hell und dunkel nach der Windows-Einstellung samt dunkler Titelleiste, hoher Kontrast mit den Systemfarben): je Abschnitt und Add-on eine Karte, Schalter mit "An"/"Aus" statt Häkchen, Unteroptionen eingerückt, Knopfleiste unten. Felder, Prüfung und Speichern sind unverändert; Eingabefelder bleiben echte Windows-Felder, Schalter und Knöpfe echte Steuerelemente (Tastatur, Vorlesen). Das Fenster folgt einem Wechsel hell/dunkel ohne Neustart.
- Die HA-Adresse hat jetzt die Beschriftung "Lokale IP-Adresse" mit dem Hinweis "Keine URL, z. B. 192.168.1.10" darunter.
- Bausteine: Knopf und Auswahl lassen außen Platz für den Fokusrahmen (wie das Menü), Schalter mit "An"/"Aus" und mehrzeiligem Text, Fokusrahmen am Schalter in Pillenform. Hell/dunkel-Erkennung und Add-on-Symbole liegen jetzt in `ui.h` (vorher im Tray).

## 0.7.5 – 2026-12-19

- Weniger Speicher: Poltergeist nutzt den Segment-Heap von Windows (`core/native/app.manifest`). Gemessen rund 0,8 MB private Bytes weniger im Host und 0,9–1,1 MB im Tray; der private Working Set bleibt fast gleich.

## 0.7.4 – 2026-12-19

- Das Rechtsklickmenü am Tray-Symbol ist neu gezeichnet (Windows-11-Stil, hell und dunkel nach der Windows-Einstellung, hoher Kontrast mit den Systemfarben, Skalierung je Bildschirm), mit Statuspunkt und Version im Kopf. Einträge und Befehle sind dieselben; Tastatur und Vorlesefunktion bleiben erhalten.
- Fette Schrift der neuen Oberfläche ist jetzt "Segoe UI Semibold". Vorher fettete Windows die normale Schrift künstlich, die Kopfzeile des Menüs wirkte verschwommen.
- Die Update-Tests leiten ihre Versionsnummern aus `version.h` ab.

## 0.7.3 – 2026-12-19

- Grundlage der neuen Oberfläche im Windows-11-Stil: eigene Bausteine mit eigenem Zeichner nur über GDI (`core/native/ui/`), Bildprüfung `core/tests/bausteine.cpp`. Der Update-Schalter im Einstellungsfenster benutzt sie.

## 0.7.2 – 2026-12-19

- Die automatische Suche nach Updates lässt sich im Einstellungsfenster einstellen (Abschnitt "Updates"): Schalter an/aus, "Täglich" oder "Wöchentlich", dazu der Zeitpunkt der letzten Suche. Config-Schlüssel `update_check`: `daily` (Standard), `weekly`, `off`. Suchen von Hand und Installieren auf Klick gehen immer.

## 0.7.1 – 2026-12-19

- Home Assistant erfährt jetzt sofort, wenn der PC heruntergefahren oder neu gestartet wird: Der Host hört auf das Ereignis 1074 im Systemprotokoll. Die bisherige Meldung (`WM_ENDSESSION`) kam nie an. Ein abgebrochenes Herunterfahren korrigiert die nächste Abfrage. Dafür lädt der Host zusätzlich `wevtapi.dll` (gemessen rund 0,1 MB private Bytes).

## 0.7.0 – 2026-12-18

- **Auto-Updates, nur auf Klick**. Der Host startet 10 min nach dem Start, dann alle 24 h und auf Anforderung (Tray "Nach Updates suchen") den Hilfsprozess `--update-check`, der als einziger WinHTTP lädt (verzögert; Host-RAM unverändert) und `releases/latest` von `allmightychaos/poltergeist` abfragt (Vorabversionen nur mit `update_channel: "pre"`). Ergebnis: `update-check.json` im Datenordner und `public\update.json` für das Tray (einziger Teil des Datenordners, den Benutzer lesen dürfen).
- Melden: Tray-Benachrichtigung einmal je Version, Menüpunkte "Update auf X installieren" und "Nach Updates suchen" (deutsch/englisch), `update` in `/status` und `/info`. Das Tray startet sich selbst neu, wenn sich seine exe geändert hat.
- Installieren auf Klick: Tray über zwei benannte Ereignisse (nur Setzen für angemeldete Benutzer, ohne UAC), HA über neues `POST /update/install` (Token; 202 sofort, 404 `no_update`, 409 `busy`, 429). Der Hilfsprozess `--update-apply` lädt, prüft, tauscht Add-ons (je Ordner atomar) und exe aus, startet den Host neu und stellt die alte Fassung zurück, wenn sich der neue nicht binnen 60 s meldet. Es gibt bewusst kein `update_auto`.
- Echtheit: `SHA256SUMS` und `SHA256SUMS.sig` (ECDSA P-256, bcrypt) in jedem Release, öffentlicher Schlüssel in der exe; Prüfung nach dem Download und vor dem Entpacken (Zip währenddessen festgehalten); Größenlimits (exe 5 MB, Zip 200 MB); nur höhere Version, die exe muss die Version des Releases tragen; nur installierte Add-ons.
- Nur mit `--data` (Tests) gelten `update_url`, `update_pubkey`, `update_check_delay`, `update_check_interval`, `update_ack_seconds`; `build-native.ps1 -TestVersion` baut eine Test-exe mit anderer Version.
- Härtung nach unabhängiger Prüfung: (1) Zurückrollen prüft jedes Ergebnis, beendet Prozesse aus den Add-on-Ordnern, wiederholt und räumt bei einem Fehlschlag nicht auf (`failed`/`rollback_failed`, Anleitung in der README); (2) beim Start des Hosts werden Reste eines abgestürzten Austauschs zuerst zurückgestellt, ein hängender Stand `running` wird `failed`/`interrupted`; (3) während der Installation lehnt der Host Aktionen mit `409 {"error":"updating"}` ab und startet kein `status_command` (letzter Wert); (4) die neue exe muss vor dem Tausch `--selftest` bestehen, das Log nennt, ob der Hilfsprozess aus dem Job ausgebrochen ist; (5) `read_file` scheitert bei Dateien über 1 MB statt still abzuschneiden, die Nebendatei wird per Handle gehasht; (6) vorab angelegte Ereignisse fremder Besitzer werden nicht benutzt, Abweisungen über das Ereignis höchstens alle 30 s; (7) `kill_image` nur in Sitzung 0; (8) Download-Adressen ohne Groß-/Kleinschreibung verglichen; (9) der Host-Prozess wird per Handle mit Startzeit und Programmpfad geprüft; (10) `--update-apply` löscht ohne lesbare Config oder außerhalb von `updates\` nichts; (11) `DisplayVersion` im Uninstall-Eintrag wird aktualisiert; (12) das Tray gibt die Beobachtung von `public\` nie auf; (13) zweiter, offline aufbewahrter Ersatzschlüssel (jede der beiden Signaturen gilt), das Signierwerkzeug des Herausgebers schützt den Schlüssel per Passwort (AES-256) und prüft vor dem Signieren Tag, Versionsmarkierung, `version.h` und Schlüssel.
- Neue Tests `core/tests/test_update.py`. HA-Integration 0.7.0: siehe das CHANGELOG von https://github.com/allmightychaos/poltergeist-ha.

## 0.6.1 – 2026-12-17 (in 0.7.0 enthalten, ohne eigenes Release)

- Aufgeräumt: alte Namen und Dateien aus der Zeit vor Poltergeist entfernt, gw2-Paket heißt `poltergeist_gw2`.

## 0.6.0 – 2026-12-17

- Die ganze sichtbare Oberfläche gibt es auf Deutsch und Englisch, nach der Windows-Anzeigesprache des Benutzers (`GetUserDefaultUILanguage`, einmal beim Start): Deutsch in jeder Region → Deutsch, alles andere → Englisch. Keine Sprachauswahl. Umfang: Tray-Menü und Meldungen, Setup- und Einstellungsfenster, Beenden-/Deinstallieren-Dialoge, Dateiauswahl, Fehlermeldungen, PIN-Fenster von `unlock`. Die deutschen Texte sind unverändert, nur der Platz für den Hinweis im Setup bei fehlender `config.json` ist größer (der letzte Satz war abgeschnitten). Logs, Kommentare und HTTP-Antworten bleiben wie sie sind. Keine Ressourcendateien: eine Hilfsfunktion `T(deutsch, englisch)` an der Stelle.
- Manifest: optionale englische Entsprechungen `setup_en`, `setup_again_en` und `label_en` (je Einstellung) sowie `title_en` für die Beschriftungen im Tray und Einstellungsfenster; fehlen sie (Add-ons von vor 0.6), gilt der deutsche Text. `unlock`, `power` und `gw2` haben sie. Das Tray-Menü zeigt z. B. "Unlock: Set PIN…" / "Unlock: Change PIN…".
- Nur mit `--data` (Tests): `POLTERGEIST_LANG=de|en` erzwingt die Sprache, `POLTERGEIST_PROGRAMFILES` setzt den Programmordner des Installationsfensters, und `--data ORDNER` allein öffnet das Installationsfenster. Beim PIN-Fenster gilt `POLTERGEIST_LANG` nur, wenn `SET_PIN_FILE` nicht im echten Datenordner (`ProgramData\Poltergeist`) liegt.
- `gw2` klickt weiter auf die deutschen Knöpfe "Anmelden" und "Spielen": Der Launcher muss auf Deutsch stehen (jetzt in `gw2/README.md`).
- Neue Tests: Beschriftungen auf Englisch (Menü, Meldungen, Einstellungen, Setup, PIN-Fenster), Add-ons ohne `_en` und je Sprache eine Prüfung, dass kein Text breiter oder höher ist als sein Feld; die vorhandenen Tests sind auf Deutsch festgenagelt.
- HA-Integration: siehe das CHANGELOG von https://github.com/allmightychaos/poltergeist-ha.

## 0.5.1 – 2026-12-17

- `power`: `POST /power/shutdown` meldet keinen Fehler mehr, wenn Windows schon herunterfährt oder das Herunterfahren geplant ist (Windows-Fehler 1115 und 1190), sondern `202`. Vorher zeigte Home Assistant bei jedem weiteren Druck "Der PC konnte die Aktion nicht ausführen".

## 0.5.0 – 2026-12-14

Enthält auch die noch nicht ausgelieferten Punkte von 0.4.1 (unten).

- Der PC meldet Änderungen selbst an Home Assistant (Webhook), statt nur auf Abfragen zu warten. Neuer Endpunkt `POST /subscribe` (nur mit Token): `{"webhook_id": "<64 Hex>", "port": 8123}` (Unbekanntes im Body wird ignoriert). Ziel ist immer die IP, von der die Anmeldung kam (nie aus dem Body); die Kennung ist ein Geheimnis und steht nie im Log. Die letzte Anmeldung gilt, ein unverändertes Abo wird nicht neu geschrieben. Gespeichert in `webhook.json` im Datenordner (dort dürfen nur SYSTEM und Administratoren lesen, wie bei `config.json`); eine fehlende oder kaputte Datei heißt "kein Abo", der Host läuft weiter. Ein Add-on mit dem Namen `subscribe` bleibt erreichbar (Aktionen haben immer einen zweiten Pfadteil).
- `GET /status` meldet `push`: die ersten 16 Hex-Zeichen von sha256(Kennung) oder `""` (kein Abo). Passt das nicht zur Kennung der Integration, meldet sie sich neu an. `push` ist nur für die gespeicherte Ziel-IP gefüllt (für jede andere Anfrage-IP `""`).
- Gemeldet wird `POST /api/webhook/<Kennung>` mit `{"event": ..}` (einfacher Winsock-Socket, Klartext-HTTP, ohne Proxy und Umleitungen, nur die Statuszeile zählt; https gibt es nicht: Läuft Home Assistant mit https, bleibt es beim Abfragen): `changed` (Sperren, Entsperren, An-/Abmelden, Host gestartet, Aufwachen), `suspend` (Standby) und `shutdown` (Herunterfahren). Nach Start und Aufwachen wird mit wachsendem Abstand (1 s, 2 s, 4 s ... bis 60 s) rund 5 Minuten wiederholt, sonst gibt es einen Versuch. Nach Sperren/Entsperren/An-/Abmelden und Aufwachen wird einmal nach 2 s nachgemeldet, weil `locked` aus dem Programm `LogonUI.exe` kommt und das Ereignis von Windows früher kommen kann. `suspend` und `shutdown` brechen eine wartende Wiederholung ab und werden synchron gesendet (Endzeitpunkt 1,3 s bzw. 0,8 s); ein gerade laufender Versuch von `changed` wird dabei sauber abgebrochen. Ereignisse blockieren den HTTP-Server nicht.
- Ereignisquellen: Sitzungsereignisse über `WTSRegisterSessionNotification` (alle Sitzungen) auf einem nie gezeigten Fenster mit eigenem Nachrichten-Thread (wartet beim Systemstart auf `Global\TermSrvReadyEvent`), Standby/Aufwachen über `PowerRegisterSuspendResumeNotification` (Rückruf), Herunterfahren über `WM_ENDSESSION` am selben Fenster. Im Leerlauf laufen kein Timer und keine Abfrage.
- Nur mit `--data`: Die registrierte Fensternachricht `Poltergeist.Test` stellt Stromereignisse für Tests nach.
- Fehlschläge beim Melden stehen mit Phase und Grund im Log (erster Fehlschlag und jeder neue Grund); Wiederholabstand höchstens 15 s; nach `suspend`/`shutdown` werden Sitzungsereignisse bis "aufgewacht" (höchstens 10 s) verworfen; `/subscribe` schreibt `webhook.json` nicht unter der Sperre der Meldungen; scheitert die Anmeldung für Sitzungsereignisse beim Start, wird sie einmal nach 30 s wiederholt.
- Neue Datei `native/notify.cpp`; `sha256()` ist jetzt in `app.h` deklariert; `build-native.ps1` linkt `powrprof` (mit `/DELAYLOAD`).
- HA-Integration 0.5.0: siehe das CHANGELOG von https://github.com/allmightychaos/poltergeist-ha. Mit älteren Poltergeist-Fassungen läuft sie weiter per Abfrage.
- Tests: `test_native.py` prüft Anmeldung (Eingaben, Adresse, `push`), alle Ereignisse, Wiederholung bis der Empfänger da ist, Abbruch durch `suspend`, einen hängenden Empfänger, Antworten außer 2xx und kaputte `webhook.json`.

## 0.4.1 – in Arbeit

- Manifest: optional `title_en` (englischer Titel) neben jedem `title`, das zu Home Assistant gelangt (Add-on, Aktionen, Anzeigen, Auswahlen). `GET /info` reicht es durch (nur Feld-Whitelist, leer oder kein Text wird ignoriert); es gehört zur Prüfsumme in `/status`. Ältere Hosts und Manifeste ohne `title_en` funktionieren weiter. `unlock`, `power`, `powerplan` und `gw2` haben englische Titel.
- HA-Integration 0.1.0 (https://github.com/allmightychaos/poltergeist-ha): zeigt `title_en`, wenn die Sprache von Home Assistant nicht Deutsch ist, sonst `title`. Die Kennungen der Entitäten bleiben sprachunabhängig. Texte der Integration selbst in Deutsch und Englisch, Code und Tests auf Englisch, englische und deutsche README, GitHub-Workflow (hassfest, HACS, pytest).

## 0.4.0 – 2026-12-14

- `GET /info` (mit Token) beschreibt den PC für die Home-Assistant-Integration: feste Kennung (Hash der Windows-MachineGuid, nicht in `config.json`; bleibt bei Neuinstallation und neuem Token gleich, bei unlesbarer MachineGuid gilt der Computername), Computername, Version, MAC-Adressen echter Netzwerkkarten und je Add-on Titel, `enabled`, Aktionen, Anzeigen und Auswahlen. Startet keinen Add-on-Prozess.
- `GET /status` meldet `info`: Kurzprüfsumme (16 Hex) von Add-on-Beschreibung und Version, ohne `enabled` und MACs. Home Assistant holt `/info` nur neu, wenn sie sich ändert. Ein Add-on-Manifest, in dem keine Aktion einen `title` hat (vor 0.4), steht in `/info` ohne Aktionen (keine kaputten Buttons); nach dem Aktualisieren des Add-ons erkennt Home Assistant das von selbst.
- Manifest: je Aktion optional `title`, `icon`, `hidden`; neu `sensors` und `selects`. Nur diese Felder gehen in `/info`. `unlock`, `power`, `powerplan` und `gw2` haben Titel und mdi-Symbole; `gw2` `diag` ist versteckt.
- Falsche, fehlende oder abgelaufene Challenge-Antwort: `403 {"error": "bad_response"}` statt `forbidden` (falscher Token bleibt `forbidden`). Die HA-Integration zeigt dafür einen eigenen Hinweis ohne erneute Anmeldung.
- Tray: "Verbindungscode kopieren" (`PG1.` + base64url von Token, Geheimnis und Port; nicht im Zwischenablageverlauf) mit Hinweis, wohin er gehört; scheitert das Kopieren (Zwischenablage belegt, kein Speicher), meldet das Tray einen Fehler, und der Code bleibt nicht in der Zwischenablage. "Token kopieren" und "Geheimnis kopieren" sind im Untermenü "Für YAML".
- `power`: neue Aktion `lock` (Sperren, in der Benutzersitzung).
- JSON: ungültiges UTF-8 wird abgelehnt (Config, Manifeste, Anfragen). Eine solche Config gilt als beschädigt und wird nie überschrieben; ein Add-on mit kaputtem Manifest wird übersprungen und einmal im Log gemeldet.
- HA-Integration (https://github.com/allmightychaos/poltergeist-ha, ab Home Assistant 2026.8.0) mit optionalem Test gegen die echte exe. In Home Assistant heißen die Add-ons "Funktionen". Abfrage alle 60 s (PC aus: alle 15 s), nach einer Aktion zusätzlich nach 2, 5, 10, 20 und 30 s. Bei Änderung der Beschreibung lädt der Eintrag einmal neu. Funktionen, die am PC ausgeschaltet sind, sind für Buttons und Auswahl nicht verfügbar; doppelte Namen in Auswahlen bekommen die Kennung angehängt. Eine neue Adresse per DHCP gilt nur, wenn die alte nicht antwortet und die neue dieselbe Kennung meldet.
- Tests: `test_native.py` löscht den Add-on-Ordner mit Wiederholungen und scheitert klar, wenn er gesperrt bleibt (ein von `--host` gestartetes `fake.exe` überlebte den beendeten Host bis zu 3 s).

## 0.3.1 – 2026-12-14

- Tray: "Poltergeist beenden" statt "Symbol ausblenden" (mit Rückfrage; beendet Aufgabe, Host und Add-ons; das Tray beendet sich nach Erfolg selbst und entfernt sein Symbol, bei einem Fehler bleibt es). Der Text sagt ehrlich: bis der PC neu gestartet oder Poltergeist im Startmenü geöffnet wird (Schnellstart: Herunterfahren ist kein Neustart). Läuft der Host nicht, steht dort "Poltergeist starten"; das Starten wartet auf den Host, versucht es mehrfach und meldet einen Fehler.
- Die Aufgabe startet zusätzlich bei jeder Anmeldung (Rückfall, falls der Systemstart bei aktivem Schnellstart nicht auslöst; nur eine Instanz).
- Setup ersetzt die exe atomar (`Poltergeist.exe.neu`, kurze Wiederholungen bei gesperrter Datei); bei einem Fehler bleibt die alte heil. Fehlt `config.json` beim Aktualisieren, gilt die zuerst gelesene Fassung.
- Host: Fehlt `config.json` bei laufendem Host, wird sie aus der letzten gültigen Fassung wiederhergestellt (gleicher Token und Geheimnis).
- Setup-Fenster: Ist dieselbe Version schon installiert und läuft, steht dort "Poltergeist 0.3.1 ist schon installiert und läuft." mit "Schließen" und "Neu installieren". Fehlt das Programm, aber nicht Daten oder Add-ons, und fehlt `config.json`, weist es auf den neuen Token und das neue Geheimnis hin.
- Startmenü-Eintrag "Poltergeist" (Setup legt ihn an, Deinstallieren entfernt ihn). Er startet bei Bedarf auch den Host. Ein zweiter Start bei laufendem Tray meldet "Poltergeist läuft schon, das Symbol ist unten rechts".
- Setup im Aktualisieren-Modus zeigt die Versionen ("Von Version 0.3.0 auf 0.3.1."). Fehlt die Config, sagt es, dass die Einstellungen fehlen (neuer Token).
- `poltergeist.log` wird ab 1 MB zu `poltergeist.log.alt` (die vorige `.alt` wird ersetzt).
- `gw2`: "Anmelden" wird höchstens zweimal geklickt (je 20 s Wartezeit); danach Ende mit `login-failed` (kein gespeichertes Passwort im Launcher), `user-active` (Maus bewegt) oder `closed` (zweimal hintereinander nicht gefunden). `user-active` gilt auch für Tastatureingaben (nicht die des Add-ons selbst oder des Entsperrens davor). Nur echte Launcher-/Spielfenster zählen (`Gw2-64.exe`, ersatzweise Titel genau "Guild Wars 2"); das Fenster wird nur nach vorn geholt, wenn es nicht schon vorn steht, und wiederholt nur, solange niemand am PC ist. Ein gescheiterter Klick endet nicht mehr als `ok` (`click-failed`). Das Launcher-Fenster wird dabei nicht mehr nach vorn geholt, solange "Anmelden" sichtbar ist. Verständlichere Beschriftungen der Wartezeiten.
- `unlock`: Ziffern und Enter werden nur getippt, solange der Eingabe-Desktop "Winlogon" ist und der Sperrbildschirm (`LogonUI.exe`) läuft (die Windows-Abfrage nutzt denselben Desktop); wurde zwischendurch von Hand entsperrt, Abbruch.

## 0.3.0 – 2026-12-14

- Einstellungsfenster (Tray → "Einstellungen…"): HA-Adresse, Add-ons ein/aus und Felder aus `settings` im Manifest; Firewall-Regel folgt der Adresse.
- Das Setup merkt sich beim Aktualisieren die HA-Adresse; bei beschädigter Config bricht es vor jeder Änderung ab, ein Fehler danach startet den alten Host wieder.
- `gw2`: Spielpfad und Wartezeiten sind einstellbar. `power`, `unlock`: Einstellungen im Fenster.
- `config.json` wird nur noch unter der Sperrdatei `config.lock` geändert (keine verlorenen Änderungen), sicher auf die Platte geschrieben.
- `/status` startet `status_command` ausgeschalteter Add-ons nicht mehr; nur eine Prozessliste je Anfrage.
- Dateiname-Suche für DLLs nur in System32, Host-DLLs werden erst bei Bedarf geladen (das Tray lädt sie nicht).
- Tests laufen auf einem unsichtbaren Desktop (`core/tests/unsichtbar.py`).

## 0.2.0 – 2026-12-13

- PIN für `unlock` lässt sich über das Tray hinterlegen und ändern ("Entsperren: PIN hinterlegen…", danach "Entsperren: PIN ändern…").
- Add-ons können einen Einrichten-Schritt mitbringen (`setup`, optional `setup_again` und `setup_file` in `addon.json`).

## 0.1.0 – 2026-12-13

- Neufassung in C++: Kern, Tray und Setup in einer exe.
- Add-ons als Zip, im laufenden Betrieb installierbar.
- Add-ons `unlock`, `power`, `powerplan`, `gw2`.
- Hinweis im Tray bei neuen Add-ons.
- Neuer Name: Poltergeist.
