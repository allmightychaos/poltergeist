// unlock-Add-on: tippt die Windows-Hello-PIN auf den Sperrbildschirm. Läuft als SYSTEM, gestartet vom Kern
// (der prüft Token, Challenge-Response und Rate-Limit).
//   unlock.exe unlock   gesperrt? -> Antwort an den Kern, dann Helfer starten
//   unlock.exe setup    Fenster zum Hinterlegen der PIN (pin_dialog.cpp), braucht Adminrechte
//   unlock.exe type     Helfer auf dem Desktop winsta0\winlogon: liest die PIN selbst, genau EIN Versuch
// Mechanik in einem Proof of Concept auf Windows 11 erprobt. Die PIN steht nie im Log, in der Ausgabe oder in der Kommandozeile.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dpapi.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <string>

int pin_dialog();

// Exit-Codes des Helfers: Handles lassen sich nicht in eine andere Sitzung vererben, also meldet er sich so zurück
enum { OK, NO_PIN_FILE, BAD_PIN, NO_DESKTOP, NO_WINLOGON, KEY_REJECTED, DESKTOP_CHANGED };
static const char* const TEXT[] = {
    "PIN getippt", "PIN-Datei nicht lesbar", "PIN enthält andere Zeichen als Ziffern, nichts getippt",
    "kein Zugriff auf den Eingabe-Desktop, nichts getippt", "kein Wechsel auf das PIN-Feld (Winlogon), nichts getippt",
    "Taste abgewiesen, Abbruch", "Eingabe-Desktop ist nicht mehr der Sperrbildschirm (von Hand entsperrt?), Abbruch" };

static bool locked() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e = { sizeof e };
    bool hit = false;
    for (BOOL ok = Process32FirstW(s, &e); ok && !hit; ok = Process32NextW(s, &e)) hit = !_wcsicmp(e.szExeFile, L"LogonUI.exe");
    CloseHandle(s);
    return hit;
}

// DPAPI-Blob (Machine-Scope) der PIN, geschrieben von pin_dialog.cpp
static bool load_pin(const wchar_t* path, char (&pin)[64], DWORD& len) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BYTE raw[4096];
    DWORD n = 0;
    BOOL ok = ReadFile(h, raw, sizeof raw, &n, nullptr);
    CloseHandle(h);
    DATA_BLOB in = { n, raw }, out = {};
    if (!ok || !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    len = out.cbData;
    if (len <= sizeof pin) memcpy(pin, out.pbData, len);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

// Thread an den aktuellen Eingabe-Desktop hängen (wechselt beim Sperren zwischen Default und Winlogon)
static std::wstring attach_input_desktop() {
    HDESK d = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!d) return L"";
    if (!SetThreadDesktop(d)) { CloseDesktop(d); return L""; }
    wchar_t name[256] = L"";
    DWORD n;
    GetUserObjectInformationW(d, UOI_NAME, name, sizeof name, &n);
    return name;
}

// nur_winlogon: Ziffern und Enter nur tippen, solange der Eingabe-Desktop "Winlogon" ist und der Sperrbildschirm läuft (sonst landet die PIN
// in einem normalen Fenster; die Windows-Abfrage "Benutzerkontensteuerung" nutzt denselben Desktop, aber ohne LogonUI.exe)
static int send_key(WORD vk, bool nur_winlogon = false) {
    std::wstring d = attach_input_desktop();
    if (nur_winlogon && (_wcsicmp(d.c_str(), L"Winlogon") || !locked())) return DESKTOP_CHANGED;
    INPUT i = {};
    i.type = INPUT_KEYBOARD;
    i.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    for (DWORD flags : { (DWORD)KEYEVENTF_SCANCODE, (DWORD)(KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP) }) {
        i.ki.dwFlags = flags;
        if (SendInput(1, &i, sizeof i) != 1) return KEY_REJECTED;
        Sleep(30);
    }
    return OK;
}

