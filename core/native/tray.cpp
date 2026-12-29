// Tray-Symbol (läuft als normaler Benutzer). Fenster und Dateidialog laufen in einem kurzen zweiten Aufruf dieser exe
// (damit das Tray klein bleibt), ohne Adminrechte; die Windows-Abfrage kommt erst, wenn etwas geändert wird.
#include "app.h"
#include "ui.h"
#include "ui/flyout.h"
#include <commdlg.h>
#include <imm.h>
#include <shellapi.h>
#include <algorithm>
#include <ctime>
#include <map>
#include <set>
#include <thread>

enum { WM_TRAY = WM_APP + 1, WM_SETUP_DONE, WM_RUNNING, WM_STOP_DONE, WM_COPY_DONE, ID_STATE = 1, ID_ADD, ID_FOLDER, ID_CODE, ID_TOKEN, ID_SECRET, ID_SETTINGS, ID_EXIT, ID_START, ID_UPD_INSTALL, ID_UPD_CHECK, ID_YAML, ID_SETUP = 100 };
static UINT g_taskbar_created;
static NOTIFYICONDATAW g_icon = { sizeof g_icon };

bool host_running() {
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\" APP_NAME L".Host");
    if (h) CloseHandle(h);
    return h || GetLastError() == ERROR_ACCESS_DENIED;   // gehört SYSTEM: "Zugriff verweigert" heißt, er ist da
}

static void elevated(HWND w, const wchar_t* file, const std::wstring& args) {
    ShellExecuteW(w, L"runas", file, args.c_str(), nullptr, SW_SHOWNORMAL);
}

// Fenster bzw. Dateidialog ohne Adminrechte
static void open_self(HWND w, std::wstring args) {
    if (data_dir_custom()) args += L" --data \"" + data_dir() + L"\"";
    ShellExecuteW(w, L"open", exe_path().c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
}

// Laut Host schon eingerichtet? Nur dann erst das kleine Fenster ohne Adminrechte, sonst gleich das Einrichten.
static bool configured(const Addon& a) {
    std::string text;
    Json j;
    if (a.manifest.str("setup_again").empty() || a.manifest.str("setup_file").empty()
        || !read_file(data_dir() + L"\\public\\settings.json", text) || !Json::parse(text, j)) return false;
    const Json *p = j.find("plugins"), *s = p ? p->find(a.name) : nullptr, *todo = s ? s->find("todo") : nullptr;
    return todo && todo->type == Json::Bool && !todo->b;
}

static void notify(const wchar_t* title, const std::wstring& text, DWORD kind) {
    NOTIFYICONDATAW n = g_icon;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = kind;
    wcsncpy_s(n.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
    log(narrow(std::wstring(title) + L": " + text));   // nur in der Entwicklung, sonst hat das Tray kein Log
}

// Einrichten mit Adminrechten (bzw. erst das Fenster "ist eingerichtet") starten und das Ergebnis melden, ohne das Tray solange zu blockieren
static void start_setup(HWND w, const Addon& a) {
    bool info = configured(a);
    std::wstring self = exe_path(), args = (info ? L"--setup-info " : L"--setup ") + widen(a.name);
    if (info && data_dir_custom()) args += L" --data \"" + data_dir() + L"\"";
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.hwnd = w;
    x.lpVerb = info ? L"open" : L"runas";
    x.lpFile = self.c_str();
    x.lpParameters = args.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) || !x.hProcess) return;   // Windows-Abfrage abgelehnt
    auto title = new std::wstring(mtext(a.manifest, "title", a.name));
    std::thread([w, title, h = x.hProcess] {
        DWORD code = 1;
        WaitForSingleObject(h, INFINITE);
        GetExitCodeProcess(h, &code);
        CloseHandle(h);
        if (!PostMessageW(w, WM_SETUP_DONE, code, (LPARAM)title)) delete title;
    }).detach();
}

// "--stop" mit Adminrechten starten. Meldet es Erfolg (WM_STOP_DONE, wp = 0), beendet sich das Tray sauber; sonst bleibt es.
static void start_stop(HWND w) {
    std::wstring self = exe_path();
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.hwnd = w;
    x.lpVerb = L"runas";
    x.lpFile = self.c_str();
    x.lpParameters = L"--stop";
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) || !x.hProcess) return;   // Windows-Abfrage abgelehnt: alles bleibt
    std::thread([w, h = x.hProcess] {
        DWORD code = 1;
        WaitForSingleObject(h, INFINITE);
        GetExitCodeProcess(h, &code);
        CloseHandle(h);
        PostMessageW(w, WM_STOP_DONE, code, 0);
    }).detach();
}

