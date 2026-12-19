// Eine exe, mehrere Rollen:
//   (ohne)                  im Programmordner: Tray-Symbol; überall sonst: Installationsfenster (auch mit nur "--data ORDNER", für Tests)
//   --tray [--data ORDNER]  Tray-Symbol (Entwicklung, schreibt tray.log)
//   --open [--data ORDNER]  Startmenü-Eintrag: wie ohne Argument (Tray), startet zusätzlich den Host, falls er nicht läuft (Windows-Abfrage);
//                           mit --data nur wie --tray und ohne Abfrage (Absicht im tray.log)
//   --install IP, --uninstall   (Adminrechte)
//   --host [--data ORDNER]  HTTP-Server und Add-ons, läuft als SYSTEM (Aufgabe "beim Systemstart")
//   --update-check, --update-apply ORDNER PID STARTZEIT   Hilfsprozesse des Hosts (Auto-Update, update.cpp)
//   --selftest              die neue exe prüft sich selbst (Auto-Update, vor dem Austausch), kein Fenster
//   --stop, --start         Aufgabe samt Host beenden bzw. starten (Adminrechte, aus dem Tray)
//   --add                   Dateiauswahl (ohne Adminrechte), startet dann --add-files
//   --add-files PRÜFSUMME DATEI …   kopiert die gewählten Add-ons in den Add-on-Ordner (Adminrechte)
//   --settings [--data ORDNER]  Einstellungsfenster (ohne Adminrechte; "Speichern" startet --apply)
//   --apply HEX             geänderte Einstellungen (JSON, hexadezimal) prüfen und speichern (Adminrechte)
//   --open-config           config.json im Editor öffnen (Adminrechte)
//   --setup-info ADD-ON     "ist eingerichtet" mit Knopf zum Ändern (ohne Adminrechte; der Knopf startet --setup)
//   --setup ADD-ON          Add-on einrichten und einschalten (Adminrechte)
//   --copy code|token|secret  Verbindungscode (PG1.…) bzw. Wert in die Zwischenablage (Adminrechte)
#include "app.h"
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    int n;
    wchar_t** raw = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::wstring> a(raw + 1, raw + n);
    LocalFree(raw);
    for (size_t i = 0; i + 1 < a.size(); i++)
        if (a[i] == L"--data") { set_data_dir(a[i + 1]); a.erase(a.begin() + i, a.begin() + i + 2); break; }   // "--data" allein startet das Installationsfenster (Test)
    if (a.empty()) return _wcsicmp(exe_dir().c_str(), install_dir().c_str()) ? run_setup_window() : run_tray(false);
    if (a[0] == L"--tray") return run_tray(true);
    if (a[0] == L"--open") return run_tray(data_dir_custom(), true);
    if (a[0] == L"--install" && a.size() > 1) return install(a[1]);
    if (a[0] == L"--uninstall") return uninstall();
    if (a[0] == L"--stop") return stop_app();
    if (a[0] == L"--start") return start_app();
    if (a[0] == L"--host") return run_host();
    if (a[0] == L"--update-check") return run_update_check();
    if (a[0] == L"--update-apply" && a.size() > 3) return run_update_apply(a[1], (DWORD)wcstoul(a[2].c_str(), nullptr, 10), wcstoull(a[3].c_str(), nullptr, 10));
    if (a[0] == L"--selftest") return run_selftest();
    if (a[0] == L"--settings") return run_settings();
    if (a[0] == L"--add") return add_addons_dialog();
    if (a[0] == L"--add-files") return add_files({ a.begin() + 1, a.end() });
    if (a[0] == L"--apply" && a.size() > 1) return run_apply(a[1]);
    if (a[0] == L"--open-config") { run_open_config(); return 0; }
    if (a[0] == L"--setup-info" && a.size() > 1) return run_settings(narrow(a[1]));
    if (a[0] == L"--setup" && a.size() > 1) return setup_addon(narrow(a[1]));
    if (a[0] == L"--copy" && a.size() > 1) return copy_secret(narrow(a[1]));
    return 1;
}
