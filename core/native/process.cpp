// Add-on-Programme starten: mit den Rechten des Hosts (Antwort über stdout) oder in der Sitzung des Benutzers.
#include "app.h"
#include <tlhelp32.h>
#include <userenv.h>
#include <wtsapi32.h>
#include <memory>
#include <thread>

bool process_running(const std::wstring& exe) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e = { sizeof e };
    bool hit = false;
    for (BOOL ok = Process32FirstW(s, &e); ok && !hit; ok = Process32NextW(s, &e)) hit = !_wcsicmp(e.szExeFile, exe.c_str());
    CloseHandle(s);
    return hit;
}

// Umgebungsblock kopieren und um vars ergänzen. Fremde SET_/ARG_-Variablen fliegen raus, Werte mit NUL auch:
// sonst könnte ein Wert weitere Variablen einschleusen.
static std::vector<wchar_t> make_env(const wchar_t* base, const Vars& vars) {
    std::vector<wchar_t> out;
    for (const wchar_t* p = base; p && *p; p += wcslen(p) + 1)
        if (_wcsnicmp(p, L"SET_", 4) && _wcsnicmp(p, L"ARG_", 4)) out.insert(out.end(), p, p + wcslen(p) + 1);
    for (auto& [k, v] : vars) {
        if (v.find('\0') != std::string::npos) continue;
        std::wstring w = widen(k + "=" + v);
        out.insert(out.end(), w.c_str(), w.c_str() + w.size() + 1);
    }
    out.push_back(0);
    if (out.size() == 1) out.push_back(0);
    return out;
}

static std::wstring command(const Addon& a, const std::string& action) {
    return L"\"" + a.dir + L"\\" + widen(a.manifest.str("exe")) + L"\" " + widen(action);
}

// Protokoll: erste Zeile von stdout = "<HTTP-Code> <JSON>" und geht sofort als Antwort raus, alle weiteren Zeilen landen
// im Log. Das Programm darf nach der ersten Zeile weiterarbeiten.
Reply run_system(const Addon& a, const std::string& action, const Vars& vars, DWORD timeout_ms) {
    Reply r;
    r.body["error"] = "addon_failed";
    std::string tag = "[" + a.name + "] ";
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    // Nur genau diese zwei Handles vererben, sonst halten parallel gestartete Add-ons fremde Pipes offen
    HANDLE inherit[] = { wr, nul };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> attr(size);
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attr.data();
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, nullptr, nullptr);

    wchar_t* own = GetEnvironmentStringsW();
    auto env = make_env(own, vars);
    FreeEnvironmentStringsW(own);
    std::wstring cmd = command(a, action);
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                             env.data(), a.dir.c_str(), &si.StartupInfo, &pi);
    DWORD err = GetLastError();
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(wr);
    CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        log(tag + action + ": Start fehlgeschlagen (Fehler " + std::to_string(err) + ")");
        return r;
    }
    CloseHandle(pi.hThread);

    struct Shared {
        std::string first;
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Shared() { CloseHandle(ready); }
    };
    auto sh = std::make_shared<Shared>();
    std::thread([rd, sh, tag] {
        std::string line;
        bool first = true;
        auto emit = [&] {
            while (!line.empty() && line.back() == '\r') line.pop_back();
            if (first) { sh->first = line; first = false; SetEvent(sh->ready); }
            else if (!line.empty()) log(tag + line);
            line.clear();
        };
        char buf[1024];
        DWORD n;
        while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n)
            for (DWORD i = 0; i < n; i++) {
                if (buf[i] == '\n') emit();
                else if (line.size() < 65536) line += buf[i];
            }
        if (first || !line.empty()) emit();
        CloseHandle(rd);
    }).detach();

    if (WaitForSingleObject(sh->ready, timeout_ms) != WAIT_OBJECT_0) {
        log(tag + action + ": keine Antwort, Programm wird beendet");
        TerminateProcess(pi.hProcess, 1);
    } else {
        int code = atoi(sh->first.c_str());
        size_t sp = sh->first.find(' ');
        Json body;
        if (code >= 200 && code <= 599 && sp != std::string::npos && Json::parse(sh->first.substr(sp + 1), body) && body.type == Json::Obj) {
            r.code = code;
            r.body = std::move(body);
        } else log(tag + action + ": ungültige Antwort: " + sh->first.substr(0, 200));
    }
    CloseHandle(pi.hProcess);
    return r;
}

