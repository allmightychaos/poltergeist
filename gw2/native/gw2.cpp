// gw2-Add-on: startet Gw2-64.exe und klickt im Launcher per Bilderkennung "Anmelden" und "Spielen".
//   gw2.exe start   Ablauf (ablauf.cpp)
//   gw2.exe check   Diagnose: loggt die Match-Scores des aktuellen Bildschirms, klickt nichts
//   gw2.exe diag    Diagnose (klickt nichts): Rechte, Fenster-Station/Desktop, Cursor, Vordergrund, Job, GW2-Fenster
// Läuft in der Sitzung des angemeldeten Benutzers (nur dort gibt es Bildschirm und Maus; der PC muss entsperrt sein).
// Es wird nur der Launcher bedient, im Spiel selbst wird nichts automatisiert.
// Einstellungen kommen als Umgebungsvariablen SET_<NAME>, das Log ist SET_LOG_FILE.
#define WIN32_LEAN_AND_MEAN
#include "ablauf.h"
#include <windows.h>
#include <objbase.h>
#include <shellscalingapi.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <stdexcept>

static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static bool env(const wchar_t* name, std::wstring& out) {
    SetLastError(0);
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return false;
    out.assign(n, 0);
    out.resize(GetEnvironmentVariableW(name, &out[0], n));
    return true;
}

static std::wstring g_log_file;
static const char* g_entry = "";

