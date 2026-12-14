# Änderungen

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