static int type_pin() {
    wchar_t path[512] = L"", enter[8] = L"";
    GetEnvironmentVariableW(L"SET_PIN_FILE", path, 512);
    GetEnvironmentVariableW(L"SET_PRESS_ENTER", enter, 8);
    char pin[64];
    DWORD len = 0;
    if (!load_pin(path, pin, len)) return NO_PIN_FILE;
    int result = len == 0 || len > 12 ? BAD_PIN : OK;
    for (DWORD i = 0; !result && i < len; i++) if (pin[i] < '0' || pin[i] > '9') result = BAD_PIN;

    if (!result && attach_input_desktop().empty()) result = NO_DESKTOP;
    if (!result) {
        send_key(VK_SPACE);   // wird mit Fehler 5 abgewiesen, das PIN-Feld kommt trotzdem (gemessen auf Windows 11)
        ULONGLONG until = GetTickCount64() + 5000;
        std::wstring d = attach_input_desktop();
        while (_wcsicmp(d.c_str(), L"Winlogon") && GetTickCount64() < until) { Sleep(200); d = attach_input_desktop(); }
        if (_wcsicmp(d.c_str(), L"Winlogon")) result = NO_WINLOGON;
    }
    if (!result) {
        Sleep(1000);          // PIN-Feld bekommt den Fokus
        for (DWORD i = 0; !result && i < len; i++) {
            result = send_key((WORD)pin[i], true);
            Sleep(100);
        }
        if (!result && !wcscmp(enter, L"true")) result = send_key(VK_RETURN, true);
    }
    SecureZeroMemory(pin, sizeof pin);
    return result;
}

static void enable(HANDLE tok, const wchar_t* name) {
    TOKEN_PRIVILEGES p = { 1 };
    p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(nullptr, name, &p.Privileges[0].Luid)) AdjustTokenPrivileges(tok, FALSE, &p, 0, nullptr, nullptr);
}

// Startet "unlock.exe type" als SYSTEM in der Konsolen-Sitzung auf winsta0\winlogon
static int run_helper() {
    DWORD session = WTSGetActiveConsoleSessionId();
    HANDLE tok, dup;
    if (session == 0xFFFFFFFF) { puts("keine aktive Konsolen-Sitzung"); return 1; }
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &tok)) { printf("OpenProcessToken fehlgeschlagen (%lu)\n", GetLastError()); return 1; }
    for (auto p : { SE_TCB_NAME, SE_ASSIGNPRIMARYTOKEN_NAME, SE_INCREASE_QUOTA_NAME }) enable(tok, p);
    if (!DuplicateTokenEx(tok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &dup)) { printf("DuplicateTokenEx fehlgeschlagen (%lu)\n", GetLastError()); return 1; }
    if (!SetTokenInformation(dup, TokenSessionId, &session, sizeof session)) { printf("Sitzungswechsel fehlgeschlagen (%lu), SYSTEM noetig\n", GetLastError()); return 1; }

    wchar_t exe[1024], desktop[] = L"winsta0\\winlogon";
    GetModuleFileNameW(nullptr, exe, 1024);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" type";
    STARTUPINFOW si = { sizeof si };
    si.lpDesktop = desktop;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessAsUserW(dup, exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        printf("Helfer nicht startbar (%lu)\n", GetLastError());
        return 1;
    }
    DWORD code = 99;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &code);
    if (code < _countof(TEXT)) puts(TEXT[code]);
    else printf("Helfer beendet, Exit-Code %lu\n", code);
    return code != OK;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"type")) return type_pin();
    if (argc == 2 && !wcscmp(argv[1], L"setup")) return pin_dialog();
    if (argc != 2 || wcscmp(argv[1], L"unlock")) { puts("404 {\"error\": \"not found\"}"); return 1; }
    if (!locked()) { puts("200 {\"status\": \"not_locked\"}"); return 0; }
    puts("202 {\"status\": \"started\"}");
    fflush(stdout);
    return run_helper();
}