// "--copy code" mit Adminrechten starten; bei Erfolg (WM_COPY_DONE, wp = 0) sagt das Tray, wohin der Code gehört (den Code selbst zeigt es nie), sonst meldet es den Fehler
static void start_copy_code(HWND w) {
    std::wstring self = exe_path();
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.hwnd = w;
    x.lpVerb = L"runas";
    x.lpFile = self.c_str();
    x.lpParameters = L"--copy code";
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) || !x.hProcess) return;   // Windows-Abfrage abgelehnt
    std::thread([w, h = x.hProcess] {
        DWORD code = 1;
        WaitForSingleObject(h, INFINITE);
        GetExitCodeProcess(h, &code);
        CloseHandle(h);
        PostMessageW(w, WM_COPY_DONE, code, 0);
    }).detach();
}

// Das Tray läuft ohne Adminrechte und darf den Datenordner evtl. nicht lesen: Windows antwortet bei einer vorhandenen
// Datei "Zugriff verweigert", bei einer fehlenden "nicht gefunden" (an diesem PC geprüft).
static bool exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() == ERROR_ACCESS_DENIED;
}

// Beschriftung des Einrichten-Eintrags: "setup_again", sobald die Datei da ist, die das Einrichten anlegt
// (ihr Pfad steht in den "defaults" des Add-ons, denn die Einstellungsdatei kann das Tray nicht lesen)
static std::wstring setup_label(const Json& manifest) {
    std::string again = manifest.str("setup_again"), key = manifest.str("setup_file");
    auto defaults = manifest.find("defaults");
    std::string path = defaults ? defaults->str(key) : "";
    if (!again.empty() && !key.empty() && !path.empty() && exists(widen(path))) return mtext(manifest, "setup_again");
    return mtext(manifest, "setup");
}

// ---------------------------------------------------------------- Updates: Anzeige und Anfragen an den Host
// Das Tray darf den Datenordner nicht lesen, nur public\update.json (schreibt der Host). Anfragen gehen über benannte Ereignisse
// (Rechte: angemeldete Benutzer dürfen sie nur setzen); der Host prüft alles selbst und installiert nur das geprüfte Update.
struct Upd { bool avail = false; std::string installed, latest, state, error, rver, rstate, rmsg; long long checked = 0, rtime = 0; bool has_result = false; };
static Upd g_upd;
static bool g_upd_ok = false;
static std::string g_notified;          // Version, für die schon eine Meldung kam
static long long g_manual = 0, g_seen_result = 0;   // Zeit der Anfrage "Nach Updates suchen" / Zeit des letzten gezeigten Ergebnisses
static HANDLE g_uwatch = INVALID_HANDLE_VALUE;
static std::wstring g_exe;              // der Pfad, aus dem wir gestartet wurden (nach einem Update steht dort die neue exe)
static WIN32_FILE_ATTRIBUTE_DATA g_exe_attr;
static const wchar_t NOTIFIED_KEY[] = L"Software\\Poltergeist";

static std::string notified_load() {
    if (data_dir_custom()) return "";   // Entwicklung und Tests: nichts in die Registry
    char v[64] = "";
    DWORD n = sizeof v - 1, type;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Poltergeist", "UpdateNotified", RRF_RT_REG_SZ, &type, v, &n)) return "";
    return v;
}
static void notified_save(const std::string& v) {
    if (data_dir_custom()) return;
    RegSetKeyValueA(HKEY_CURRENT_USER, "Software\\Poltergeist", "UpdateNotified", REG_SZ, v.c_str(), (DWORD)v.size() + 1);
}

static bool read_update() {
    std::string text;
    Json j;
    if (!read_file(data_dir() + L"\\public\\update.json", text) || !Json::parse(text, j) || j.type != Json::Obj) return g_upd_ok = false;
    Upd u;
    u.avail = j.flag("available", false);
    u.installed = j.str("installed");
    u.latest = j.str("latest");
    u.state = j.str("state");
    u.error = j.str("error");
    u.checked = j.num("checked", 0);
    if (auto r = j.find("result"); r && r->type == Json::Obj) {
        u.has_result = true;
        u.rver = r->str("version");
        u.rstate = r->str("state");
        u.rmsg = r->str("message");
        u.rtime = r->num("time", 0);
    }
    g_upd = u;
    return g_upd_ok = true;
}

