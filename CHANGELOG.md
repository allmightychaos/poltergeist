# Änderungen

## 0.3.1 – 2026-12-14

- Tray: "Poltergeist beenden" statt "Symbol ausblenden" (mit Rückfrage; beendet Aufgabe, Host, Add-ons und Tray, mit Windows startet alles wieder). Läuft der Host nicht, steht dort "Poltergeist starten".
- Startmenü-Eintrag "Poltergeist" (Setup legt ihn an, Deinstallieren entfernt ihn). Er startet bei Bedarf auch den Host. Ein zweiter Start bei laufendem Tray meldet "Poltergeist läuft schon, das Symbol ist unten rechts".
- Setup im Aktualisieren-Modus zeigt die Versionen ("Von Version 0.3.0 auf 0.3.1."). Fehlt die Config, sagt es, dass die Einstellungen fehlen (neuer Token).
- `poltergeist.log` wird ab 1 MB zu `poltergeist.log.alt` (die vorige `.alt` wird ersetzt).
- `gw2`: "Anmelden" wird höchstens zweimal geklickt (je 20 s Wartezeit); danach Ende mit `login-failed` (kein gespeichertes Passwort im Launcher), `user-active` (Maus bewegt) oder `closed`. Das Launcher-Fenster wird dabei nicht mehr nach vorn geholt, solange "Anmelden" sichtbar ist. Verständlichere Beschriftungen der Wartezeiten.
- `unlock`: Ziffern und Enter werden nur getippt, solange der Eingabe-Desktop "Winlogon" ist; wurde zwischendurch von Hand entsperrt, Abbruch.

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