static void write_log(const std::string& msg) {
    if (g_log_file.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char head[64];
    snprintf(head, sizeof head, "%04d-%02d-%02d %02d:%02d:%02d  [gw2:%s] ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, g_entry);
    std::string line = head + msg + "\r\n";
    HANDLE h = CreateFileW(g_log_file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n;
    WriteFile(h, line.data(), (DWORD)line.size(), &n, nullptr);
    CloseHandle(h);
}

static Settings read_settings() {
    Settings c;
    std::wstring v;
    auto bad = [](const char* key) { throw std::runtime_error(std::string("ValueError: Einstellung ") + key); };
    auto number = [&](const wchar_t* name, const char* key, int& out) {
        if (!env(name, v)) return;
        wchar_t* end;
        long n = wcstol(v.c_str(), &end, 10);
        if (end == v.c_str() || *end) bad(key);
        out = (int)n;
    };
    if (env(L"SET_ENABLED", v)) c.enabled = v == L"true";
    if (env(L"SET_GW2_EXE", v)) c.gw2_exe = v;
    if (env(L"SET_IMAGES_DIR", v)) c.images_dir = v;
    if (env(L"SET_THRESHOLD", v)) {
        wchar_t* end;
        c.threshold = wcstod(v.c_str(), &end);
        if (end == v.c_str() || *end) bad("threshold");
    }
    number(L"SET_LOGIN_TIMEOUT", "login_timeout", c.login_timeout);
    number(L"SET_PLAY_TIMEOUT", "play_timeout", c.play_timeout);
    return c;
}

static std::wstring window_title(HWND h) {
    wchar_t t[256] = L"";
    if (h) GetWindowTextW(h, t, 256);
    return t;
}

// Sichtbare Launcher-/Spielfenster: das Programm ist Gw2-64.exe. Lässt sich der Prozess nicht öffnen (andere Rechte), zählt nur
// ein Fenster, dessen Titel genau "Guild Wars 2" ist. Nie Browser-Tabs oder Ordner, die nur so heißen.
static BOOL CALLBACK enum_gw2(HWND hwnd, LPARAM out) {
    if (!IsWindowVisible(hwnd) || GetWindowTextLengthW(hwnd) == 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    bool hit = false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p) {
        wchar_t path[520];
        DWORD size = 520;
        if (QueryFullProcessImageNameW(p, 0, path, &size)) {
            static const wchar_t TAIL[] = L"\\gw2-64.exe";
            size_t n = wcslen(TAIL);
            hit = size >= n && !_wcsicmp(path + size - n, TAIL);
        }
        CloseHandle(p);
    } else {
        std::wstring t = window_title(hwnd);
        size_t a = 0, b = t.size();
        while (a < b && iswspace(t[a])) a++;
        while (b > a && iswspace(t[b - 1])) b--;
        hit = !_wcsicmp(t.substr(a, b - a).c_str(), L"guild wars 2");
    }
    if (hit) ((std::vector<Window>*)out)->push_back((Window)hwnd);
    return TRUE;
}

// Alle Monitore als Graubild, ox/oy = Ecke des virtuellen Desktops. Bleibt nur im Speicher.
static Gray screenshot(int& ox, int& oy) {
    ox = GetSystemMetrics(SM_XVIRTUALSCREEN);
    oy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = bmp ? SelectObject(mem, bmp) : nullptr;
    bool ok = bmp && BitBlt(mem, 0, 0, w, h, screen, ox, oy, SRCCOPY);
    Gray g;
    if (ok) {
        GdiFlush();
        g = Gray(w, h);
        const uint8_t* p = (const uint8_t*)bits;
        for (size_t i = 0; i < g.px.size(); i++, p += 4) g.px[i] = (uint8_t)((p[0] * 1868 + p[1] * 9617 + p[2] * 4899 + 8192) >> 14);
    }
    if (bmp) { SelectObject(mem, old); DeleteObject(bmp); }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (!ok) throw std::runtime_error("OSError('screen grab failed')");
    return g;
}

struct WindowsSystem : System {
    Templates tpl;
    DWORD cursor_error = 0;

    void log(const std::string& msg) override { write_log(msg); }
    double now() override { return GetTickCount64() / 1000.0; }
    void sleep(double s) override { Sleep((DWORD)(s * 1000 + 0.5)); }
    uint32_t tick() override { return GetTickCount(); }
    bool last_input(uint32_t& out) override {
        LASTINPUTINFO i = { sizeof i };
        if (!GetLastInputInfo(&i)) return false;
        out = i.dwTime;
        return true;
    }
    Point cursor() override {
        POINT p;
        if (!GetCursorPos(&p)) return { 0, 0, false };
        return { p.x, p.y, true };
    }
    bool set_cursor(int x, int y) override {
        if (SetCursorPos(x, y)) return true;
        cursor_error = GetLastError();
        return false;
    }
    uint32_t last_error() override { return cursor_error; }
    void mouse_event(uint32_t flags) override { ::mouse_event(flags, 0, 0, 0, 0); }
    void keybd_event(uint8_t vk, uint32_t flags) override { ::keybd_event(vk, 0, flags, 0); }
    bool gw2_running() override {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W e = { sizeof e };
        bool hit = false;
        for (BOOL ok = Process32FirstW(s, &e); ok && !hit; ok = Process32NextW(s, &e)) hit = !_wcsicmp(e.szExeFile, L"Gw2-64.exe");
        CloseHandle(s);
        return hit;
    }
    void launch(const std::wstring& exe) override {
        write_log("Starte " + utf8(exe));
        size_t slash = exe.find_last_of(L"\\/");
        std::wstring dir = slash == std::wstring::npos ? L"." : exe.substr(0, slash + 1);
        std::wstring cmd = L"\"" + exe + L"\"";
        STARTUPINFOW si = { sizeof si };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi))
            throw std::runtime_error("OSError: Start fehlgeschlagen (Fehler " + std::to_string(GetLastError()) + "): " + utf8(exe));
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    std::vector<Window> gw2_windows() override {
        std::vector<Window> out;
        EnumWindows(enum_gw2, (LPARAM)&out);
        return out;
    }
    Window foreground() override { return (Window)GetForegroundWindow(); }
    bool is_iconic(Window w) override { return IsIconic((HWND)w) != 0; }
    void restore(Window w) override { ShowWindow((HWND)w, SW_RESTORE); }
    void raise(Window w, Window before) override {
        HWND h = (HWND)w;
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        DWORD fg = before ? GetWindowThreadProcessId((HWND)before, nullptr) : 0, me = GetCurrentThreadId();
        if (fg && fg != me) AttachThreadInput(me, fg, TRUE);
        SetForegroundWindow(h);
        BringWindowToTop(h);
        if (fg && fg != me) AttachThreadInput(me, fg, FALSE);
    }
    void load_templates(const Settings& cfg) override { tpl = ::load_templates(cfg.images_dir); }
    Scan scan() override {
        int ox, oy;
        Gray g = screenshot(ox, oy);
        Scan r;
        find_buttons(g, tpl, r.login, r.play);
        for (Match* m : { &r.login, &r.play })
            if (m->found) { m->x += ox; m->y += oy; }
        return r;
    }
};

static bool check(WindowsSystem& sys, const Settings& cfg) {
    sys.load_templates(cfg);
    Scan r = sys.scan();
    for (auto& [name, m] : { std::pair<const char*, Match>{ "login", r.login }, { "play", r.play } }) {
        char b[128];
        std::string pos = m.found ? "(" + std::to_string(m.x) + ", " + std::to_string(m.y) + ")" : "None";
        snprintf(b, sizeof b, "%s: score=%.3f pos=%s ", name, m.score, pos.c_str());
        write_log(std::string(b) + (m.score >= cfg.threshold ? "<- würde klicken" : ""));
    }
    return true;
}

static std::string object_name(HANDLE h) {
    wchar_t buf[256] = L"";
    DWORD n;
    if (GetUserObjectInformationW(h, UOI_NAME, buf, sizeof buf, &n)) return utf8(buf);
    return "<Fehler " + std::to_string(GetLastError()) + ">";
}

static std::string yes_no(bool b) { return b ? "True" : "False"; }

static bool diag(WindowsSystem& sys, const Settings& cfg) {
    write_log("Fensterstation='" + object_name(GetProcessWindowStation()) + "', Desktop='" + object_name(GetThreadDesktop(GetCurrentThreadId())) + "'");

    HANDLE tok;
    DWORD n = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        for (auto& [label, cls] : { std::pair<const char*, TOKEN_INFORMATION_CLASS>{ "Elevation (1=erhöht)", TokenElevation },
                                    { "Elevation-Typ (1=Standard 2=voll 3=eingeschränkt)", TokenElevationType } }) {
            DWORD v = 0;
            GetTokenInformation(tok, cls, &v, sizeof v, &n);
            write_log(std::string(label) + ": " + std::to_string(v));
        }
        alignas(TOKEN_MANDATORY_LABEL) BYTE buf[256];
        if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof buf, &n)) {
            PSID sid = ((TOKEN_MANDATORY_LABEL*)buf)->Label.Sid;
            DWORD rid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
            char b[128];
            snprintf(b, sizeof b, "Integritätsstufe: 0x%lX (0x2000=mittel, 0x3000=hoch, 0x4000=System)", rid);
            write_log(b);
        }
        CloseHandle(tok);
    }
    BOOL injob = FALSE;
    IsProcessInJob(GetCurrentProcess(), nullptr, &injob);
    write_log("Prozess in einem Job-Objekt: " + yes_no(injob != 0));

    POINT pt = {};
    GetCursorPos(&pt);
    int x0 = pt.x, y0 = pt.y;
    SetLastError(0);
    BOOL ok = SetCursorPos(x0 + 7, y0 + 7);
    DWORD err = ok ? 0 : GetLastError();
    GetCursorPos(&pt);
    write_log("SetCursorPos: Rückgabe=" + std::to_string(ok) + ", Fehler=" + std::to_string(err) + ", Cursor " + std::to_string(x0) + "," +
              std::to_string(y0) + " -> " + std::to_string(pt.x) + "," + std::to_string(pt.y));
    SetCursorPos(x0, y0);

    write_log("Vordergrundfenster: '" + utf8(window_title(GetForegroundWindow())) + "'");
    std::vector<Window> wins = sys.gw2_windows();
    write_log("GW2-Fenster gefunden: " + std::to_string(wins.size()));
    for (Window w : wins) {
        HWND h = (HWND)w;
        RECT r = {};
        GetWindowRect(h, &r);
        write_log("  '" + utf8(window_title(h)) + "' sichtbar=" + yes_no(IsWindowVisible(h) != 0) + " minimiert=" + yes_no(IsIconic(h) != 0) +
                  " Rect=(" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom) + ")");
    }
    Flow(sys, cfg).focus_gw2();
    Sleep(500);
    write_log("Vordergrund nach focus_gw2: '" + utf8(window_title(GetForegroundWindow())) + "'");
    return true;
}

int wmain(int argc, wchar_t** argv) {
    std::wstring entry = argc == 2 ? argv[1] : L"";
    if (entry != L"start" && entry != L"diag" && entry != L"check") return 2;
    g_entry = entry == L"start" ? "start" : entry == L"diag" ? "diag" : "check";
    env(L"SET_LOG_FILE", g_log_file);
    try {
        Settings cfg = read_settings();
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) throw std::runtime_error("OSError('CoInitialize')");
        if (FAILED(SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE))) SetProcessDPIAware();   // echte Pixelkoordinaten
        WindowsSystem sys;
        if (entry == L"check") return check(sys, cfg) ? 0 : 1;
        if (entry == L"diag") return diag(sys, cfg) ? 0 : 1;
        std::string res = Flow(sys, cfg).run();
        write_log("Ergebnis: " + res);
        return res == "ok" || res == "already-running" ? 0 : 1;
    } catch (const std::exception& e) {
        write_log(std::string("FEHLER: ") + e.what());
        return 2;
    }
}
