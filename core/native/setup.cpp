// Installationsfenster (normaler Benutzer), Installation und Deinstallation (Adminrechte, nach der Windows-Abfrage).
// Es gibt kein eigenes Setup-Programm: Die exe installiert sich selbst nach C:\Program Files.
#include "app.h"
#include <ws2tcpip.h>
#include <aclapi.h>
#include <commctrl.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <filesystem>
namespace fs = std::filesystem;
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static const wchar_t RUN_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t UNINSTALL_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" APP_NAME;

std::wstring install_dir() {
    wchar_t p[512];
    DWORD n = GetEnvironmentVariableW(L"ProgramFiles", p, 512);
    return (n ? std::wstring(p, n) : std::wstring(L"C:\\Program Files")) + L"\\" APP_NAME;
}

static bool valid_ip(const std::wstring& s) {
    IN_ADDR a;
    return InetPtonW(AF_INET, s.c_str(), &a) == 1;
}

static std::wstring system_tool(const wchar_t* exe) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return L"\"" + std::wstring(sys) + L"\\" + exe + L"\" ";
}

// ---------------------------------------------------------------- mit Adminrechten
static void stop_running() {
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
        if (e.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, e.th32ProcessID);
        if (!p) continue;
        wchar_t path[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(p, 0, path, &n) && !_wcsnicmp(path, root.c_str(), root.size()) && TerminateProcess(p, 0)) WaitForSingleObject(p, 5000);
        CloseHandle(p);
    }
    CloseHandle(s);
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
        L"<Triggers><BootTrigger /></Triggers>\r\n"
        L"<Principals><Principal id=\"a\"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
        L"<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure></Settings>\r\n"
        L"<Actions Context=\"a\"><Exec><Command>" + exe + L"</Command><Arguments>--host</Arguments></Exec></Actions>\r\n</Task>\r\n";
}

static int fail(const wchar_t* step) {
    DWORD e = GetLastError();
    MessageBoxW(nullptr, (std::wstring(L"Die Installation ist fehlgeschlagen bei:\n") + step + L"\n\nWindows-Fehler " + std::to_wstring(e)).c_str(),
                APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

int install(const std::wstring& ha_ip) {
    if (!valid_ip(ha_ip)) return fail(L"Adresse von Home Assistant prüfen");
    std::wstring dir = install_dir(), exe = dir + L"\\" APP_NAME L".exe", data = data_dir();
    stop_running();

    std::error_code ec;
    fs::create_directories(dir + L"\\addons", ec);
    if (!CopyFileW(exe_path().c_str(), exe.c_str(), FALSE)) return fail(L"Programm kopieren");
    fs::create_directories(data + L"\\logs", ec);
    if (!protect(data, L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)")) return fail(L"Datenordner schützen");
    // Add-ons in der Benutzersitzung (z. B. ein Spiel starten) schreiben hier ihr Log
    if (!protect(data + L"\\logs", L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;BU)")) return fail(L"Log-Ordner einrichten");

    std::string text;   // vorhandene Einstellungen (Token, PIN-Verweis, Add-ons) bleiben erhalten
    Json c = Json::object();
    std::wstring cfg = data + L"\\config.json";
    if (read_file(cfg, text) && (!Json::parse(text, c) || c.type != Json::Obj)) return fail(L"vorhandene Einstellungen lesen");
    c["ha_ip"] = narrow(ha_ip);
    std::wstring port = std::to_wstring(c.num("port", 8766));
    if (!write_file(cfg, c.dump(2))) return fail(L"Einstellungen schreiben");

    std::wstring netsh = system_tool(L"netsh.exe") + L"advfirewall firewall ";
    run_hidden(netsh + L"delete rule name=" APP_NAME);
    if (run_hidden(netsh + L"add rule name=" APP_NAME L" dir=in action=allow protocol=TCP localport=" + port + L" remoteip=" + ha_ip))
        return fail(L"Firewall-Regel anlegen");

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

// ---------------------------------------------------------------- Fenster
static HFONT g_font, g_big;
static HWND g_title, g_text, g_label, g_ip, g_ok, g_cancel;
static int g_dpi = 96;
static bool g_done = false;
static int px(int v) { return MulDiv(v, g_dpi, 96); }

static HWND add(HWND w, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int cx, int cy, int id, HFONT font) {
    HWND h = CreateWindowExW(wcscmp(cls, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, cls, text, WS_CHILD | WS_VISIBLE | style,
                             px(x), px(y), px(cx), px(cy), w, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

static void start_install(HWND w) {
    wchar_t ip[64];
    GetWindowTextW(g_ip, ip, 64);
    if (!valid_ip(ip)) {
        MessageBoxW(w, L"Bitte die lokale IP-Adresse von Home Assistant eingeben, zum Beispiel 192.168.1.10.\n\n"
                       L"Keine URL: Nur dieses Gerät im Heimnetz darf danach Befehle an den PC schicken.", APP_NAME, MB_ICONINFORMATION);
        SetFocus(g_ip);
        return;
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
    if (code) {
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
    SendMessageW(g_ok, BCM_SETSHIELD, 0, FALSE);
    SetWindowTextW(g_ok, L"Schließen");
    SetFocus(g_ok);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) { if (g_done) DestroyWindow(w); else if (IsWindowEnabled(g_ok)) start_install(w); }
        if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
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
    auto font = [](int size, int weight) {
        return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    };
    g_font = font(14, FW_NORMAL);
    g_big = font(22, FW_SEMIBOLD);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = APP_NAME L".Setup";
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, px(468), px(268) };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, g_dpi);
    int cx = r.right - r.left, cy = r.bottom - r.top;
    HWND w = CreateWindowW(c.lpszClassName, APP_NAME L" einrichten", style, (GetSystemMetrics(SM_CXSCREEN) - cx) / 2,
                           (GetSystemMetrics(SM_CYSCREEN) - cy) / 2, cx, cy, nullptr, nullptr, c.hInstance, nullptr);
    bool update = GetFileAttributesW((install_dir() + L"\\" APP_NAME L".exe").c_str()) != INVALID_FILE_ATTRIBUTES;
    g_title = add(w, L"STATIC", update ? APP_NAME L" aktualisieren" : APP_NAME L" installieren", 0, 24, 20, 420, 32, 0, g_big);
    g_text = add(w, L"STATIC", update ? L"Deine Einstellungen und Add-ons bleiben erhalten."
                                      : L"Home Assistant kann danach Befehle an diesen PC schicken. Was der PC kann, bestimmst du mit Add-ons.",
                 SS_NOPREFIX, 24, 60, 420, 44, 0, g_font);
    g_label = add(w, L"STATIC", L"Lokale IP-Adresse von Home Assistant (keine URL):", 0, 24, 118, 420, 22, 0, g_font);
    g_ip = add(w, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 24, 142, 200, 28, 100, g_font);
    SendMessageW(g_ip, EM_SETCUEBANNER, TRUE, (LPARAM)L"z. B. 192.168.1.10");   // bleibt sichtbar, bis getippt wird
    g_ok = add(w, L"BUTTON", update ? L"Aktualisieren" : L"Installieren", WS_TABSTOP | BS_DEFPUSHBUTTON, 204, 214, 120, 32, IDOK, g_font);
    g_cancel = add(w, L"BUTTON", L"Abbrechen", WS_TABSTOP, 332, 214, 112, 32, IDCANCEL, g_font);
    SendMessageW(g_ok, BCM_SETSHIELD, 0, TRUE);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(g_ip);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