static std::wstring reason(const std::string& m) {
    if (m == "signature") return T(L"Signatur ungültig", L"invalid signature");
    if (m == "hash") return T(L"Prüfsumme falsch", L"checksum mismatch");
    if (m == "download" || m == "size" || m == "network") return T(L"Download fehlgeschlagen", L"download failed");
    if (m == "busy") return T(L"es läuft gerade eine Aktion oder ein Update", L"an action or an update is running");
    if (m == "no_update") return T(L"kein Update bekannt", L"no update known");
    if (m == "rate_limited") return T(L"zu schnell hintereinander", L"too many attempts in a row");
    if (m == "version") return T(L"Version nicht höher", L"version not higher");
    if (m == "selftest") return T(L"Selbsttest der neuen Version fehlgeschlagen", L"self-test of the new version failed");
    if (m == "interrupted") return T(L"unterbrochen", L"interrupted");
    if (m == "host" || m == "swap") return T(L"Austausch nicht möglich", L"couldn\u2019t replace the files");
    return widen(m);
}

// Anfrage an den Host (Ereignis setzen). false: Host läuft nicht oder die Rechte fehlen.
static bool signal_host(const wchar_t* base) {
    std::wstring name = std::wstring(L"Global\\Poltergeist.") + base + (data_dir_custom() ? L"." + std::to_wstring(data_tag()) : L"");
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str());
    if (!h) return false;
    bool ok = SetEvent(h) != 0;
    CloseHandle(h);
    return ok;
}

static void check_update(bool first) {
    if (!read_update()) return;
    long long now = (long long)time(nullptr);
    std::wstring latest = widen(g_upd.latest);
    bool manual = g_manual && g_upd.checked >= g_manual;
    if (g_upd.avail && (manual || g_upd.latest != g_notified)) {
        g_notified = g_upd.latest;
        notified_save(g_notified);
        notify(T(L"Update verfügbar", L"Update available"), T((L"Poltergeist " + latest + L" ist verfügbar. Installieren: Tray-Menü, Update installieren.").c_str(),
                                                              (L"Poltergeist " + latest + L" is available. Install it from the tray menu.").c_str()), NIIF_INFO);
    } else if (manual) {
        if (g_upd.error.empty() || g_upd.error == "assets" ) notify(APP_NAME, T((L"Kein Update. Poltergeist " + widen(g_upd.installed) + L" ist aktuell.").c_str(),
                                                                              (L"No update. Poltergeist " + widen(g_upd.installed) + L" is up to date.").c_str()), NIIF_INFO);
        else notify(APP_NAME, T(L"Die Suche nach Updates ist fehlgeschlagen.", L"Checking for updates failed."), NIIF_WARNING);
    }
    if (manual) g_manual = 0;
    if (g_upd.has_result && g_upd.rtime != g_seen_result && (!first || now - g_upd.rtime < 600)) {
        std::wstring v = widen(g_upd.rver);
        if (g_upd.rstate == "ok") notify(APP_NAME, T((L"Poltergeist wurde auf " + v + L" aktualisiert.").c_str(), (L"Poltergeist was updated to " + v + L".").c_str()), NIIF_INFO);
        else if (g_upd.rstate == "rolled_back") notify(APP_NAME, T(L"Update zurückgenommen: Die neue Version startete nicht, die alte läuft wieder.",
                                                                 L"Update rolled back: the new version did not start, the old one is running again."), NIIF_ERROR);
        else if (g_upd.rmsg == "rollback_failed") notify(APP_NAME, T(L"Update fehlgeschlagen, und die alte Version ließ sich nicht vollständig zurückstellen. Anleitung: README, Abschnitt Updates.",
                                                                  L"Update failed and the old version could not be fully restored. See the README, section Updates."), NIIF_ERROR);
        else notify(APP_NAME, T((L"Update fehlgeschlagen (" + reason(g_upd.rmsg) + L"). Die installierte Version bleibt.").c_str(),
                               (L"Update failed (" + reason(g_upd.rmsg) + L"). The installed version stays.").c_str()), NIIF_ERROR);
    }
    if (g_upd.has_result) g_seen_result = g_upd.rtime;
}

