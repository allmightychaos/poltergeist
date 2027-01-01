// Installationsfenster (normaler Benutzer), Installation und Deinstallation (Adminrechte, nach der Windows-Abfrage).
// Es gibt kein eigenes Setup-Programm: Die exe installiert sich selbst nach C:\Program Files.
#include "app.h"
#include "ui.h"
#include "ui/control.h"
#include <ws2tcpip.h>
#include <aclapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winver.h>
#include <tlhelp32.h>
#include <windowsx.h>
#include <algorithm>
#include <filesystem>
namespace fs = std::filesystem;
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static const wchar_t RUN_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t UNINSTALL_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" APP_NAME;
// Beide Codes kommen vor jeder Änderung am PC und ohne Meldung: das Fenster erklärt es
enum { EXIT_NO_IP = 3, EXIT_BAD_CONFIG = 4 };   // "--install -": keine gültige Adresse in der Config / die Config ist beschädigt
static bool g_stopped = false;   // stop_running() lief schon: bei einem Fehler den bisherigen Host wieder starten

std::wstring install_dir() {
    wchar_t p[512];
    DWORD n = data_dir_custom() ? GetEnvironmentVariableW(L"POLTERGEIST_PROGRAMFILES", p, 512) : 0;   // nur mit --data: Tests simulieren einen anderen Programmordner (ProgramFiles lässt sich per Umgebung nicht ändern)
    if (!n) n = GetEnvironmentVariableW(L"ProgramFiles", p, 512);
    return (n ? std::wstring(p, n) : std::wstring(L"C:\\Program Files")) + L"\\" APP_NAME;
}

bool valid_ip(const std::wstring& s) {
    IN_ADDR a;
    return InetPtonW(AF_INET, s.c_str(), &a) == 1;
}

static std::wstring system_tool(const wchar_t* exe) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return L"\"" + std::wstring(sys) + L"\\" + exe + L"\" ";
}

// ---------------------------------------------------------------- mit Adminrechten
static BOOL CALLBACK tray_pid(HWND w, LPARAM lp) {
    wchar_t cls[64];
    DWORD pid;
    if (GetClassNameW(w, cls, 64) && !wcscmp(cls, APP_NAME L".Tray") && GetWindowThreadProcessId(w, &pid)) ((std::vector<DWORD>*)lp)->push_back(pid);
    return TRUE;
}

// keep_tray: Tray-Prozesse bleiben (sie beenden sich nach "--stop" selbst und entfernen dabei ihr Symbol)
static void stop_running(bool keep_tray = false) {
    g_stopped = true;
    std::vector<DWORD> trays;
    if (keep_tray) EnumWindows(tray_pid, (LPARAM)&trays);
    run_hidden(system_tool(L"schtasks.exe") + L"/End /TN " APP_NAME);
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        TOKEN_PRIVILEGES p = { 1 };   // der Host gehört SYSTEM
        p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &p.Privileges[0].Luid)) AdjustTokenPrivileges(tok, FALSE, &p, 0, nullptr, nullptr);
        CloseHandle(tok);
    }
    // nur Programme aus unserem Ordner beenden (Host, Tray, laufende Add-ons), nie diesen Prozess
    std::wstring root = install_dir() + L"\\";
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = { sizeof e };
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) {
        if (e.th32ProcessID == GetCurrentProcessId() || std::find(trays.begin(), trays.end(), e.th32ProcessID) != trays.end()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, e.th32ProcessID);
        if (!p) continue;
        wchar_t path[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(p, 0, path, &n) && !_wcsnicmp(path, root.c_str(), root.size()) && TerminateProcess(p, 0)) WaitForSingleObject(p, 5000);
        CloseHandle(p);
    }
    CloseHandle(s);
}

// Eintrag "Poltergeist" im Startmenü (für alle Benutzer)
static std::wstring shortcut_path() {
    PWSTR p = nullptr;
    std::wstring s;
    if (SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &p) == S_OK) s = std::wstring(p) + L"\\" APP_NAME L".lnk";
    CoTaskMemFree(p);
    return s;
}

// Ein Fehler hier lässt die Installation nicht scheitern: der Eintrag ist nur bequem
static void create_shortcut(const std::wstring& exe, const std::wstring& dir) {
    std::wstring lnk = shortcut_path();
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* l = nullptr;
    if (!lnk.empty() && SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) {
        l->SetPath(exe.c_str());
        l->SetWorkingDirectory(dir.c_str());
        l->SetArguments(L"--open");   // der Eintrag im Startmenü startet auch den Host, falls er nicht läuft
        l->SetDescription(APP_NAME);
        l->SetIconLocation(exe.c_str(), 0);
        IPersistFile* f = nullptr;
        if (SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&f)))) { f->Save(lnk.c_str(), TRUE); f->Release(); }
        l->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
}

