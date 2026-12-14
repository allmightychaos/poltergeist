// Installationsfenster (normaler Benutzer), Installation und Deinstallation (Adminrechte, nach der Windows-Abfrage).
// Es gibt kein eigenes Setup-Programm: Die exe installiert sich selbst nach C:\Program Files.
#include "app.h"
#include "ui.h"
#include <ws2tcpip.h>
#include <aclapi.h>
#include <commctrl.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winver.h>
#include <tlhelp32.h>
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
    DWORD n = GetEnvironmentVariableW(L"ProgramFiles", p, 512);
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
    MessageBoxW(nullptr, (std::wstring(L"Die Installation ist fehlgeschlagen bei:\n") + step + L"\n\nWindows-Fehler " + std::to_wstring(e)).c_str(),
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
    if (!valid_ip(ha_ip)) return fail(L"Adresse von Home Assistant prüfen");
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
        return fail(L"Programm kopieren");
    }
    fs::create_directories(data + L"\\logs", ec);
    if (!protect(data, L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)")) return fail(L"Datenordner schützen");
    // Add-ons in der Benutzersitzung (z. B. ein Spiel starten) schreiben hier ihr Log
    if (!protect(data + L"\\logs", L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;BU)")) return fail(L"Log-Ordner einrichten");

    // vorhandene Einstellungen (Token, PIN-Verweis, Add-ons) bleiben erhalten; unter der Sperre neu gelesen, der Host kann geschrieben haben
    HANDLE lk = lock_config();
    if (!lk) return fail(L"Einstellungen sperren (config.lock)");
    bool ok = read_settings(cfg, c);
    if (ok && c.k.empty()) c = first;   // fehlt sie jetzt, gilt die erste Fassung (keine neuen Token und Geheimnisse)
    if (ok) {
        c["ha_ip"] = narrow(ha_ip);
        ok = write_file(cfg, c.dump(2));
    }
    unlock_config(lk);
    if (!ok) return fail(L"Einstellungen schreiben");
    std::wstring port = std::to_wstring(c.num("port", 8766));

    if (!set_firewall(port, ha_ip)) return fail(L"Firewall-Regel anlegen");

    std::wstring xml = task_xml(exe), xml_file = data + L"\\aufgabe.xml";
    std::string bytes("\xFF\xFE", 2);
    bytes.append((const char*)xml.data(), xml.size() * sizeof(wchar_t));
    if (!write_file(xml_file, bytes)) return fail(L"Autostart vorbereiten");
    int e = run_hidden(system_tool(L"schtasks.exe") + L"/Create /F /TN " APP_NAME L" /XML \"" + xml_file + L"\"");
    DeleteFileW(xml_file.c_str());
    if (e) return fail(L"Autostart einrichten");

    if (!set_value(RUN_KEY, APP_NAME, L"\"" + exe + L"\"")) return fail(L"Tray-Autostart einrichten");
    set_value(UNINSTALL_KEY, L"DisplayName", APP_NAME);
    set_value(UNINSTALL_KEY, L"DisplayVersion", L"" APP_VERSION);
    set_value(UNINSTALL_KEY, L"DisplayIcon", exe);
    set_value(UNINSTALL_KEY, L"InstallLocation", dir);
    set_value(UNINSTALL_KEY, L"UninstallString", L"\"" + exe + L"\" --uninstall");
    DWORD one = 1;
    for (auto n : { L"NoModify", L"NoRepair" }) RegSetKeyValueW(HKEY_LOCAL_MACHINE, UNINSTALL_KEY, n, REG_DWORD, &one, sizeof one);

    create_shortcut(exe, dir);

    if (run_hidden(system_tool(L"schtasks.exe") + L"/Run /TN " APP_NAME)) return fail(L"Programm starten");
    for (int i = 0; i < 50 && !host_running(); i++) Sleep(200);
    return host_running() ? 0 : fail(L"Programm starten (Details in C:\\ProgramData\\Poltergeist\\poltergeist.log)");
}

int uninstall() {
    if (!IsUserAnAdmin()) {   // aus "Apps" heraus ohne Adminrechte gestartet
        ShellExecuteW(nullptr, L"runas", exe_path().c_str(), L"--uninstall", nullptr, SW_SHOWNORMAL);
        return 0;
    }
    if (MessageBoxW(nullptr, APP_NAME L" und alle Add-ons entfernen?", APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES) return 0;
    bool data = MessageBoxW(nullptr, L"Auch die Einstellungen löschen (Token, Geheimnis, hinterlegte PIN, Logs)?\nDas lässt sich nicht rückgängig machen.",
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
    if (data) fs::remove_all(data_dir(), ec);
    MessageBoxW(nullptr, ec ? L"Entfernt, einzelne Dateien blieben liegen." : APP_NAME L" wurde entfernt.", APP_NAME, MB_OK | MB_SETFOREGROUND);
    return 0;
}

// Aus dem Tray ("Poltergeist beenden" / "starten"), mit Adminrechten. Beenden hält Aufgabe, Host und Add-ons an; das Tray beendet
// sich bei Erfolg selbst (Exit-Code 0). Danach startet alles wieder, wenn der PC neu startet oder Poltergeist aus dem Startmenü geöffnet wird.
int stop_app() {
    stop_running(true);
    for (int i = 0; i < 10 && host_running(); i++) Sleep(200);
    if (!host_running()) return 0;
    MessageBoxW(nullptr, APP_NAME L" konnte nicht beendet werden.", APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

// Ein alter Host kann noch als laufend gelten (Mutex) und den Start verschlucken: bis zu dreimal /Run, jeweils auf den Host warten
int start_app() {
    for (int t = 0; t < 3 && !host_running(); t++) {
        if (run_hidden(system_tool(L"schtasks.exe") + L"/Run /TN " APP_NAME)) { Sleep(1000); continue; }
        for (int i = 0; i < 25 && !host_running(); i++) Sleep(200);
    }
    if (host_running()) return 0;
    MessageBoxW(nullptr, APP_NAME L" konnte nicht gestartet werden. Details stehen in C:\\ProgramData\\Poltergeist\\poltergeist.log.", APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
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
    if (c < 0) return L"Von Version " + version_text(old) + L" auf " + version_text(now) + L".\n";
    if (!c) return L"Version " + version_text(now) + L" wird neu installiert.\n";
    return L"Installiert ist die neuere Version " + version_text(old) + L". Mit „Aktualisieren“ wird sie durch " + version_text(now) + L" ersetzt.\n";
}

// Fehlt die Datei sicher? "Zugriff verweigert" heißt: sie ist da (dieses Fenster hat keine Adminrechte und liest den Datenordner nicht)
static bool missing(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

static HFONT g_font, g_big;
static HWND g_title, g_text, g_label, g_ip, g_ok, g_cancel;
static bool g_done = false, g_same = false, g_need_ip = true;   // g_need_ip: false beim Aktualisieren, die Adresse steht schon in der Config
static const DWORD STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

// Knöpfe auf Höhe by (96 dpi) setzen und das Fenster dazu passend hoch machen
static void layout(HWND w, int by) {
    SetWindowPos(g_ok, nullptr, px(204), px(by), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    SetWindowPos(g_cancel, nullptr, px(332), px(by), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    RECT r = { 0, 0, px(468), px(by + 54) };
    AdjustWindowRectExForDpi(&r, STYLE, FALSE, 0, g_dpi);
    SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}

static void start_install(HWND w) {
    wchar_t ip[64] = L"-";
    if (g_need_ip) {
        GetWindowTextW(g_ip, ip, 64);
        if (!valid_ip(ip)) {
            MessageBoxW(w, IP_ERROR, APP_NAME, MB_ICONINFORMATION);
            SetFocus(g_ip);
            return;
        }
    }
    EnableWindow(g_ok, FALSE);
    SetWindowTextW(g_text, L"Wird installiert…");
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
            ? L"Die Einstellungen (config.json) fehlen. Es wird ein neuer Token erzeugt, den du in Home Assistant neu eintragen musst. Bitte trage die Adresse von Home Assistant ein und wähle noch einmal „Aktualisieren“."
            : L"Die gespeicherte Adresse von Home Assistant fehlt oder ist ungültig. Bitte trage sie ein und wähle noch einmal „Aktualisieren“.");
        SetWindowPos(g_label, nullptr, px(24), px(150), 0, 0, SWP_NOSIZE | SWP_NOZORDER);   // unter den längeren Text
        SetWindowPos(g_ip, nullptr, px(24), px(174), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        for (HWND h : { g_label, g_ip }) ShowWindow(h, SW_SHOW);
        layout(w, 214);
        SetFocus(g_ip);
        return;
    }
    if (code == EXIT_BAD_CONFIG) {
        SetWindowTextW(g_text, L"Die Einstellungsdatei (config.json im Datenordner) ist beschädigt. Es wurde nichts geändert. Bitte repariere oder lösche sie.");
        return;
    }
    if (code) {
        std::wstring tray = install_dir() + L"\\" APP_NAME L".exe";   // ein Fehlschlag nach dem Anhalten hat auch das Tray beendet
        if (GetFileAttributesW(tray.c_str()) != INVALID_FILE_ATTRIBUTES) ShellExecuteW(nullptr, L"open", tray.c_str(), nullptr, nullptr, SW_SHOWNORMAL);   // läuft es noch, beendet es sich sofort
        SetWindowTextW(g_text, L"Nicht installiert. Die Installation braucht Administratorrechte: Bitte noch einmal versuchen und die Windows-Abfrage bestätigen.");
        return;
    }
    g_done = true;
    // dieses Fenster hat keine Adminrechte, das Tray erbt also auch keine
    ShellExecuteW(nullptr, L"open", (install_dir() + L"\\" APP_NAME L".exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    SetWindowTextW(g_title, L"Fertig installiert");
    SetWindowTextW(g_text, APP_NAME L" läuft und startet ab jetzt mit Windows.\n\nDas Symbol findest du unten rechts in der Taskleiste unter "
                           L"„Ausgeblendete Symbole“ (kleiner Pfeil nach oben). Dort fügst du als Nächstes deine Add-ons hinzu.");
    SetWindowPos(g_text, nullptr, 0, 0, px(420), px(120), SWP_NOMOVE | SWP_NOZORDER);
    for (HWND h : { g_label, g_ip, g_cancel }) ShowWindow(h, SW_HIDE);
    layout(w, 214);
    SendMessageW(g_ok, BCM_SETSHIELD, 0, FALSE);
    SetWindowTextW(g_ok, L"Schließen");
    SetFocus(g_ok);
}

enum { ID_REINSTALL = 102 };

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { if (g_done) DestroyWindow(w); else if (IsWindowEnabled(g_ok)) start_install(w); }
        if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        if (LOWORD(wp) == ID_REINSTALL) {   // schon installiert und läuft: die Knöpfe werden zu denen des Aktualisierens
            g_done = g_same = false;
            SetWindowTextW(g_title, APP_NAME L" aktualisieren");
            SetWindowTextW(g_ok, L"Neu installieren");
            SetWindowTextW(g_cancel, L"Abbrechen");
            SetWindowLongPtrW(g_cancel, GWLP_ID, IDCANCEL);
            SendMessageW(g_ok, BCM_SETSHIELD, 0, TRUE);
            start_install(w);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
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
    g_font = make_font(14, FW_NORMAL);
    g_big = make_font(22, FW_SEMIBOLD);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = APP_NAME L".Setup";
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    bool update = GetFileAttributesW((install_dir() + L"\\" APP_NAME L".exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    g_need_ip = !update;
    // Programm fehlt, aber Einstellungsordner oder Add-ons sind da und config.json fehlt sicher: Token und Geheimnis werden neu erzeugt
    bool lost = !update && missing(data_dir() + L"\\config.json") && (!missing(data_dir()) || !missing(install_dir() + L"\\addons"));
    int extra = lost ? 60 : 0;   // Platz für den längeren Text
    int old[4];
    bool installed = update && installed_version(install_dir() + L"\\" APP_NAME L".exe", old);
    int now[4] = { APP_VERSION_NUM };
    g_same = installed && host_running() && !memcmp(old, now, sizeof old);
    RECT r = { 0, 0, px(468), px((update ? 198 : 268) + extra) };
    AdjustWindowRectExForDpi(&r, STYLE, FALSE, 0, g_dpi);
    int cx = r.right - r.left, cy = r.bottom - r.top;
    HWND w = CreateWindowW(c.lpszClassName, APP_NAME L" einrichten", STYLE, (GetSystemMetrics(SM_CXSCREEN) - cx) / 2,
                           (GetSystemMetrics(SM_CYSCREEN) - cy) / 2, cx, cy, nullptr, nullptr, c.hInstance, nullptr);
    g_title = add(w, L"STATIC", g_same ? APP_NAME L" ist installiert" : update ? APP_NAME L" aktualisieren" : APP_NAME L" installieren", 0, 24, 20, 420, 32, 0, g_big);
    std::wstring line = installed ? version_line(old) : L"";
    std::wstring body = g_same ? L"" APP_NAME L" " APP_VERSION L" ist schon installiert und läuft."
        : update ? line + L"Die Adresse von Home Assistant, deine Einstellungen und Add-ons bleiben erhalten."
        : std::wstring(L"Home Assistant kann danach Befehle an diesen PC schicken. Was der PC kann, bestimmst du mit Add-ons.") +
          (lost ? L"\n\nDie Einstellungen (config.json) fehlen. Es werden ein neuer Token und ein neues Geheimnis erzeugt, die du in Home Assistant neu eintragen musst." : L"");
    g_text = add(w, L"STATIC", body.c_str(), SS_NOPREFIX, 24, 60, 420, update ? 80 : 44 + extra, 0, g_font);
    g_label = add(w, L"STATIC", IP_LABEL, 0, 24, 118 + extra, 420, 22, 0, g_font);
    g_ip = add(w, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 24, 142 + extra, 200, 28, 100, g_font);
    SendMessageW(g_ip, EM_SETCUEBANNER, TRUE, (LPARAM)IP_CUE);   // bleibt sichtbar, bis getippt wird
    g_ok = add(w, L"BUTTON", g_same ? L"Schließen" : update ? L"Aktualisieren" : L"Installieren", WS_TABSTOP | BS_DEFPUSHBUTTON, 204, update ? 144 : 214 + extra, 120, 32, IDOK, g_font);
    g_cancel = add(w, L"BUTTON", g_same ? L"Neu installieren" : L"Abbrechen", WS_TABSTOP, 332, update ? 144 : 214 + extra, 112, 32, g_same ? ID_REINSTALL : IDCANCEL, g_font);
    if (g_same) g_done = true;   // "Schließen" beendet nur das Fenster
    else SendMessageW(g_ok, BCM_SETSHIELD, 0, TRUE);
    if (update) for (HWND h : { g_label, g_ip }) ShowWindow(h, SW_HIDE);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(update ? g_ok : g_ip);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
