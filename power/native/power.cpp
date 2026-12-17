// power-Add-on: herunterfahren, Energiesparmodus, abmelden. Gestartet vom Kern (der prüft den Token).
//   power.exe shutdown   als SYSTEM, geht auch vor dem Login
//   power.exe sleep      als SYSTEM, Standby (nicht Ruhezustand), Aufwecken per WoL bleibt erlaubt
//   power.exe logoff     in der Sitzung des Benutzers, denn Windows meldet die eigene Sitzung ab
//   power.exe lock       in der Sitzung des Benutzers, sperrt den Bildschirm
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <powrprof.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static bool setting(const wchar_t* name) {
    wchar_t v[8] = L"";
    GetEnvironmentVariableW(name, v, 8);
    return !wcscmp(v, L"true");
}

static void enable_shutdown_privilege() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return;
    TOKEN_PRIVILEGES p = { 1 };
    p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &p.Privileges[0].Luid)) AdjustTokenPrivileges(tok, FALSE, &p, 0, nullptr, nullptr);
    CloseHandle(tok);
}

static int shutdown() {
    enable_shutdown_privilege();
    if (!InitiateSystemShutdownExW(nullptr, nullptr, 0, setting(L"SET_FORCE"), FALSE, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED)) {
        DWORD err = GetLastError();
        // Faehrt schon herunter (z. B. zweimal gedrueckt): das Ziel ist erreicht, kein Fehler
        if (err != ERROR_SHUTDOWN_IN_PROGRESS && err != ERROR_SHUTDOWN_IS_SCHEDULED) {
            printf("500 {\"error\": \"shutdown_failed\", \"code\": %lu}\n", err);
            return 1;
        }
    }
    puts("202 {\"status\": \"started\"}");
    return 0;
}

static int sleep() {
    puts("202 {\"status\": \"started\"}");
    fflush(stdout);
    wchar_t v[8] = L"2";
    GetEnvironmentVariableW(L"SET_SLEEP_DELAY", v, 8);
    Sleep((DWORD)_wtoi(v) * 1000);   // damit die HTTP-Antwort noch rausgeht
    enable_shutdown_privilege();
    if (!SetSuspendState(FALSE, FALSE, FALSE)) {   // kehrt erst nach dem Aufwachen zurück
        printf("FEHLER: Energiesparmodus abgelehnt (Fehler %lu)\n", GetLastError());
        return 1;
    }
    puts("wieder aufgewacht");
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"shutdown")) return shutdown();
    if (argc == 2 && !wcscmp(argv[1], L"sleep")) return sleep();
    if (argc == 2 && !wcscmp(argv[1], L"logoff"))   // Exit-Code = Windows-Fehler, steht im Log des Kerns
        return ExitWindowsEx(EWX_LOGOFF | (setting(L"SET_FORCE") ? EWX_FORCE : 0), SHTDN_REASON_FLAG_PLANNED) ? 0 : (int)GetLastError();
    if (argc == 2 && !wcscmp(argv[1], L"lock")) return LockWorkStation() ? 0 : (int)GetLastError();
    puts("404 {\"error\": \"not found\"}");
    return 1;
}
