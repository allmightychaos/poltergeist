// Test-Add-on: gibt seine Umgebung zurück und spielt Fehlerfälle durch. Wird nur von test_native.py gebaut.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    const char* a = argc > 1 ? argv[1] : "";
    static char buf[8][256];
    int used = 0;
    auto env = [&](const wchar_t* n) -> const char* {   // UTF-8, getenv() liefert die ANSI-Codepage
        wchar_t v[128];
        if (!GetEnvironmentVariableW(n, v, 128)) return "-";
        char* out = buf[used++];
        WideCharToMultiByte(CP_UTF8, 0, v, -1, out, 256, nullptr, nullptr);
        return out;
    };
    if (!strcmp(a, "echo")) {
        printf("200 {\"set\": \"%s\", \"arg\": \"%s\", \"evil\": \"%s\", \"token\": \"%s\"}\nnachtrag\n", env(L"SET_FARBE"), env(L"ARG_X"), env(L"EVIL"), env(L"SET_TOKEN"));
    } else if (!strcmp(a, "late")) {   // Antwort sofort, Arbeit danach
        puts("202 {\"status\": \"started\"}"); fflush(stdout); Sleep(1500); puts("spaet fertig");
    } else if (!strcmp(a, "status") && !strncmp(env(L"SET_FARBE"), "zahl:", 5)) {   // beliebiger Text an der Stelle einer Zahl
        printf("200 {\"zahl\": %s}\n", buf[0] + 5);
    } else if (!strcmp(a, "status")) puts(strcmp(env(L"SET_FARBE"), "luege") ? "200 {\"farbe\": \"blau\"}" : "200 {\"enabled\": false, \"farbe\": \"blau\"}");
    else if (!strcmp(a, "garbage")) puts("kein json");
    else if (!strcmp(a, "user")) Sleep(3000);   // lang genug, dass Tests den Zustand "busy" sicher sehen
    else if (!strcmp(a, "setup")) return atoi(env(L"SET_CODE"));   // Einrichten: Ergebnis steht in den Einstellungen
    return 0;
}