// Rechte ohne Vererbung von oben setzen, Besitzer wird die Gruppe Administratoren
static bool protect(const std::wstring& dir, const wchar_t* sddl) {
    PSECURITY_DESCRIPTOR sd;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr)) return false;
    BOOL present, def;
    PACL dacl;
    PSID owner;
    GetSecurityDescriptorDacl(sd, &present, &dacl, &def);
    GetSecurityDescriptorOwner(sd, &owner, &def);
    std::wstring d = dir;
    DWORD e = SetNamedSecurityInfoW(d.data(), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, owner, nullptr, dacl, nullptr);
    LocalFree(sd);
    return e == ERROR_SUCCESS;
}

static bool set_value(const wchar_t* key, const wchar_t* name, const std::wstring& v) {
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, name, REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

std::wstring task_xml(const std::wstring& exe) {
    return L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<Triggers><BootTrigger /><LogonTrigger /></Triggers>\r\n"
        L"<Principals><Principal id=\"a\"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
        L"<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure></Settings>\r\n"
        L"<Actions Context=\"a\"><Exec><Command>" + exe + L"</Command><Arguments>--host</Arguments></Exec></Actions>\r\n</Task>\r\n";
}

static int fail(const wchar_t* step) {
    DWORD e = GetLastError();
    if (g_stopped) run_hidden(system_tool(L"schtasks.exe") + L"/Run /TN " APP_NAME);   // den bisherigen Host wieder starten (ohne Aufgabe wirkungslos)
    MessageBoxW(nullptr, (std::wstring(T(L"Die Installation ist fehlgeschlagen bei:\n", L"Installation failed at:\n")) + step + T(L"\n\nWindows-Fehler ", L"\n\nWindows error ") + std::to_wstring(e)).c_str(),
                APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

// Regel "Poltergeist": der Port gilt nur für diese Adresse. Eine vorhandene Regel wird geändert statt gelöscht,
// damit sie bei einem Fehler unverändert bleibt.
bool set_firewall(const std::wstring& port, const std::wstring& ip) {
    std::wstring netsh = system_tool(L"netsh.exe") + L"advfirewall firewall ";
    if (!run_hidden(netsh + L"show rule name=" APP_NAME))   // Exit-Code 0: es gibt sie schon
        return !run_hidden(netsh + L"set rule name=" APP_NAME L" new dir=in action=allow enable=yes protocol=TCP localport=" + port + L" remoteip=" + ip);
    return !run_hidden(netsh + L"add rule name=" APP_NAME L" dir=in action=allow protocol=TCP localport=" + port + L" remoteip=" + ip);
}

// Vorhandene Config lesen. Fehlt sie oder (auf einem neuen PC) schon der Datenordner, ist sie leer; false = beschädigt oder nicht lesbar
static bool read_settings(const std::wstring& cfg, Json& c) {
    std::string text;
    c = Json::object();
    if (read_file(cfg, text)) return Json::parse(text, c) && c.type == Json::Obj;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

// ha_ip "-": die Adresse aus der vorhandenen Config nehmen (Aktualisieren)
int install(std::wstring ha_ip) {
    std::wstring dir = install_dir(), exe = dir + L"\\" APP_NAME L".exe", data = data_dir(), cfg = data + L"\\config.json";
    // Alles, was sich vorher prüfen lässt, kommt vor stop_running(): Ein Fehler soll den PC nicht ohne laufenden Host zurücklassen.
    Json c, first;
    if (!read_settings(cfg, c)) return EXIT_BAD_CONFIG;
    first = c;
    if (ha_ip == L"-") {
        ha_ip = widen(c.str("ha_ip"));
        if (!valid_ip(ha_ip)) return EXIT_NO_IP;
    }
    if (!valid_ip(ha_ip)) return fail(T(L"Adresse von Home Assistant prüfen", L"Checking the Home Assistant address"));
    stop_running();

    std::error_code ec;
    fs::create_directories(dir + L"\\addons", ec);
    // erst Nebendatei, dann atomar ersetzen: bei einem Fehler bleibt die alte exe heil (ein Virenscanner kann sie kurz festhalten)
    std::wstring neu = exe + L".neu";
    bool moved = CopyFileW(exe_path().c_str(), neu.c_str(), FALSE) != 0;
    for (int i = 0; moved && i < 10; i++) {
        if (MoveFileExW(neu.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        DWORD e = GetLastError();
        if (i == 9 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) moved = false;
        else Sleep(200);
    }
    if (!moved) {
        DWORD e = GetLastError();
        DeleteFileW(neu.c_str());
        SetLastError(e);
        return fail(T(L"Programm kopieren", L"Copying the program"));
    }
    fs::create_directories(data + L"\\logs", ec);
    if (!protect(data, L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)")) return fail(T(L"Datenordner schützen", L"Protecting the data folder"));
    // Add-ons in der Benutzersitzung (z. B. ein Spiel starten) schreiben hier ihr Log
    if (!protect(data + L"\\logs", L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;BU)")) return fail(T(L"Log-Ordner einrichten", L"Setting up the log folder"));

    // vorhandene Einstellungen (Token, PIN-Verweis, Add-ons) bleiben erhalten; unter der Sperre neu gelesen, der Host kann geschrieben haben
    HANDLE lk = lock_config();
    if (!lk) return fail(T(L"Einstellungen sperren (config.lock)", L"Locking the settings (config.lock)"));
    bool ok = read_settings(cfg, c);
    if (ok && c.k.empty()) c = first;   // fehlt sie jetzt, gilt die erste Fassung (keine neuen Token und Geheimnisse)
    if (ok) {
        c["ha_ip"] = narrow(ha_ip);
        ok = write_file(cfg, c.dump(2));
    }
    unlock_config(lk);
    if (!ok) return fail(T(L"Einstellungen schreiben", L"Writing the settings"));
    std::wstring port = std::to_wstring(c.num("port", 8766));

    if (!set_firewall(port, ha_ip)) return fail(T(L"Firewall-Regel anlegen", L"Creating the firewall rule"));

    std::wstring xml = task_xml(exe), xml_file = data + L"\\aufgabe.xml";
    std::string bytes("\xFF\xFE", 2);
    bytes.append((const char*)xml.data(), xml.size() * sizeof(wchar_t));
    if (!write_file(xml_file, bytes)) return fail(T(L"Autostart vorbereiten", L"Preparing autostart"));
    int e = run_hidden(system_tool(L"schtasks.exe") + L"/Create /F /TN " APP_NAME L" /XML \"" + xml_file + L"\"");
    DeleteFileW(xml_file.c_str());
    if (e) return fail(T(L"Autostart einrichten", L"Setting up autostart"));

    if (!set_value(RUN_KEY, APP_NAME, L"\"" + exe + L"\"")) return fail(T(L"Tray-Autostart einrichten", L"Setting up tray autostart"));
    set_value(UNINSTALL_KEY, L"DisplayName", APP_NAME);
    set_value(UNINSTALL_KEY, L"DisplayVersion", L"" APP_VERSION);
    set_value(UNINSTALL_KEY, L"DisplayIcon", exe);
    set_value(UNINSTALL_KEY, L"InstallLocation", dir);
    set_value(UNINSTALL_KEY, L"UninstallString", L"\"" + exe + L"\" --uninstall");
    DWORD one = 1;
    for (auto n : { L"NoModify", L"NoRepair" }) RegSetKeyValueW(HKEY_LOCAL_MACHINE, UNINSTALL_KEY, n, REG_DWORD, &one, sizeof one);

    create_shortcut(exe, dir);

    if (run_hidden(system_tool(L"schtasks.exe") + L"/Run /TN " APP_NAME)) return fail(T(L"Programm starten", L"Starting the program"));
    for (int i = 0; i < 50 && !host_running(); i++) Sleep(200);
    return host_running() ? 0 : fail(T(L"Programm starten (Details in C:\\ProgramData\\Poltergeist\\poltergeist.log)", L"Starting the program (details in C:\\ProgramData\\Poltergeist\\poltergeist.log)"));
}

int uninstall() {
    if (!IsUserAnAdmin()) {   // aus "Apps" heraus ohne Adminrechte gestartet
        ShellExecuteW(nullptr, L"runas", exe_path().c_str(), L"--uninstall", nullptr, SW_SHOWNORMAL);
        return 0;
    }
    if (MessageBoxW(nullptr, T(APP_NAME L" und alle Add-ons entfernen?", L"Remove " APP_NAME L" and all add-ons?"), APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES) return 0;
    bool data = MessageBoxW(nullptr, T(L"Auch die Einstellungen löschen (Token, Geheimnis, hinterlegte PIN, Logs)?\nDas lässt sich nicht rückgängig machen.",
                                L"Also delete the settings (token, secret, saved PIN, logs)?\nThis can\u2019t be undone."),
                            APP_NAME, MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES;
    stop_running();
    run_hidden(system_tool(L"schtasks.exe") + L"/Delete /F /TN " APP_NAME);
    run_hidden(system_tool(L"netsh.exe") + L"advfirewall firewall delete rule name=" APP_NAME);
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, RUN_KEY, APP_NAME);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, UNINSTALL_KEY);
    std::wstring lnk = shortcut_path();
    if (!lnk.empty()) DeleteFileW(lnk.c_str());
    // Eine laufende exe lässt sich nicht löschen, aber verschieben. Der neue Name verhindert, dass der Neustart
    // eine inzwischen neu installierte Fassung löscht.
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring away = std::wstring(win) + L"\\Temp\\" APP_NAME L"-" + std::to_wstring(GetTickCount64()) + L".alt";
    if (!_wcsicmp(exe_dir().c_str(), install_dir().c_str()) && MoveFileExW(exe_path().c_str(), away.c_str(), 0))
        MoveFileExW(away.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    std::error_code ec;
    fs::remove_all(install_dir(), ec);
    if (data) {
        fs::remove_all(data_dir(), ec);
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\" APP_NAME);   // welche Update-Version das Tray schon gemeldet hat
    }
    MessageBoxW(nullptr, ec ? T(L"Entfernt, einzelne Dateien blieben liegen.", L"Removed, but some files were left behind.") : T(APP_NAME L" wurde entfernt.", APP_NAME L" has been removed."), APP_NAME, MB_OK | MB_SETFOREGROUND);
    return 0;
}

// Aus dem Tray ("Poltergeist beenden" / "starten"), mit Adminrechten. Beenden hält Aufgabe, Host und Add-ons an; das Tray beendet
// sich bei Erfolg selbst (Exit-Code 0). Danach startet alles wieder, wenn der PC neu startet oder Poltergeist aus dem Startmenü geöffnet wird.
int stop_app() {
    stop_running(true);
    for (int i = 0; i < 10 && host_running(); i++) Sleep(200);
    if (!host_running()) return 0;
    MessageBoxW(nullptr, T(APP_NAME L" konnte nicht beendet werden.", L"Couldn\u2019t quit " APP_NAME L"."), APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

// Ein alter Host kann noch als laufend gelten (Mutex) und den Start verschlucken: bis zu dreimal /Run, jeweils auf den Host warten
int start_app() {
    for (int t = 0; t < 3 && !host_running(); t++) {
        if (run_hidden(system_tool(L"schtasks.exe") + L"/Run /TN " APP_NAME)) { Sleep(1000); continue; }
        for (int i = 0; i < 25 && !host_running(); i++) Sleep(200);
    }
    if (host_running()) return 0;
    MessageBoxW(nullptr, T(APP_NAME L" konnte nicht gestartet werden. Details stehen in C:\\ProgramData\\Poltergeist\\poltergeist.log.",
                           L"Couldn\u2019t start " APP_NAME L". Details are in C:\\ProgramData\\Poltergeist\\poltergeist.log."), APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

// ---------------------------------------------------------------- Fenster
// Dateiversion der installierten exe (4 Teile); false, wenn sie sich nicht lesen lässt
static bool installed_version(const std::wstring& exe, int (&v)[4]) {
    DWORD ignored, n = GetFileVersionInfoSizeW(exe.c_str(), &ignored);
    std::vector<char> buf(n);
    VS_FIXEDFILEINFO* f = nullptr;
    UINT len = 0;
    if (!n || !GetFileVersionInfoW(exe.c_str(), 0, n, buf.data()) || !VerQueryValueW(buf.data(), L"\\", (void**)&f, &len) || len < sizeof *f) return false;
    v[0] = HIWORD(f->dwFileVersionMS); v[1] = LOWORD(f->dwFileVersionMS); v[2] = HIWORD(f->dwFileVersionLS); v[3] = LOWORD(f->dwFileVersionLS);
    return true;
}

static std::wstring version_text(const int (&v)[4]) {
    return std::to_wstring(v[0]) + L"." + std::to_wstring(v[1]) + L"." + std::to_wstring(v[2]);
}

// Erste Zeile im Aktualisieren-Fenster (mit Zeilenumbruch)
static std::wstring version_line(const int (&old)[4]) {
    int now[4] = { APP_VERSION_NUM };
    int c = 0;
    for (int i = 0; i < 4 && !c; i++) c = old[i] < now[i] ? -1 : old[i] > now[i] ? 1 : 0;
    if (c < 0) return T(L"Von Version ", L"From version ") + version_text(old) + T(L" auf ", L" to ") + version_text(now) + L".\n";
    if (!c) return L"Version " + version_text(now) + T(L" wird neu installiert.\n", L" will be reinstalled.\n");
    return std::wstring(T(L"Installiert ist die neuere Version ", L"A newer version is installed: ")) + version_text(old)
         + T(L". Mit „Aktualisieren“ wird sie durch ", L". \u201cUpdate\u201d replaces it with ") + version_text(now) + T(L" ersetzt.\n", L".\n");
}

// Fehlt die Datei sicher? "Zugriff verweigert" heißt: sie ist da (dieses Fenster hat keine Adminrechte und liest den Datenordner nicht)
static bool missing(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

// Aussehen: Windows-11-Stil aus ui/ (wie das Einstellungsfenster). Beschriftungen, Feld und Knöpfe sind echte Steuerelemente.
static HWND g_title, g_text, g_label, g_ip, g_ok, g_cancel;
static bool g_done = false, g_same = false, g_need_ip = true;   // g_need_ip: false beim Aktualisieren, die Adresse steht schon in der Config
static const DWORD STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
static ui::Theme g_t;
static HBRUSH g_b_window, g_b_card, g_b_field;
static HFONT g_font, g_big;
static RECT g_card, g_frame;   // Karte um Adresse und Feld, Rahmen des Felds (leer: ausgeblendet)
static int g_view;             // Höhe über der Knopfleiste

static HBRUSH brush(ui::Ink c) { return CreateSolidBrush(RGB(c.r, c.g, c.b)); }
static COLORREF rgb(ui::Ink c) { return RGB(c.r, c.g, c.b); }

// Farben nach Windows (hell/dunkel/hoher Kontrast), beim Öffnen und wenn Windows sie ändert
static void apply_theme(HWND w) {
    bool dark = dark_mode();
    g_t = ui::theme(dark);
    HBRUSH old[] = { g_b_window, g_b_card, g_b_field };
    g_b_window = brush(g_t.window);
    g_b_card = brush(g_t.card);
    g_b_field = brush(g_t.field);
    for (HBRUSH b : old) if (b) DeleteObject(b);
    BOOL title = dark && !g_t.contrast;   // dunkle Titelleiste
    DwmSetWindowAttribute(w, DWMWA_USE_IMMERSIVE_DARK_MODE, &title, sizeof title);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static std::wstring text_of(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, 0);
    s.resize(GetWindowTextW(h, s.data(), n + 1));
    return s;
}

// Alles untereinander anordnen (Höhen nach dem Text) und das Fenster dazu passend hoch machen.
// Nach der Installation (g_done) gibt es kein Adressfeld, ohne "Neu installieren" nur noch einen Knopf.
static void layout(HWND w) {
    namespace sz = ui::sz;
    const int W = px(sz::SETUP_W), L = px(sz::MARGIN), cw = W - 2 * L, F = px(sz::FOCUS_GAP), C = px(sz::CONTROL);
    ui::Canvas cv(1, 1, g_dpi);
    auto place = [](HWND h, int x, int y, int cx, int cy) { SetWindowPos(h, nullptr, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE); };
    int y = px(sz::ROW_PAD_X);
    place(g_title, L, y, cw, px(sz::TITLE_H));
    y += px(sz::TITLE_H + sz::BUTTON_GAP);
    int th = cv.text_height(ui::TEXT, text_of(g_text).c_str(), cw);
    place(g_text, L, y, cw, th);
    y += th;
    bool ip = g_need_ip && !g_done;
    g_card = g_frame = {};
    if (ip) {
        int x = L + px(sz::ROW_PAD_X), iw = cw - 2 * px(sz::ROW_PAD_X), lh = cv.text_height(ui::TEXT, ip_label(), iw);
        y += px(sz::HEAD_TOP);
        int top = y;
        y += px(sz::ROW_PAD_Y);
        place(g_label, x, y, iw, lh);
        y += lh + px(sz::LABEL_GAP);
        g_frame = { x, y, x + px(sz::IP_W), y + C };
        ui::Field f;
        f.r = g_frame;
        RECT in = f.inner(cv);
        place(g_ip, in.left, in.top, in.right - in.left, in.bottom - in.top);
        y += C + px(sz::ROW_PAD_Y);
        g_card = { L, top, L + cw, y };
    }
    for (HWND h : { g_label, g_ip }) ShowWindow(h, ip ? SW_SHOW : SW_HIDE);
    g_view = y + px(sz::PAGE_BOTTOM);

    // Knopfleiste rechtsbündig (die Fenster lassen außen Platz für den Fokusrahmen)
    bool one = g_done && !g_same;
    ShowWindow(g_cancel, one ? SW_HIDE : SW_SHOW);
    int shield = g_done ? 0 : px(sz::ICON + sz::BUTTON_GAP);
    auto body_w = [&](HWND h, int extra) { return std::max(px(sz::BUTTON_MIN), cv.text_width(ui::TEXT, text_of(h).c_str()) + extra + 2 * px(sz::BUTTON_PAD)); };
    int by = g_view + px(sz::BORDER + sz::BAR_PAD) - F, right = W - L;
    if (!one) {
        int bw = body_w(g_cancel, 0);
        place(g_cancel, right - bw - F, by, bw + 2 * F, C + 2 * F);
        right -= bw + px(sz::BUTTON_GAP);
    }
    int bw = body_w(g_ok, shield);
    place(g_ok, right - bw - F, by, bw + 2 * F, C + 2 * F);

    RECT r = { 0, 0, W, g_view + px(sz::BORDER + 2 * sz::BAR_PAD) + C };
    AdjustWindowRectExForDpi(&r, STYLE, FALSE, 0, g_dpi);
    SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static void paint(HWND w, HDC dc) {
    RECT rc;
    GetClientRect(w, &rc);
    ui::Canvas cv(rc.right, rc.bottom, g_dpi);
    cv.fill(g_t.window);
    if (!IsRectEmpty(&g_card)) {
        ui::Card card;
        card.r = g_card;
        card.paint(cv, g_t);
        ui::Field f;
        f.r = g_frame;
        if (GetFocus() == g_ip) f.state = ui::FOCUS;
        f.paint(cv, g_t);
    }
    cv.shape({ 0, g_view, rc.right, rc.bottom }, 0, g_t.card);
    cv.shape({ 0, g_view, rc.right, g_view + px(ui::sz::BORDER) }, 0, g_t.line);
    cv.copy_to(dc);
}

// Knöpfe zeichnen wir selbst; solange "OK" installiert (also die Windows-Abfrage kommt), mit dem Schild von Windows
static LRESULT draw_button(const NMCUSTOMDRAW& d) {
    if (d.dwDrawStage != CDDS_PREERASE && d.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = d.hdr.hwndFrom;
    RECT rc;
    GetClientRect(h, &rc);
    ui::Canvas cv(rc.right, rc.bottom, g_dpi);
    cv.fill(g_t.card);
    ui::Button b;
    b.r = rc;
    b.state = ui::native_state(d);
    if (!IsWindowEnabled(h)) b.state |= ui::DISABLED;
    b.text = text_of(h);
    b.primary = h == g_ok;
    int size = px(ui::sz::ICON);
    if (h == g_ok && !g_done) b.lead = size + px(ui::sz::BUTTON_GAP);
    b.paint(cv, g_t);
    cv.copy_to(d.hdc);
    if (b.lead) {   // Schild und Text stehen zusammen in der Mitte
        int x = (rc.right - b.lead - cv.text_width(ui::TEXT, b.text.c_str())) / 2;
        HICON shield = (HICON)LoadImageW(nullptr, IDI_SHIELD, IMAGE_ICON, size, size, LR_SHARED);
        DrawIconEx(d.hdc, x, (rc.bottom - size) / 2, shield, size, size, 0, nullptr, DI_NORMAL);
    }
    return CDRF_SKIPDEFAULT;
}

static void start_install(HWND w) {
    wchar_t ip[64] = L"-";
    if (g_need_ip) {
        GetWindowTextW(g_ip, ip, 64);
        if (!valid_ip(ip)) {
            MessageBoxW(w, ip_error(), APP_NAME, MB_ICONINFORMATION);
            SetFocus(g_ip);
            return;
        }
    }
    EnableWindow(g_ok, FALSE);
    SetWindowTextW(g_text, T(L"Wird installiert…", L"Installing…"));
    UpdateWindow(w);
    std::wstring self = exe_path(), args = std::wstring(L"--install ") + ip;
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.hwnd = w;
    x.lpVerb = L"runas";
    x.lpFile = self.c_str();
    x.lpParameters = args.c_str();
    x.nShow = SW_SHOWNORMAL;
    DWORD code = 1;
    if (ShellExecuteExW(&x) && x.hProcess) {
        while (MsgWaitForMultipleObjects(1, &x.hProcess, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        }
        GetExitCodeProcess(x.hProcess, &code);
        CloseHandle(x.hProcess);
    }
    EnableWindow(g_ok, TRUE);
    if (code == EXIT_NO_IP) {   // beim Aktualisieren: in der Config fehlt die Adresse
        g_need_ip = true;
        SetWindowTextW(g_text, missing(data_dir() + L"\\config.json")
            ? T(L"Die Einstellungen (config.json) fehlen. Es wird ein neuer Token erzeugt, den du in Home Assistant neu eintragen musst. Bitte trage die Adresse von Home Assistant ein und wähle noch einmal „Aktualisieren“.",
                L"The settings (config.json) are missing. A new token will be created, which you\u2019ll need to enter in Home Assistant again. Please enter the Home Assistant address and choose \u201cUpdate\u201d again.")
            : T(L"Die gespeicherte Adresse von Home Assistant fehlt oder ist ungültig. Bitte trage sie ein und wähle noch einmal „Aktualisieren“.",
                L"The saved Home Assistant address is missing or invalid. Please enter it and choose \u201cUpdate\u201d again."));
        layout(w);
        SetFocus(g_ip);
        return;
    }
    if (code == EXIT_BAD_CONFIG) {
        SetWindowTextW(g_text, T(L"Die Einstellungsdatei (config.json im Datenordner) ist beschädigt. Es wurde nichts geändert. Bitte repariere oder lösche sie.",
                                 L"The settings file (config.json in the data folder) is damaged. Nothing was changed. Please repair or delete it."));
        layout(w);
        return;
    }
    if (code) {
        std::wstring tray = install_dir() + L"\\" APP_NAME L".exe";   // ein Fehlschlag nach dem Anhalten hat auch das Tray beendet
        if (GetFileAttributesW(tray.c_str()) != INVALID_FILE_ATTRIBUTES) ShellExecuteW(nullptr, L"open", tray.c_str(), nullptr, nullptr, SW_SHOWNORMAL);   // läuft es noch, beendet es sich sofort
        SetWindowTextW(g_text, T(L"Nicht installiert. Die Installation braucht Administratorrechte: Bitte noch einmal versuchen und die Windows-Abfrage bestätigen.",
                                 L"Not installed. Installation needs administrator permissions: please try again and confirm the Windows prompt."));
        layout(w);
        return;
    }
    g_done = true;
    // dieses Fenster hat keine Adminrechte, das Tray erbt also auch keine
    ShellExecuteW(nullptr, L"open", (install_dir() + L"\\" APP_NAME L".exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    SetWindowTextW(g_title, T(L"Fertig installiert", L"Installation complete"));
    SetWindowTextW(g_text, T(APP_NAME L" läuft und startet ab jetzt mit Windows.\n\nDas Symbol findest du unten rechts in der Taskleiste unter "
                                 L"„Ausgeblendete Symbole“ (kleiner Pfeil nach oben). Dort fügst du als Nächstes deine Add-ons hinzu.",
                             APP_NAME L" is running and will start with Windows from now on.\n\nYou\u2019ll find its icon at the bottom right of the taskbar under "
                             L"\u201cShow hidden icons\u201d (small arrow pointing up). Add your add-ons from there next."));
    SetWindowTextW(g_ok, T(L"Schließen", L"Close"));
    layout(w);
    SetFocus(g_ok);
}

enum { ID_REINSTALL = 102 };

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (lp == (LPARAM)g_ip && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) InvalidateRect(w, &g_frame, FALSE);
        if (LOWORD(wp) == IDOK) { if (g_done) DestroyWindow(w); else if (IsWindowEnabled(g_ok)) start_install(w); }
        if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        if (LOWORD(wp) == ID_REINSTALL) {   // schon installiert und läuft: die Knöpfe werden zu denen des Aktualisierens
            g_done = g_same = false;
            SetWindowTextW(g_title, T(APP_NAME L" aktualisieren", L"Update " APP_NAME));
            SetWindowTextW(g_ok, T(L"Neu installieren", L"Reinstall"));
            SetWindowTextW(g_cancel, T(L"Abbrechen", L"Cancel"));
            SetWindowLongPtrW(g_cancel, GWLP_ID, IDCANCEL);
            layout(w);
            start_install(w);
        }
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint(w, BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint(w, (HDC)wp); return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, rgb(g_t.text));
        return (LRESULT)((HWND)lp == g_label ? g_b_card : g_b_window);
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, rgb(g_t.text));
        SetBkColor((HDC)wp, rgb(g_t.field));
        return (LRESULT)g_b_field;
    case WM_NOTIFY: {
        const NMCUSTOMDRAW* d = (const NMCUSTOMDRAW*)lp;
        if (d->hdr.code != NM_CUSTOMDRAW) break;
        return draw_button(*d);
    }
    case WM_LBUTTONDOWN: {   // Klick in den Rand des Eingabefelds gilt dem Feld
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&g_frame, p)) SetFocus(g_ip);
        break;
    }
    case WM_SETTINGCHANGE:   // hell/dunkel oder hoher Kontrast wurde umgestellt
        if (wp == SPI_SETHIGHCONTRAST || (lp && !wcscmp((const wchar_t*)lp, L"ImmersiveColorSet"))) apply_theme(w);
        break;
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        apply_theme(w);
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int run_setup_window() {
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    g_dpi = (int)GetDpiForSystem();
    g_font = ui::create_font(ui::TEXT, g_dpi);
    g_big = ui::create_font(ui::TITLE, g_dpi);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = APP_NAME L".Setup";
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    bool update = GetFileAttributesW((install_dir() + L"\\" APP_NAME L".exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    g_need_ip = !update;
    // Programm fehlt, aber Einstellungsordner oder Add-ons sind da und config.json fehlt sicher: Token und Geheimnis werden neu erzeugt
    bool lost = !update && missing(data_dir() + L"\\config.json") && (!missing(data_dir()) || !missing(install_dir() + L"\\addons"));
    int old[4];
    bool installed = update && installed_version(install_dir() + L"\\" APP_NAME L".exe", old);
    int now[4] = { APP_VERSION_NUM };
    g_same = installed && host_running() && !memcmp(old, now, sizeof old);
    HWND w = CreateWindowW(c.lpszClassName, T(APP_NAME L" einrichten", APP_NAME L" Setup"), STYLE, 0, 0, px(ui::sz::SETUP_W), px(ui::sz::SETUP_W), nullptr, nullptr, c.hInstance, nullptr);
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(w, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner);
    apply_theme(w);
    // Größe und Platz setzt layout()
    auto make = [w](const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT font) {
        HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, w, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
        return h;
    };
    g_title = make(L"STATIC", g_same ? T(APP_NAME L" ist installiert", APP_NAME L" is installed") : update ? T(APP_NAME L" aktualisieren", L"Update " APP_NAME) : T(APP_NAME L" installieren", L"Install " APP_NAME), SS_NOPREFIX, 0, g_big);
    std::wstring line = installed ? version_line(old) : L"";
    std::wstring body = g_same ? std::wstring(T(APP_NAME L" " APP_VERSION L" ist schon installiert und läuft.", APP_NAME L" " APP_VERSION L" is already installed and running."))
        : update ? line + T(L"Die Adresse von Home Assistant, deine Einstellungen und Add-ons bleiben erhalten.", L"The Home Assistant address, your settings and add-ons will be kept.")
        : std::wstring(T(L"Home Assistant kann danach Befehle an diesen PC schicken. Was der PC kann, bestimmst du mit Add-ons.",
                         L"Home Assistant will then be able to send commands to this PC. What the PC can do depends on the add-ons you install.")) +
          (lost ? T(L"\n\nDie Einstellungen (config.json) fehlen. Es werden ein neuer Token und ein neues Geheimnis erzeugt, die du in Home Assistant neu eintragen musst.",
                    L"\n\nThe settings (config.json) are missing. A new token and a new secret will be created, which you\u2019ll need to enter in Home Assistant again.") : L"");
    g_text = make(L"STATIC", body.c_str(), SS_NOPREFIX, 0, g_font);
    g_label = make(L"STATIC", ip_label(), 0, 0, g_font);
    g_ip = make(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 100, g_font);
    SendMessageW(g_ip, EM_SETCUEBANNER, TRUE, (LPARAM)ip_cue());   // bleibt sichtbar, bis getippt wird
    g_ok = make(L"BUTTON", g_same ? T(L"Schließen", L"Close") : update ? T(L"Aktualisieren", L"Update") : T(L"Installieren", L"Install"), WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, g_font);
    g_cancel = make(L"BUTTON", g_same ? T(L"Neu installieren", L"Reinstall") : T(L"Abbrechen", L"Cancel"), WS_TABSTOP, g_same ? ID_REINSTALL : IDCANCEL, g_font);
    if (g_same) g_done = true;   // "Schließen" beendet nur das Fenster
    layout(w);
    RECT r;
    GetWindowRect(w, &r);
    SetWindowPos(w, nullptr, (GetSystemMetrics(SM_CXSCREEN) - (r.right - r.left)) / 2, (GetSystemMetrics(SM_CYSCREEN) - (r.bottom - r.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(update ? g_ok : g_ip);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
