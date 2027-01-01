#include "app.h"
#include <algorithm>
#include <mutex>
#include <map>
#include <utility>

static std::wstring g_data, g_log;
static std::mutex g_log_lock;
static const DWORD LOG_MAX = 1 << 20;

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string narrow(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string o(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), o.data(), n, nullptr, nullptr);
    return o;
}

std::wstring exe_path() {
    wchar_t p[1024];
    return std::wstring(p, GetModuleFileNameW(nullptr, p, 1024));
}
std::wstring exe_dir() {
    std::wstring s = exe_path();
    return s.substr(0, s.find_last_of(L'\\'));
}
std::wstring data_dir() {
    if (!g_data.empty()) return g_data;
    wchar_t p[512];
    DWORD n = GetEnvironmentVariableW(L"ProgramData", p, 512);
    return (n ? std::wstring(p, n) : std::wstring(L"C:\\ProgramData")) + L"\\" APP_NAME;
}
void set_data_dir(const std::wstring& dir) { g_data = dir; }
bool data_dir_custom() { return !g_data.empty(); }
bool lang_de() {
    static int de = -1;   // einmal ermittelt
    if (de < 0) {
        wchar_t v[8] = L"";
        if (data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_LANG", v, 8) && (!wcscmp(v, L"de") || !wcscmp(v, L"en"))) de = !wcscmp(v, L"de");
        else de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    }
    return de;
}
std::wstring mtext(const Json& m, const char* key, const std::string& fallback) {
    std::string en = lang_de() ? "" : m.str(std::string(key) + "_en");
    return widen(en.empty() ? m.str(key, fallback) : en);
}
std::wstring addons_dir() { return exe_dir() + L"\\addons"; }

bool read_file(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char buf[4096];
    DWORD n = 0;
    BOOL ok;
    DWORD err = 0;
    while ((ok = ReadFile(h, buf, sizeof buf, &n, nullptr)) && n) {
        if (out.size() + n > (1 << 20)) { ok = FALSE; err = ERROR_FILE_TOO_LARGE; out.clear(); break; }   // größer als 1 MB: scheitern, nie still abschneiden
        out.append(buf, n);
    }
    if (!ok && !err) err = GetLastError();
    CloseHandle(h);
    SetLastError(err);
    return ok != FALSE;
}
bool write_file(const std::wstring& path, const std::string& text) {
    std::wstring tmp = path + L".neu";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr) && n == text.size() && FlushFileBuffers(h);   // der Strom kann ausfallen
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

// Sperrdatei statt benanntem Mutex: im Datenordner dürfen nur SYSTEM und Administratoren Dateien anlegen, ein Benutzer kann sie also
// nicht besetzen. Sie verschwindet mit dem Schließen. Gewartet wird nur, solange jemand anderes sie hält.
HANDLE lock_config(DWORD wait_ms) {
    std::wstring path = data_dir() + L"\\config.lock";
    ULONGLONG end = GetTickCount64() + wait_ms;
    for (;;) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
        DWORD e = GetLastError();
        if ((e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) || GetTickCount64() >= end) return nullptr;
        Sleep(50);
    }
}
void unlock_config(HANDLE h) { if (h) CloseHandle(h); }

