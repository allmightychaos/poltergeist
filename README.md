# Poltergeist (vorher Poltergeist)

Home-Assistant-Brücke für einen Windows-PC. Ziel-Ablauf, ausgelöst durch **einen** Button in HA:

```
HA-Button → PC startet (WoL oder Strom) → Windows entsperren (PIN) → Guild Wars 2 starten (Anmelden/Spielen klicken)
```

Der PC ist im Normalfall gesperrt. Entsperrt wird nur auf HA-Befehl, nicht bei jedem Start (kein Autologon).

## Ordner (jeder wird später ein eigenes Repo)

| Ordner | Künftiges Repo | Rolle | Läuft als | Status |
|---|---|---|---|---|
| [`core/`](core/) | `poltergeist` | Hauptprogramm: HTTP-API, Auth, Config, Tray, Plugin-Lader | SYSTEM (`--system`) + Benutzer (`--tray`) | nur Spezifikation |
| [`unlock/`](unlock/) | `poltergeist-unlock` | Plugin: PIN auf den Sperrbildschirm tippen | SYSTEM, schon vor dem Login | PoC bewiesen, Agent offen |
| [`gw2/`](gw2/) | `poltergeist-gw2` | Plugin: GW2-Launcher per Bilderkennung klicken | Benutzersitzung | funktioniert (eigenständige exe) |
| [`power/`](power/) | `poltergeist-power` | Plugin: Herunterfahren, Energiesparmodus, Abmelden | SYSTEM, Abmelden in der Benutzersitzung | gebaut, PC-Test offen |
| [`powerplan/`](powerplan/) | `poltergeist-powerplan` | Plugin: Energieplan umschalten und melden | SYSTEM | gebaut, PC-Test offen |

## Lesereihenfolge

2. [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) – Zielbild, Entscheidungen, offene Fragen
3. [`docs/ENVIRONMENT.md`](docs/ENVIRONMENT.md) – Fakten zum Entwicklungs-PC (privat, vor Veröffentlichung entfernen)
4. `TASKS.md` im jeweiligen Ordner – nächste Schritte als `Schritt → Prüfung`
5. [`docs/SPLIT-INTO-REPOS.md`](docs/SPLIT-INTO-REPOS.md) – wie aus den Ordnern eigene Repos werden