static void open_uwatch() {
    if (g_uwatch != INVALID_HANDLE_VALUE) return;
    g_uwatch = FindFirstChangeNotificationW((data_dir() + L"\\public").c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    if (g_uwatch != INVALID_HANDLE_VALUE) check_update(true);
}
// public\ legt der Host erst beim Start an, und der Datenordner ist für Benutzer nicht lesbar (also nicht zu beobachten). Fehlt der Ordner beim Start des Trays,
// wird es ohne Timer wieder versucht, sobald etwas geschieht: Menü geöffnet, Änderung im Add-on- oder Programmordner, erfolgreiche Anfrage an den Host.
static void CALLBACK upd_settled(HWND w, UINT, UINT_PTR id, DWORD) { KillTimer(w, id); check_update(false); }

// Hat sich die exe ersetzt (Update), startet sich das Tray mit derselben Befehlszeile neu
static void CALLBACK exe_changed(HWND w, UINT, UINT_PTR id, DWORD) {
    KillTimer(w, id);
    WIN32_FILE_ATTRIBUTE_DATA now = {};
    if (!GetFileAttributesExW(g_exe.c_str(), GetFileExInfoStandard, &now)) return;
    if (now.nFileSizeLow == g_exe_attr.nFileSizeLow && !CompareFileTime(&now.ftLastWriteTime, &g_exe_attr.ftLastWriteTime)) return;
    log("Programm hat sich geändert, das Tray startet neu");
    SetEnvironmentVariableW(L"POLTERGEIST_RESTARTED", L"1");
    std::wstring cmd = GetCommandLineW();
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(g_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DestroyWindow(w);   // entfernt das Symbol; das neue Tray wartet auf unseren Mutex
    }
}

// Steht der Mauszeiger auf unserem Symbol? (POLTERGEIST_ON_ICON stellt das in Tests nach, nur mit --data)
static bool on_icon(HWND w) {
    if (data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_ON_ICON", nullptr, 0)) return true;
    DPI_AWARENESS_CONTEXT before = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   // beide in echten Pixeln
    NOTIFYICONIDENTIFIER icon = { sizeof icon, w, 1 };
    RECT r;
    POINT p;
    bool on = Shell_NotifyIconGetRect(&icon, &r) == S_OK && GetCursorPos(&p) && PtInRect(&r, p);
    SetThreadDpiAwarenessContext(before);
    return on;
}

// Ein Klick aufs Symbol bei offenem Menü soll es nur schließen. Meist nimmt ihm schon das Drücken der Taste den Fokus,
// und das Loslassen (unsere Meldung) käme danach als neuer Klick an: diesen einen schlucken wir.
static ULONGLONG g_swallow_until = 0;
static bool g_click_used = false;   // die Meldung kam noch, während das Menü offen war

static void show_menu(HWND w) {
    ULONGLONG until = g_swallow_until;
    g_swallow_until = 0;
    if (GetTickCount64() < until) return;
    bool icon = on_icon(w);
    if (ui::flyout_open(icon)) { g_click_used |= icon; return; }
    open_uwatch();   // falls der Host inzwischen gestartet ist
    ui::Menu m;
    bool running = m.running = host_running();
    m.status = running ? T(APP_NAME L" läuft", APP_NAME L" is running") : T(APP_NAME L" läuft nicht", APP_NAME L" is not running");
    m.version = widen(APP_VERSION);
    auto item = [](std::vector<ui::Item>& to, int id, const wchar_t* icon, const std::wstring& text) -> ui::Item& {
        ui::Item i;
        i.id = id;
        i.icon = icon;
        i.text = text;
        to.push_back(i);
        return to.back();
    };
    auto separator = [&] { item(m.items, 0, L"", L"").separator = true; };
    auto addons = scan_addons();
    if (addons.empty()) {
        auto& none = item(m.items, ID_STATE, L"", T(L"Keine Add-ons installiert", L"No add-ons installed"));
        none.enabled = false;
        none.muted = true;
    }
    for (size_t i = 0; i < addons.size(); i++) {
        std::wstring setup = setup_label(addons[i].manifest);
        auto& row = item(m.items, setup.empty() ? ID_STATE : ID_SETUP + (int)i, addon_icon(addons[i].name), mtext(addons[i].manifest, "title", addons[i].name));
        row.right = setup;
        row.enabled = !setup.empty();
        row.muted = true;
    }
    separator();
    if (running && g_upd_ok && g_upd.state == "installing") item(m.items, ID_STATE, ui::sym::DOWNLOAD, T(L"Update wird installiert…", L"Installing update…")).enabled = false;
    else if (running && g_upd_ok && g_upd.avail) item(m.items, ID_UPD_INSTALL, ui::sym::DOWNLOAD, T((L"Update auf " + widen(g_upd.latest) + L" installieren").c_str(), (L"Install update to " + widen(g_upd.latest)).c_str()));
    item(m.items, ID_UPD_CHECK, ui::sym::UPDATE, T(L"Nach Updates suchen", L"Check for updates")).enabled = running;
    separator();
    item(m.items, ID_ADD, ui::sym::ADD, T(L"Add-on hinzufügen…", L"Add add-on…"));
    item(m.items, ID_FOLDER, ui::sym::FOLDER, T(L"Add-on-Ordner öffnen", L"Open add-on folder"));
    separator();
    item(m.items, ID_CODE, ui::sym::COPY, T(L"Verbindungscode kopieren", L"Copy connection code"));
    auto& yaml = item(m.items, ID_YAML, ui::sym::CODE, T(L"Für YAML", L"For YAML"));
    item(yaml.sub, ID_TOKEN, ui::sym::COPY, T(L"Token kopieren", L"Copy token"));
    item(yaml.sub, ID_SECRET, ui::sym::COPY, T(L"Geheimnis kopieren", L"Copy secret"));
    item(m.items, ID_SETTINGS, ui::sym::SETTINGS, T(L"Einstellungen…", L"Settings…"));
    separator();
    item(m.items, running ? ID_EXIT : ID_START, ui::sym::POWER, running ? T(APP_NAME L" beenden", L"Quit " APP_NAME) : T(APP_NAME L" starten", L"Start " APP_NAME));
    // Tests: Mausposition und Arbeitsbereich vorgeben ("x,y" oder "x,y,links,oben,rechts,unten"), nur mit --data
    POINT at;
    RECT work;
    wchar_t v[80] = L"";
    int got = 0;
    if (data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_MENU_AT", v, 80))
        got = swscanf_s(v, L"%ld,%ld,%ld,%ld,%ld,%ld", &at.x, &at.y, &work.left, &work.top, &work.right, &work.bottom);
    bool away = false;
    g_click_used = false;
    UINT id = ui::flyout(w, m, dark_mode(), away, got >= 2 ? &at : nullptr, got == 6 ? &work : nullptr);
    if (away && !g_click_used && on_icon(w)) g_swallow_until = GetTickCount64() + 1000;
    switch (id) {
    case ID_ADD: open_self(w, L"--add"); break;
    case ID_FOLDER: ShellExecuteW(w, L"explore", addons_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case ID_CODE: start_copy_code(w); break;
    case ID_TOKEN: elevated(w, exe_path().c_str(), L"--copy token"); break;
    case ID_SECRET: elevated(w, exe_path().c_str(), L"--copy secret"); break;
    case ID_SETTINGS: open_self(w, L"--settings"); break;
    case ID_EXIT:
        if (MessageBoxW(w, T(APP_NAME L" beenden?\n\nHome Assistant erreicht diesen PC dann nicht mehr, bis du den PC neu startest oder " APP_NAME L" im Startmenü öffnest.",
                             L"Quit " APP_NAME L"?\n\nHome Assistant will no longer be able to reach this PC until you restart the PC or open " APP_NAME L" from the Start menu."),
                        APP_NAME, MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES) start_stop(w);
        break;
    case ID_UPD_INSTALL:
        open_uwatch();
        if (signal_host(L"UpdateInstall")) notify(APP_NAME, T(L"Das Update wird installiert. Das dauert etwa eine Minute.", L"Installing the update. This takes about a minute."), NIIF_INFO);
        else notify(APP_NAME, T(L"Das Update konnte nicht angefordert werden.", L"Couldn\u2019t request the update."), NIIF_ERROR);
        break;
    case ID_UPD_CHECK:
        g_manual = (long long)time(nullptr);
        if (!signal_host(L"UpdateCheck")) { g_manual = 0; notify(APP_NAME, T(L"Die Suche nach Updates konnte nicht gestartet werden.", L"Couldn\u2019t start checking for updates."), NIIF_ERROR); }
        else open_uwatch();   // der Host läuft, also gibt es public
        break;
    case ID_START: elevated(w, exe_path().c_str(), L"--start"); break;
    default: if (id >= ID_SETUP) start_setup(w, addons[id - ID_SETUP]);
    }
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == g_taskbar_created && m) { Shell_NotifyIconW(NIM_ADD, &g_icon); return 0; }   // Explorer neu gestartet
    switch (m) {
    case WM_TRAY:
        if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP) show_menu(w);
        return 0;
    case WM_RUNNING:   // ein zweiter Start (z. B. aus dem Startmenü) meldet sich
        notify(APP_NAME, T(L"Poltergeist läuft schon, das Symbol ist unten rechts", L"Poltergeist is already running. Its icon is in the notification area."), NIIF_INFO);
        return 0;
    case WM_STOP_DONE:
        if (!wp) DestroyWindow(w);   // entfernt das Symbol und beendet das Tray
        else notify(APP_NAME, T(L"Konnte nicht beendet werden", L"Couldn\u2019t quit"), NIIF_ERROR);
        return 0;
    case WM_COPY_DONE:
        if (!wp) notify(APP_NAME, T(L"Verbindungscode kopiert. Füge ihn in Home Assistant ein: Integration Poltergeist, PC hinzufügen.", L"Connection code copied. Paste it into Home Assistant: Poltergeist integration, add PC."), NIIF_INFO);
        else notify(APP_NAME, T(L"Der Verbindungscode konnte nicht kopiert werden", L"Couldn\u2019t copy the connection code"), NIIF_ERROR);
        return 0;
    case WM_SETUP_DONE: {   // 0 = eingerichtet, 1 = abgebrochen, sonst Fehler
        auto title = (std::wstring*)lp;
        if (!wp) notify(title->c_str(), T(L"Eingerichtet und eingeschaltet", L"Set up and turned on"), NIIF_INFO);
        else if (wp != 1) notify(title->c_str(), T(L"Konnte nicht eingerichtet werden", L"Couldn\u2019t be set up"), NIIF_ERROR);
        delete title;
        return 0;
    }
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_icon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---------------------------------------------------------------- Start eines angezeigten Programms
// Windows meldet jeden Wechsel des Vordergrundfensters. Gehört es zu einem Programm aus dem "status" eines Add-ons, prüft der Host selbst nach.
// Namen und Titel anderer Fenster werden weder geloggt noch gespeichert.
static std::vector<std::wstring> g_status;   // diese Programme (check_addons füllt die Liste)
static void CALLBACK foreground(HWINEVENTHOOK, DWORD, HWND w, LONG, LONG, DWORD, DWORD) {
    static DWORD hit = 0;   // zuletzt gemeldeter Prozess
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid || pid == hit) return;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return;
    wchar_t path[1024];
    DWORD n = 1024;
    bool ok = QueryFullProcessImageNameW(h, 0, path, &n) != 0;
    CloseHandle(h);
    if (!ok) return;
    const wchar_t *slash = wcsrchr(path, L'\\'), *name = slash ? slash + 1 : path;
    for (auto& exe : g_status)
        if (!_wcsicmp(name, exe.c_str())) { if (signal_host(L"Changed")) hit = pid; return; }
}

// ---------------------------------------------------------------- Hinweis, wenn Add-ons dazugekommen sind
static std::map<std::string, ULONGLONG> g_known;   // Add-on -> Kennung seines Ordners (neu nach jeder Installation)
static std::set<std::wstring> g_bad;               // abgelehnte Zip-Dateien, die schon gemeldet sind
static int g_waits = 0;

static ULONGLONG folder_id(const std::wstring& dir) {   // die Erstellzeit taugt nicht: Windows übernimmt sie beim Ersetzen
    HANDLE h = CreateFileW(dir.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    BY_HANDLE_FILE_INFORMATION i = {};
    if (h == INVALID_HANDLE_VALUE) return 0;
    GetFileInformationByHandle(h, &i);
    CloseHandle(h);
    return (ULONGLONG)i.nFileIndexHigh << 32 | i.nFileIndexLow;
}

static std::set<std::wstring> files(const wchar_t* pattern) {
    std::set<std::wstring> out;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((addons_dir() + L"\\" + pattern).c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return out;
    do out.insert(f.cFileName); while (FindNextFileW(h, &f));
    FindClose(h);
    return out;
}

static std::wstring join(const std::vector<std::wstring>& v) {
    std::wstring s;
    for (auto& x : v) s += (s.empty() ? L"" : L", ") + x;
    return s;
}

// Vergleicht den Ordner mit dem letzten Stand. Beim ersten Aufruf wird nur gemerkt.
static void check_addons(bool first) {
    std::map<std::string, ULONGLONG> now;
    std::vector<std::wstring> added, updated, bad;
    g_status.clear();
    for (auto& a : scan_addons()) {
        if (auto st = a.manifest.find("status"))
            for (auto& s : st->a) g_status.push_back(widen(s.str("process")));
        ULONGLONG id = now[a.name] = folder_id(a.dir);
        auto old = g_known.find(a.name);
        if (old == g_known.end()) added.push_back(mtext(a.manifest, "title", a.name));
        else if (old->second != id) updated.push_back(mtext(a.manifest, "title", a.name));
    }
    auto rejected = files(L"*.zip.ungueltig");
    for (auto& f : rejected) if (!g_bad.count(f)) bad.push_back(f.substr(0, f.size() - 10));
    g_known = now;
    g_bad = rejected;
    if (first) return;
    std::wstring text = join(added);
    if (!updated.empty()) text += (text.empty() ? L"" : T(L"\nAktualisiert: ", L"\nUpdated: ")) + join(updated);
    if (!bad.empty()) notify(T(L"Kein gültiges Add-on", L"Not a valid add-on"), join(bad), NIIF_WARNING);
    else if (!text.empty()) notify(added.empty() ? T(L"Add-ons aktualisiert", updated.size() == 1 ? L"Add-on updated" : L"Add-ons updated")
                                : T(L"Add-ons hinzugefügt", added.size() == 1 ? L"Add-on added" : L"Add-ons added"), text, NIIF_INFO);
}

static void CALLBACK settled(HWND w, UINT, UINT_PTR id, DWORD) {   // kurz nach der letzten Änderung
    if (!files(L"*.zip").empty() && ++g_waits < 60) return;         // es wird noch ausgepackt: in 1,5 s wieder
    KillTimer(w, id);
    g_waits = 0;
    check_addons(false);
}

// Aus dem Startmenü ("--open"): läuft der Host nicht (z. B. nach "Poltergeist beenden"), wird er gestartet (Windows-Abfrage).
// Mit --data (Test) nie: dort steht nur die Absicht im tray.log.
static void open_starts_host(bool dev) {
    if (host_running()) return;
    if (dev) log("--open: Host läuft nicht -> startet --start (erhöht)");
    else elevated(nullptr, exe_path().c_str(), L"--start");
}

int run_tray(bool dev, bool open) {
    std::wstring tag = dev ? L"." + std::to_wstring(data_tag()) : L"";   // Entwicklung: je Datenordner ein Tray, das echte bleibt unberührt
    if (dev) log_to(data_dir() + L"\\tray.log");
    HANDLE mx = CreateMutexW(nullptr, FALSE, (L"Local\\" APP_NAME L".Tray" + tag).c_str());
    bool exists = GetLastError() == ERROR_ALREADY_EXISTS;
    if (exists && GetEnvironmentVariableW(L"POLTERGEIST_RESTARTED", nullptr, 0)) {   // Neustart nach einem Update: das alte Tray beendet sich gerade
        for (int i = 0; i < 50 && exists; i++) {
            CloseHandle(mx);
            Sleep(200);
            mx = CreateMutexW(nullptr, FALSE, (L"Local\\" APP_NAME L".Tray" + tag).c_str());
            exists = GetLastError() == ERROR_ALREADY_EXISTS;
        }
    }
    SetEnvironmentVariableW(L"POLTERGEIST_RESTARTED", nullptr);
    if (exists) {   // läuft schon: dort Bescheid geben, statt wortlos zu enden
        for (int i = 0; i < 20; i++) {
            if (HWND other = FindWindowW(APP_NAME L".Tray", (APP_NAME + tag).c_str())) { PostMessageW(other, WM_RUNNING, 0, 0); break; }
            Sleep(100);
        }
        if (open) open_starts_host(dev);
        return 0;
    }
    // Das Tray hat keine Texteingaben. Ohne diese Zeile lädt Windows beim ersten Fokus im Menü die Eingabemethoden nach (gemessen: +3,3 MB, bis das Tray endet).
    ImmDisableIME(0);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.lpszClassName = APP_NAME L".Tray";
    RegisterClassW(&c);
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    HWND w = CreateWindowW(c.lpszClassName, (APP_NAME + tag).c_str(), 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_icon.hWnd = w;
    g_icon.uID = 1;
    g_icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_icon.uCallbackMessage = WM_TRAY;
    g_icon.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy_s(g_icon.szTip, APP_NAME);
    Shell_NotifyIconW(NIM_ADD, &g_icon);   // falls die Taskleiste noch nicht da ist, meldet sie sich per TaskbarCreated
    // Windows weckt uns bei Änderungen im Add-on-Ordner, bis dahin schläft der Prozess
    HANDLE watch = FindFirstChangeNotificationW(addons_dir().c_str(), FALSE, FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_FILE_NAME);
    DWORD handles = watch != INVALID_HANDLE_VALUE;
    check_addons(true);
    g_notified = notified_load();
    g_exe = exe_path();
    GetFileAttributesExW(g_exe.c_str(), GetFileExInfoStandard, &g_exe_attr);
    HANDLE ewatch = FindFirstChangeNotificationW(exe_dir().c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    open_uwatch();
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, foreground, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (open) open_starts_host(dev);
    for (;;) {
        HANDLE hs[3];
        int which[3];
        DWORD n = 0;
        if (handles) { hs[n] = watch; which[n++] = 0; }
        if (g_uwatch != INVALID_HANDLE_VALUE) { hs[n] = g_uwatch; which[n++] = 1; }
        if (ewatch != INVALID_HANDLE_VALUE) { hs[n] = ewatch; which[n++] = 2; }
        DWORD r = MsgWaitForMultipleObjectsEx(n, hs, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r < n) {
            if (which[r] == 0) {
                open_uwatch();
                SetTimer(w, 1, 1500, settled);
                if (!FindNextChangeNotification(watch)) handles = 0;
            } else if (which[r] == 1) {
                SetTimer(w, 2, 1000, upd_settled);
                if (!FindNextChangeNotification(g_uwatch)) g_uwatch = INVALID_HANDLE_VALUE;
            } else {
                open_uwatch();
                SetTimer(w, 4, 3000, exe_changed);
                if (!FindNextChangeNotification(ewatch)) ewatch = INVALID_HANDLE_VALUE;
            }
        }
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { if (mx) CloseHandle(mx); return 0; }
            DispatchMessageW(&m);
        }
    }
}

// ---------------------------------------------------------------- eigener, kurzer Prozess
// Ohne Adminrechte auswählen; erhöht wird nur zum Kopieren genau dieser Dateien (Prüfsumme, changes.cpp)
int add_addons_dialog() {
    std::vector<wchar_t> buf(32768);
    HWND owner = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);   // damit die Windows-Abfrage im Vordergrund erscheint
    OPENFILENAMEW o = { sizeof o };
    o.hwndOwner = owner;
    o.lpstrFilter = L"Add-ons (*.zip)\0*.zip\0";
    o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size();
    o.lpstrTitle = T(L"Add-ons auswählen", L"Select add-ons");
    o.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return 0;
    // ein Treffer: ganzer Pfad; mehrere: Ordner, dann die Dateinamen, jeweils mit NUL getrennt
    std::wstring first = buf.data();
    std::vector<std::wstring> files;
    for (const wchar_t* p = buf.data() + first.size() + 1; *p; p += wcslen(p) + 1) files.push_back(first + L"\\" + p);
    if (files.empty()) files.push_back(first);
    std::wstring args = L"--add-files";
    for (auto& f : files) {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        std::string hash = h == INVALID_HANDLE_VALUE ? "" : sha256_file(h);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (hash.empty()) {
            MessageBoxW(owner, (std::wstring(T(L"Konnte nicht gelesen werden:\n", L"Couldn\u2019t read:\n")) + f).c_str(), APP_NAME, MB_ICONERROR);
            return 1;
        }
        args += L" " + widen(hash) + L" \"" + f + L"\"";
    }
    SetForegroundWindow(owner);
    return run_elevated(nullptr, args) > 0 ? 1 : 0;   // abgelehnt ist kein Fehler
}

static std::string base64url(const std::string& in) {   // ohne Auffüllzeichen
    static const char* const abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned v = (unsigned char)in[i] << 16 | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0) | (i + 2 < in.size() ? (unsigned char)in[i + 2] : 0);
        for (size_t j = 0; j < std::min<size_t>(4, in.size() - i + 1); j++) out += abc[v >> (18 - 6 * j) & 63];
    }
    return out;
}

// key "code": Verbindungscode für die Home-Assistant-Integration, "PG1." + base64url({"t": Token, "s": Geheimnis, "p": Port})
int copy_secret(const std::string& key) {
    std::string text;
    Json c;
    bool code = key == "code";
    if (!read_file(data_dir() + L"\\config.json", text) || !Json::parse(text, c) || c.str(code ? "token" : key).empty() || (code && c.str("secret").empty())) {
        MessageBoxW(nullptr, T(L"Die Einstellungsdatei ist nicht lesbar.", L"The settings file can\u2019t be read."), APP_NAME, MB_ICONERROR);
        return 1;
    }
    std::string value = c.str(key);
    if (code) {
        Json j = Json::object();
        j["t"] = c.str("token");
        j["s"] = c.str("secret");
        j["p"] = Json::number(c.num("port", 8766));
        value = "PG1." + base64url(j.dump());
    }
    std::wstring v = widen(value);
    HWND w = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    if (!w) return 1;
    if (!OpenClipboard(w)) { DestroyWindow(w); return 1; }
    int rc = 1;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (v.size() + 1) * sizeof(wchar_t));
    void* p = h ? GlobalLock(h) : nullptr;
    if (p) { memcpy(p, v.c_str(), (v.size() + 1) * sizeof(wchar_t)); GlobalUnlock(h); }
    if (p && SetClipboardData(CF_UNICODETEXT, h)) {
        // nicht in den Zwischenablageverlauf (Win+V) und nicht in die Cloud; gelingt das nicht, bleibt der Code nicht in der Zwischenablage
        HGLOBAL x = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4);
        if (x && SetClipboardData(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), x)) rc = 0;
        else { if (x) GlobalFree(x); EmptyClipboard(); }
    } else if (h) GlobalFree(h);   // nach SetClipboardData gehört das Handle der Zwischenablage
    CloseClipboard();
    DestroyWindow(w);
    return rc;
}
