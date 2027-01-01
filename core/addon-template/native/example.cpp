// Example add-on for Poltergeist. See ADDONS.md.
//   example.exe greet    (SET_GREETING, ARG_NAME optional)
//   example.exe status   {"on_battery": false}
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>

static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// JSON string literal. The answer must stay on one line, so control characters are escaped too.
static std::string quoted(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char t[8]; sprintf_s(t, "\\u%04x", c); o += t; }
        else o += (char)c;
    }
    return o + "\"";
}

// Environment variable with at most 64 characters. false = longer. Missing or empty: out stays unchanged.
static bool env(const wchar_t* name, std::wstring& out) {
    wchar_t v[65];
    DWORD n = GetEnvironmentVariableW(name, v, 65);
    if (n >= 65) return false;
    if (n) out.assign(v, n);
    return true;
}

// First line of stdout: "<HTTP code> <JSON>". Flush it if the program goes on working afterwards.
static int answer(int code, const std::string& json) {
    printf("%d %s\n", code, json.c_str());
    fflush(stdout);
    return code < 400 ? 0 : 1;
}

static int greet() {
    std::wstring greeting = L"Hello", name = L"world";
    env(L"SET_GREETING", greeting);   // too long: keep the default
    bool ok = env(L"ARG_NAME", name);   // comes from the network: check it
    for (wchar_t c : name) ok = ok && c >= 0x20 && c != 0x7F;
    if (!ok) return answer(400, "{\"error\": \"bad_name\"}");
    return answer(200, "{\"status\": \"ok\", \"message\": " + quoted(utf8(greeting + L", " + name + L"!")) + "}");
}

static int status() {
    SYSTEM_POWER_STATUS p = {};
    bool battery = GetSystemPowerStatus(&p) && p.ACLineStatus == 0;
    return answer(200, std::string("{\"on_battery\": ") + (battery ? "true" : "false") + "}");
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"greet")) return greet();
    if (argc == 2 && !wcscmp(argv[1], L"status")) return status();
    return answer(404, "{\"error\": \"not found\"}");
}
