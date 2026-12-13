// powerplan-Add-on: Windows-Energieplan umschalten und den aktiven Plan melden. Gestartet vom Kern.
//   powerplan.exe status                   {"active": "high", "plans": [{"id", "name"}, ..]}
//   powerplan.exe set    (ARG_PLAN=high)   Kurzname oder GUID
// Die drei Windows-Standardpläne haben feste Kurznamen, weil ihr Anzeigename von der Sprache abhängt.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <powrprof.h>
#include <cstdio>
#include <string>
#include <vector>

struct Plan { GUID guid; std::string id, name; };
static const struct { const wchar_t* guid; const char* id; } KNOWN[] = {
    { L"{8C5E7FDA-E8BF-4A96-9A85-A6E23A8C635C}", "high" },
    { L"{381B4222-F694-41F0-9685-FF5BB260DF2E}", "balanced" },
    { L"{A1841308-3541-4FAB-BC81-F71556F20B4A}", "saver" } };

static std::string utf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    s.resize(n ? n - 1 : 0);
    return s;
}
static std::string quoted(const std::string& s) {
    std::string o = "\"";
    for (char c : s) if ((unsigned char)c >= 0x20) { if (c == '"' || c == '\\') o += '\\'; o += c; }
    return o + "\"";
}

static std::vector<Plan> plans() {
    std::vector<Plan> out;
    Plan p;
    for (ULONG i = 0;; i++) {
        DWORD n = sizeof p.guid;
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, i, (UCHAR*)&p.guid, &n)) break;
        wchar_t g[40], name[256] = L"";
        StringFromGUID2(p.guid, g, 40);
        p.id = utf8(g).substr(1, 36);
        for (char& c : p.id) c = (char)tolower(c);
        for (auto& k : KNOWN) if (!_wcsicmp(k.guid, g)) p.id = k.id;
        n = sizeof name;
        PowerReadFriendlyName(nullptr, &p.guid, nullptr, nullptr, (UCHAR*)name, &n);
        p.name = utf8(name);
        out.push_back(p);
    }
    return out;
}

static int status() {
    GUID* active = nullptr;
    PowerGetActiveScheme(nullptr, &active);
    std::string a = "null", list;
    for (auto& p : plans()) {
        if (active && p.guid == *active) a = quoted(p.id);
        list += (list.empty() ? "" : ", ") + ("{\"id\": " + quoted(p.id)) + ", \"name\": " + quoted(p.name) + "}";
    }
    LocalFree(active);
    printf("200 {\"active\": %s, \"plans\": [%s]}\n", a.c_str(), list.c_str());
    return 0;
}

static int set() {
    wchar_t w[64] = L"";
    GetEnvironmentVariableW(L"ARG_PLAN", w, 64);
    std::string want = utf8(w), ids;
    for (auto& p : plans()) {
        if (!_stricmp(p.id.c_str(), want.c_str())) {
            DWORD e = PowerSetActiveScheme(nullptr, &p.guid);
            if (e) { printf("500 {\"error\": \"set_failed\", \"code\": %lu}\n", e); return 1; }
            printf("200 {\"status\": \"ok\", \"active\": %s}\nEnergieplan: %s\n", quoted(p.id).c_str(), p.name.c_str());
            return 0;
        }
        ids += (ids.empty() ? "" : ", ") + quoted(p.id);
    }
    printf("400 {\"error\": \"unknown_plan\", \"plans\": [%s]}\n", ids.c_str());
    return 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"status")) return status();
    if (argc == 2 && !wcscmp(argv[1], L"set")) return set();
    puts("404 {\"error\": \"not found\"}");
    return 1;
}
