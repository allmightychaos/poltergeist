"""
Einstiegspunkt des gw2-Add-ons (gw2.exe) für den nativen Kern:  gw2.exe start|diag|check

Läuft in der Sitzung des Benutzers. Einstellungen kommen als Umgebungsvariablen SET_<NAME>, das Log ist SET_LOG_FILE.
"""
import os
import sys
import time

from poltergeist_gw2 import DEFAULTS, PLUGIN


def settings(env):
    cfg = dict(DEFAULTS)
    for key, default in DEFAULTS.items():
        value = env.get("SET_" + key.upper())
        if value is not None:
            cfg[key] = value == "true" if isinstance(default, bool) else type(default)(value)
    return cfg


class Ctx:
    def __init__(self, entry, env):
        self.entry, self.file, self.cfg = entry, env.get("SET_LOG_FILE"), settings(env)

    def log(self, msg):
        if self.file:
            with open(self.file, "a", encoding="utf-8") as f:
                f.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')}  [gw2:{self.entry}] {msg}\n")


def main():
    entry = sys.argv[1] if len(sys.argv) == 2 else ""
    if entry not in PLUGIN["children"]:
        return 2
    ctx = Ctx(entry, os.environ)
    try:
        return 0 if PLUGIN["children"][entry](ctx) else 1
    except Exception as e:  # noqa: BLE001
        ctx.log(f"FEHLER: {e!r}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