void log_to(const std::wstring& path) { g_log = path; }
void log(const std::string& msg) {
    if (g_log.empty()) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char ts[32];
    sprintf_s(ts, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::string line = ts + msg;
    for (char& c : line) if (c == '\n' || c == '\r') c = ' ';   // keine untergeschobenen Log-Zeilen
    line += "\r\n";
    std::lock_guard<std::mutex> l(g_log_lock);
    WIN32_FILE_ATTRIBUTE_DATA a;   // über 1 MB: das alte Log wird zu .alt (ersetzt das vorige), das neue beginnt leer
    if (GetFileAttributesExW(g_log.c_str(), GetFileExInfoStandard, &a) && (a.nFileSizeHigh || a.nFileSizeLow > LOG_MAX))
        MoveFileExW(g_log.c_str(), (g_log + L".alt").c_str(), MOVEFILE_REPLACE_EXISTING);
    HANDLE h = CreateFileW(g_log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n;
    WriteFile(h, line.data(), (DWORD)line.size(), &n, nullptr);
    CloseHandle(h);
}

static bool simple_name(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

UINT_PTR data_tag() {   // je Datenordner ein eigenes Fenster: mit --data stört es das echte nicht
    unsigned long long h = 1469598103934665603ULL;
    for (wchar_t c : data_dir()) h = (h ^ (unsigned long long)towlower(c)) * 1099511628211ULL;
    return (UINT_PTR)h;
}

// Was an einem Manifest nicht stimmt ("" = in Ordnung). Ab 1.0 steht das Format fest, deshalb streng; unbekannte Felder bleiben erlaubt.
static std::string manifest_error(const Json& m) {
    if (m.type != Json::Obj) return "es ist kein Objekt";
    std::string exe = m.str("exe");
    if (exe.empty() || exe.find_first_of("\\/:\"") != std::string::npos) return "exe fehlt oder ist kein Dateiname ohne Pfad";   // nur eine exe im eigenen Ordner
    const Json* acts = m.find("actions");
    if (!acts) return "";
    if (acts->type != Json::Obj) return "actions muss ein Objekt sein";
    for (size_t i = 0; i < acts->k.size(); i++) {
        const Json& d = acts->a[i];
        std::string at = "Aktion '" + acts->k[i] + "', ";
        auto either = [&](const char* k, const char* x, const char* y) { auto v = d.find(k); return !v || (v->type == Json::Str && (v->s == x || v->s == y)); };
        if (!simple_name(acts->k[i])) return at + "Name darf nur a-z 0-9 _ - enthalten (höchstens 32)";
        if (acts->k[i] == "setup" || acts->k[i] == "status") return at + "Name ist reserviert";   // sonst übers Netz als SYSTEM startbar
        if (d.type != Json::Obj) return at + "muss ein Objekt sein";
        if (!either("run_as", "system", "user")) return at + "run_as muss \"system\" oder \"user\" sein";
        if (!either("auth", "token", "challenge")) return at + "auth muss \"token\" oder \"challenge\" sein";
        if (auto v = d.find("rate_limit"); v && (v->type != Json::Num || v->s.find_first_not_of("0123456789") != std::string::npos)) return at + "rate_limit muss eine ganze Zahl ab 0 sein";
        if (auto v = d.find("hidden"); v && v->type != Json::Bool) return at + "hidden muss true oder false sein";
    }
    return "";
}

std::vector<Addon> scan_addons() {
    std::vector<Addon> out;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((addons_dir() + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        Addon a;
        a.name = narrow(f.cFileName);
        a.dir = addons_dir() + L"\\" + f.cFileName;
        std::string text;
        if (f.cFileName[0] == L'.' || !read_file(a.dir + L"\\addon.json", text)) continue;   // mit Punkt: Arbeitsordner (.update-alt, .auspacken, .alt)
        std::string why = !simple_name(a.name) ? "Ordnername darf nur a-z 0-9 _ - enthalten (höchstens 32)"
                        : !Json::parse(text, a.manifest) ? "kein gültiges JSON (UTF-8)" : manifest_error(a.manifest);
        {   // ein fehlerhaftes Add-on wird nur übersprungen; gemeldet wird einmal je Grund, nicht bei jeder Anfrage
            static std::map<std::string, std::string> broken;
            static std::mutex broken_lock;
            std::lock_guard<std::mutex> l(broken_lock);
            if (why.empty()) broken.erase(a.name);
            else if (std::exchange(broken[a.name], why) != why) log("FEHLER: addon.json von '" + a.name + "': " + why + ", Add-on übersprungen");
        }
        if (!why.empty()) continue;
        out.push_back(std::move(a));
    } while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const Addon& x, const Addon& y) { return x.name < y.name; });
    return out;
}
