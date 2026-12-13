# powerplan – Windows-Energieplan umschalten (Plugin für Poltergeist)

**Status:** Nativ in C++ (`native/`). Umschalten mit der Python-Fassung vom Nutzer bestätigt (2026-12-13); nativ bisher nur Pläne gelesen
und den bereits aktiven Plan gesetzt. In HA noch nicht getestet.

- `POST /powerplan/set` mit `{"plan": "high"}` → `200 {"status": "ok", "active": "high"}`, unbekannter Plan → `400` mit der Liste.
- `GET /status` → `plugins.powerplan`: `active` und `plans` (`id`, `name`).

Kurznamen: `high` (Höchstleistung), `balanced` (Ausbalanciert), `saver` (Energiesparmodus). Eigene Pläne über ihre GUID.
Einzige Einstellung: `enabled` (Standard `true`).

## Home Assistant (in HA noch nicht getestet)

Auswahl mit Anzeige des aktiven Plans:

```yaml
rest_command:
  poltergeist_powerplan:
    url: "http://192.168.1.20:8766/powerplan/set"
    method: post
    headers:
      X-Token: !secret poltergeist_token
    content_type: "application/json"
    payload: '{"plan": "{{ plan }}"}'

rest:
  - resource: "http://192.168.1.20:8766/status"
    headers:
      X-Token: !secret poltergeist_token
    scan_interval: 30
    sensor:
      - name: PC Energieplan
        unique_id: poltergeist_powerplan_active
        value_template: "{{ value_json.plugins.powerplan.active }}"

template:
  - select:
      - name: PC Energieplan Auswahl
        unique_id: poltergeist_powerplan_select
        state: "{{ states('sensor.pc_energieplan') }}"
        availability: "{{ has_value('sensor.pc_energieplan') }}"
        options: "{{ ['high', 'balanced', 'saver'] }}"
        select_option:
          - action: rest_command.poltergeist_powerplan
            data:
              plan: "{{ option }}"
          - action: homeassistant.update_entity
            target:
              entity_id: sensor.pc_energieplan
```

Bauen: `build-addon.ps1`, Ergebnis ist eine Zip-Datei zum Hinzufügen über das Tray.