// Bei Admin-Konten (UAC) liefert WTSQueryUserToken das erhöhte Token. Add-ons sollen wie normale Programme laufen
// -> verknüpftes eingeschränktes Token. nullptr: lieber nicht starten als mit Adminrechten.
static HANDLE normal_user_token(HANDLE tok) {
    TOKEN_ELEVATION_TYPE kind;
    DWORD n;
    if (GetTokenInformation(tok, TokenElevationType, &kind, sizeof kind, &n) && kind != TokenElevationTypeFull) return tok;
    TOKEN_LINKED_TOKEN linked;
    HANDLE primary = nullptr;
    if (GetTokenInformation(tok, TokenLinkedToken, &linked, sizeof linked, &n)) {
        if (!DuplicateTokenEx(linked.LinkedToken, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &primary)) primary = nullptr;
        CloseHandle(linked.LinkedToken);
    }
    CloseHandle(tok);
    return primary;
}

int run_user(const Addon& a, const std::string& action, const Vars& vars) {
    std::string tag = "[" + a.name + "] " + action + ": ";
    DWORD session = WTSGetActiveConsoleSessionId();
    if (session == 0xFFFFFFFF) { log(tag + "keine aktive Konsolen-Sitzung"); return -1; }
    HANDLE tok = nullptr;
    bool self = false;   // ohne SYSTEM-Recht (Entwicklung): als aktueller Benutzer
    if (!WTSQueryUserToken(session, &tok)) {
        DWORD err = GetLastError();
        if (err != ERROR_PRIVILEGE_NOT_HELD) {
            log(tag + "kein Benutzer angemeldet? (Fehler " + std::to_string(err) + ")");
            return -1;
        }
        self = true;
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &tok);
    } else if (!(tok = normal_user_token(tok))) {
        log(tag + "eingeschränktes Benutzer-Token nicht verfügbar");
        return -1;
    }
    void* base = nullptr;
    if (!CreateEnvironmentBlock(&base, tok, FALSE)) {
        log(tag + "Umgebung des Benutzers nicht lesbar (Fehler " + std::to_string(GetLastError()) + ")");
        CloseHandle(tok);
        return -1;
    }
    auto env = make_env((wchar_t*)base, vars);
    DestroyEnvironmentBlock(base);

    std::wstring cmd = command(a, action);
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si = { sizeof si };
    si.lpDesktop = desktop;
    PROCESS_INFORMATION pi = {};
    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    BOOL ok = self ? CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, flags, env.data(), a.dir.c_str(), &si, &pi)
                   : CreateProcessAsUserW(tok, nullptr, cmd.data(), nullptr, nullptr, FALSE, flags, env.data(), a.dir.c_str(), &si, &pi);
    DWORD err = GetLastError();
    CloseHandle(tok);
    if (!ok) {
        log(tag + "Start fehlgeschlagen (Fehler " + std::to_string(err) + ")");
        return -1;
    }
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, 900000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else { log(tag + "nach 15 Minuten beendet"); TerminateProcess(pi.hProcess, 1); }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

int run_setup(const Addon& a, const Vars& vars) {
    wchar_t* own = GetEnvironmentStringsW();
    auto env = make_env(own, vars);
    FreeEnvironmentStringsW(own);
    std::wstring cmd = command(a, "setup");
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                        env.data(), a.dir.c_str(), &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

int run_hidden(std::wstring cmd) {
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

// Mit tar.exe aus Windows (liest zip, verweigert Pfade mit ".." und absolute Pfade)
bool unpack_zip(const std::wstring& zip, const std::wstring& target) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return run_hidden(L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" + target + L"\"") == 0;
}
