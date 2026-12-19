// Auto-Updates. Installiert wird nur auf Klick, nie von selbst.
//   Host      update_start(): ein Thread wartet ohne Polling auf die Ereignisse "Prüfen" und "Installieren" und auf den Zeitpunkt der automatischen Suche.
//   --update-check          Hilfsprozess (nur er lädt WinHTTP): fragt die Releases ab und schreibt update-check.json im Datenordner.
//   --update-apply ORDNER PID STARTZEIT   Hilfsprozess als SYSTEM: lädt herunter, prüft die Signatur, lässt die neue exe einen Selbsttest
//                           (--selftest) bestehen, tauscht Add-ons und exe aus, startet den Host neu und stellt die alte Fassung zurück,
//                           wenn sich der neue nicht binnen 60 s meldet. PID und STARTZEIT (FILETIME) bezeichnen den Host, der beendet wird.
//   --selftest              neue exe prüft sich selbst (Version, bcrypt, JSON, DLLs): kein Fenster, kein Netz, nichts wird geschrieben.
// Dateien im Datenordner (nur SYSTEM und Administratoren): update-check.json (Ergebnis der Prüfung), update-run.json (Stand der Installation),
// updates\<Version>\ (Downloads). public\update.json ist die einzige Datei, die auch normale Benutzer lesen dürfen (Tray); der Host schreibt sie.
#include "app.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <sddl.h>
#include <aclapi.h>
#include <tlhelp32.h>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
namespace fs = std::filesystem;

// Öffentlicher Schlüssel (ECDSA P-256, X und Y als 128 Hex-Zeichen). Nur mit --data darf die Config "update_pubkey" ihn ersetzen (Tests).
static const char PUBKEY_HEX[] = "a0697b06e31f03e02f69c80424d60539202f245d2577da304eb87be0ae8c77acec011cd4fb1a24c8b7231fb67f078f5db25d36a94e8aecfb0da25a03d82f4933";
// Ersatzschlüssel (Notfall: liegt offline). Eine Signatur mit einem der beiden Schlüssel gilt. Mit --data ersetzt "update_pubkey2" ihn (Tests).
static const char PUBKEY2_HEX[] = "320360cae8a0976fa829b1f8d28e7b41d56d0cc05eb95e6a63f0a9778acd4728d2753abff07f70c91031b9cfe30ceebc11afef59709678d09b539c602aa4350a";
// Quelle: fest im Code. Nur mit --data darf die Config "update_url" sie ersetzen (Tests, dort auch http).
static const wchar_t RELEASES_URL[] = L"https://api.github.com/repos/allmightychaos/poltergeist/releases";
static const wchar_t DOWNLOAD_PREFIX[] = L"https://github.com/allmightychaos/poltergeist/releases/download/";
static const wchar_t NOTES_PREFIX[] = L"https://github.com/allmightychaos/poltergeist/";
static const char SETUP_ASSET[] = "Poltergeist-Setup.exe";
static const unsigned long long EXE_MAX = 5ull << 20, ZIP_MAX = 200ull << 20, SUMS_MAX = 64ull << 10, API_MAX = 2ull << 20;

// Steht in der exe, damit sich die Version einer heruntergeladenen exe prüfen lässt, ohne sie auszuführen
extern const char PG_VERSION_MARKER[];
const char PG_VERSION_MARKER[] = "\x01PGVER\x02" APP_VERSION;
const char* version_marker() { return PG_VERSION_MARKER + 7; }

// ---------------------------------------------------------------- Versionen
struct Ver { int n[3] = {}; std::string pre; bool ok = false; };
static Ver parse_ver(std::string s) {
    Ver v;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    size_t dash = s.find('-');
    if (dash != std::string::npos) {
        v.pre = s.substr(dash + 1);
        s.resize(dash);
        if (v.pre.empty() || v.pre.size() > 20) return v;
        for (char c : v.pre) if (!isalnum((unsigned char)c) && c != '.' && c != '-') return v;
    }
    size_t pos = 0;
    for (int i = 0; i < 3; i++) {
        size_t e = s.find('.', pos);
        std::string part = s.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (part.empty() || part.size() > 4 || (i < 2) != (e != std::string::npos)) return v;
        for (char c : part) if (c < '0' || c > '9') return v;
        v.n[i] = atoi(part.c_str());
        pos = e + 1;
    }
    v.ok = true;
    return v;
}
static std::string ver_str(const Ver& v) {
    return std::to_string(v.n[0]) + "." + std::to_string(v.n[1]) + "." + std::to_string(v.n[2]) + (v.pre.empty() ? "" : "-" + v.pre);
}
static int cmp(const Ver& a, const Ver& b) {   // <0, 0, >0
    for (int i = 0; i < 3; i++) if (a.n[i] != b.n[i]) return a.n[i] < b.n[i] ? -1 : 1;
    if (a.pre.empty() != b.pre.empty()) return a.pre.empty() ? 1 : -1;   // 0.8.0 ist neuer als 0.8.0-rc1
    return a.pre.compare(b.pre);
}

// ---------------------------------------------------------------- Dateien und Einstellungen
static std::wstring dfile(const wchar_t* name) { return data_dir() + L"\\" + name; }
static bool read_json(const std::wstring& path, Json& j) {
    std::string t;
    return read_file(path, t) && Json::parse(t, j) && j.type == Json::Obj;
}
static Json read_cfg() {
    Json c;
    if (!read_json(dfile(L"config.json"), c)) c = Json::object();
    return c;
}
static std::string pubkey_hex(const Json& c) {   // ohne --data immer der einkompilierte Schlüssel
    return data_dir_custom() && c.find("update_pubkey") ? c.str("update_pubkey") : std::string(PUBKEY_HEX);
}
static std::string pubkey2_hex(const Json& c) {
    return data_dir_custom() && c.find("update_pubkey2") ? c.str("update_pubkey2") : std::string(PUBKEY2_HEX);
}
static std::wstring base_url(const Json& c) {
    return data_dir_custom() && !c.str("update_url").empty() ? widen(c.str("update_url")) : std::wstring(RELEASES_URL);
}
static bool download_url_ok(const std::wstring& u, const Json& c) {   // woher Dateien kommen dürfen
    if (!data_dir_custom()) return _wcsnicmp(u.c_str(), DOWNLOAD_PREFIX, wcslen(DOWNLOAD_PREFIX)) == 0 && u.size() < 1024;   // Host, Besitzer und Repo ohne Groß-/Kleinschreibung
    std::wstring b = base_url(c);
    size_t e = b.find(L'/', b.find(L"://") + 3);
    std::wstring origin = b.substr(0, e);
    return u.size() < 1024 && _wcsnicmp(u.c_str(), (origin + L"/").c_str(), origin.size() + 1) == 0;
}
static bool notes_url_ok(const std::wstring& u, const Json& c) {
    return u.size() < 1024 && (data_dir_custom() ? download_url_ok(u, c) : _wcsnicmp(u.c_str(), NOTES_PREFIX, wcslen(NOTES_PREFIX)) == 0);
}
static bool plain_name(const std::string& n) {
    if (n.empty() || n.size() > 64) return false;
    for (char c : n) if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
    return n[0] != '.';
}
static std::wstring sys32(const wchar_t* exe) {
    wchar_t s[MAX_PATH];
    GetSystemDirectoryW(s, MAX_PATH);
    return L"\"" + std::wstring(s) + L"\\" + exe + L"\" ";
}

// ---------------------------------------------------------------- SHA-256, Signatur (bcrypt)
static std::string hexs(const unsigned char* p, size_t n) {
    std::string o;
    char t[3];
    for (size_t i = 0; i < n; i++) { sprintf_s(t, "%02x", p[i]); o += t; }
    return o;
}
static std::string sha_mem(const std::string& s) { return sha256(s); }
static std::string sha_handle(HANDLE h) {   // ab Dateianfang; "" bei Lesefehler
    BCRYPT_HASH_HANDLE hh = nullptr;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hh, nullptr, 0, nullptr, 0, 0)) return "";
    LARGE_INTEGER z = {};
    std::vector<char> buf(1 << 20);
    std::string out;
    bool ok = SetFilePointerEx(h, z, nullptr, FILE_BEGIN) != 0;
    DWORD n;
    BOOL r = TRUE;
    while (ok && (r = ReadFile(h, buf.data(), (DWORD)buf.size(), &n, nullptr)) && n) ok = !BCryptHashData(hh, (PUCHAR)buf.data(), n, 0);
    ok = ok && r;
    unsigned char d[32];
    if (ok && !BCryptFinishHash(hh, d, sizeof d, 0)) out = hexs(d, sizeof d);
    BCryptDestroyHash(hh);
    return out;
}
static std::string sha_file(const std::wstring& path) {   // ganze Datei, ohne Größengrenze von read_file
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string r = sha_handle(h);
    CloseHandle(h);
    return r;
}
static bool verify_signature(const std::string& data, const std::string& sig, const std::string& pub_hex) {
    if (sig.size() != 64 || pub_hex.size() != 128) return false;
    unsigned char blob[8 + 64] = { 'E', 'C', 'S', '1', 32, 0, 0, 0 };   // BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 Byte je Koordinate
    for (size_t i = 0; i < 64; i++) {
        auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        int a = nib(pub_hex[2 * i]), b = nib(pub_hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        blob[8 + i] = (unsigned char)(a * 16 + b);
    }
    unsigned char d[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), d, sizeof d)) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = false;
    if (!BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)) {
        if (!BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, blob, sizeof blob, 0)) {
            ok = BCryptVerifySignature(key, nullptr, d, sizeof d, (PUCHAR)sig.data(), 64, 0) == 0;
            BCryptDestroyKey(key);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return ok;
}
static bool verify_any(const std::string& data, const std::string& sig, const Json& c) {
    return verify_signature(data, sig, pubkey_hex(c)) || verify_signature(data, sig, pubkey2_hex(c));
}
// SHA256SUMS: Zeilen "<64 Hex klein>  <Name>"; jede Abweichung macht die ganze Datei ungültig
static bool parse_sums(const std::string& text, std::map<std::string, std::string>& out) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) return false;   // jede Zeile endet mit LF
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        if (line.size() < 67 || line.compare(64, 2, "  ") != 0 || out.size() >= 200) return false;
        std::string h = line.substr(0, 64), n = line.substr(66);
        for (char c : h) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        if (!plain_name(n) || !out.emplace(n, h).second) return false;
    }
    return !out.empty();
}

// Version einer (geprüften, nie ausgeführten) exe: aus der Markierung, die sie selbst mitbringt
static std::string marker_version(const std::string& bytes) {
    const std::string pre("\x01PGVER\x02", 7);
    std::string found;
    for (size_t p = bytes.find(pre); p != std::string::npos; p = bytes.find(pre, p + 1)) {
        size_t s = p + pre.size(), e = s;
        while (e < bytes.size() && e - s < 32 && bytes[e]) e++;
        std::string v = bytes.substr(s, e - s);
        if (e >= bytes.size() || bytes[e] || !parse_ver(v).ok) continue;   // die Zeichenfolge im eigenen Code ist kein Treffer
        if (!found.empty() && found != v) return "";
        found = v;
    }
    return found;
}

// ---------------------------------------------------------------- WinHTTP (nur in den Hilfsprozessen; die DLL ist verzögert geladen)
struct WH {
    HINTERNET h = nullptr;
    WH(HINTERNET x = nullptr) : h(x) {}
    ~WH() { if (h) WinHttpCloseHandle(h); }
    WH(const WH&) = delete;
    WH& operator=(const WH&) = delete;
};
static bool http_get(const std::wstring& url, bool api, unsigned long long limit, const std::function<bool(const char*, DWORD)>& sink, std::string& err) {
    wchar_t host[256], path[2048], extra[1024];
    URL_COMPONENTS u = { sizeof u };
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    u.lpszExtraInfo = extra; u.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) { err = "url"; return false; }
    bool https = u.nScheme == INTERNET_SCHEME_HTTPS;
    if (!https && !(data_dir_custom() && u.nScheme == INTERNET_SCHEME_HTTP)) { err = "scheme"; return false; }
    std::wstring ua = L"Poltergeist/" + widen(APP_VERSION);
    WH s(WinHttpOpen(ua.c_str(), 4 /*WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY*/, nullptr, nullptr, 0));
    if (!s.h) s.h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s.h) { err = "open"; return false; }
    WinHttpSetTimeouts(s.h, 10000, 10000, 30000, 30000);
    WH c(WinHttpConnect(s.h, std::wstring(host, u.dwHostNameLength).c_str(), u.nPort, 0));
    if (!c.h) { err = "connect"; return false; }
    std::wstring target = std::wstring(path, u.dwUrlPathLength) + std::wstring(extra, u.dwExtraInfoLength);
    WH r(WinHttpOpenRequest(c.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0));
    if (!r.h) { err = "request"; return false; }
    std::wstring hdr = api ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n" : L"Accept: application/octet-stream\r\n";
    if (!WinHttpSendRequest(r.h, hdr.c_str(), (DWORD)-1, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r.h, nullptr)) { err = "network " + std::to_string(GetLastError()); return false; }
    DWORD code = 0, sz = sizeof code;
    if (!WinHttpQueryHeaders(r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &sz, nullptr)) { err = "status"; return false; }
    if (code != 200) { err = "http " + std::to_string(code); return false; }
    DWORD len = 0;
    sz = sizeof len;
    if (WinHttpQueryHeaders(r.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &len, &sz, nullptr) && len > limit) { err = "size"; return false; }
    unsigned long long total = 0;
    std::vector<char> buf(64 * 1024);
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(r.h, buf.data(), (DWORD)buf.size(), &n)) { err = "read " + std::to_string(GetLastError()); return false; }
        if (!n) return true;
        total += n;
        if (total > limit) { err = "size"; return false; }
        if (!sink(buf.data(), n)) { err = "write"; return false; }
    }
}
static bool http_mem(const std::wstring& url, bool api, unsigned long long limit, std::string& out, std::string& err) {
    out.clear();
    return http_get(url, api, limit, [&](const char* p, DWORD n) { out.append(p, n); return true; }, err);
}

// ---------------------------------------------------------------- --update-check
static bool has_assets(const Json& chk) {
    auto a = chk.find("assets");
    return a && a->find("SHA256SUMS") && a->find("SHA256SUMS.sig") && a->find(SETUP_ASSET);
}

int run_update_check() {
    log_to(dfile(L"poltergeist.log"));
    std::thread([] { Sleep(90000); ExitProcess(2); }).detach();   // nie länger als 90 s
    Json c = read_cfg(), old;
    bool pre = c.str("update_channel") == "pre";
    read_json(dfile(L"update-check.json"), old);
    std::wstring base = base_url(c);
    std::string body, err;
    bool ok = http_mem(pre ? base + L"?per_page=30" : base + L"/latest", true, API_MAX, body, err);
    Json out = old.type == Json::Obj ? old : Json::object(), j;
    out["checked"] = Json::number((long long)time(nullptr));
    out["channel"] = pre ? "pre" : "stable";
    int rc = 1;
    if (!ok) {
        out["error"] = err.compare(0, 4, "http") == 0 ? err : "network";
        log("[update] Prüfung fehlgeschlagen: " + err);
    } else if (!Json::parse(body, j) || (j.type != Json::Obj && j.type != Json::Arr)) {
        out["error"] = "format";
        log("[update] Prüfung: Antwort ist kein JSON");
    } else {
        std::vector<const Json*> rels;
        if (j.type == Json::Arr) for (auto& r : j.a) rels.push_back(&r);
        else rels.push_back(&j);
        const Json* best = nullptr;
        Ver bv;
        for (auto r : rels) {
            if (r->type != Json::Obj || r->flag("draft", false) || (r->flag("prerelease", false) && !pre)) continue;
            Ver v = parse_ver(r->str("tag_name"));
            if (v.ok && !v.pre.empty() && !pre) continue;   // nur echte Releases im Kanal "stabil", auch ohne das Kennzeichen
            if (v.ok && (!best || cmp(v, bv) > 0)) { best = r; bv = v; }
        }
        out["error"] = "";
        rc = 0;
        if (!best) {
            out["latest"] = "";
            out["tag"] = "";
            out["notes_url"] = "";
            out["assets"] = Json::object();
            log("[update] Prüfung: kein Release gefunden");
        } else {
            std::string tag = best->str("tag_name");
            out["tag"] = tag;
            out["latest"] = ver_str(bv);
            std::string notes = best->str("html_url");
            out["notes_url"] = notes_url_ok(widen(notes), c) ? notes : "";
            Json assets = Json::object();
            if (auto as = best->find("assets"); as && as->type == Json::Arr)
                for (auto& a : as->a) {
                    std::string n = a.str("name"), url = a.str("browser_download_url");
                    if (!plain_name(n) || !download_url_ok(widen(url), c)) continue;
                    if (n != "SHA256SUMS" && n != "SHA256SUMS.sig" && n != SETUP_ASSET && (n.size() < 5 || n.compare(n.size() - 4, 4, ".zip") != 0)) continue;
                    assets[n]["url"] = url;
                    assets[n]["size"] = Json::number(a.num("size", 0));
                }
            out["assets"] = assets;
            if (!has_assets(out)) { out["error"] = "assets"; log("[update] Release " + tag + " enthält nicht SHA256SUMS, SHA256SUMS.sig und " + SETUP_ASSET); }
            else log("[update] Prüfung: neueste Version " + ver_str(bv) + " (installiert " APP_VERSION ")");
        }
    }
    if (!write_file(dfile(L"update-check.json"), out.dump(2))) { log("[update] FEHLER: update-check.json nicht schreibbar"); return 1; }
    return rc;
}

// ---------------------------------------------------------------- Host
static std::mutex g_um;
static Json g_info = Json::object();
static std::string g_last_public;
static std::atomic<bool> g_installing{false};   // Download bis Austausch; host.cpp liest es ohne g_um (update_installing)
static long long g_last_install = 0, g_last_event_refuse = 0;
static HANDLE g_ev_check, g_ev_install;

bool actions_running();   // host.cpp
bool update_installing() { return g_installing; }

static std::wstring public_file() { return data_dir() + L"\\public\\update.json"; }

// Zustand aus den Dateien neu bilden und für das Tray veröffentlichen (g_um halten)
static void refresh_locked() {
    Json chk, run, j = Json::object();
    bool hc = read_json(dfile(L"update-check.json"), chk), hr = read_json(dfile(L"update-run.json"), run);
    Ver lv = parse_ver(hc ? chk.str("latest") : ""), iv = parse_ver(APP_VERSION);
    bool avail = hc && lv.ok && cmp(lv, iv) > 0 && has_assets(chk);
    j["installed"] = APP_VERSION;
    j["latest"] = lv.ok && cmp(lv, iv) > 0 ? ver_str(lv) : std::string(APP_VERSION);
    j["available"] = avail;
    j["notes_url"] = avail ? chk.str("notes_url") : "";
    j["checked"] = Json::number(hc ? chk.num("checked", 0) : 0);
    j["error"] = hc ? chk.str("error") : "";
    j["state"] = g_installing ? "installing" : "idle";
    std::string rs = hr ? run.str("state") : "";
    if (rs == "ok" || rs == "failed" || rs == "rolled_back") {
        Json r = Json::object();
        r["version"] = run.str("version");
        r["state"] = rs;
        r["message"] = run.str("message");
        r["time"] = Json::number(run.num("time", 0));
        j["result"] = r;
    }
    g_info = j;
    std::string text = j.dump(2);
    if (text != g_last_public) {
        std::error_code ec;
        if (fs::is_directory(data_dir() + L"\\public", ec) && write_file(public_file(), text)) g_last_public = text;
    }
}

Json update_info() {   // für /status und /info: ohne Dateizugriff
    std::lock_guard<std::mutex> l(g_um);
    return g_info;
}

static void write_run(const std::string& version, const char* state, const std::string& message) {
    Json r = Json::object();
    r["version"] = version;
    r["state"] = state;
    r["message"] = message;
    r["time"] = Json::number((long long)time(nullptr));
    if (!write_file(dfile(L"update-run.json"), r.dump(2))) log("[update] FEHLER: update-run.json nicht schreibbar");
}

static bool move_retry(const std::wstring& from, const std::wstring& to, bool replace) {   // ein Virenscanner kann kurz festhalten
    for (int i = 0; i < 10; i++) {
        if (MoveFileExW(from.c_str(), to.c_str(), (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) return true;
        DWORD e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) return false;
        Sleep(200);
    }
    return false;
}

// Gehört das Objekt SYSTEM oder den Administratoren? Sonst hat es jemand anderes vorab unter diesem Namen angelegt. Ohne strict gilt auch der eigene
// Besitzer (die Tests laufen als Benutzer).
static bool owner_ok(HANDLE h, bool strict = false) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) || !owner) return false;
    bool ok = IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid);
    HANDLE t;
    if (!ok && !strict && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
        DWORD n = 0;
        GetTokenInformation(t, TokenOwner, nullptr, 0, &n);
        std::vector<char> b(n);
        ok = n && GetTokenInformation(t, TokenOwner, b.data(), n, &n) && EqualSid(owner, ((TOKEN_OWNER*)b.data())->Owner);
        CloseHandle(t);
    }
    LocalFree(sd);
    return ok;
}

// Der Hilfsprozess --update-apply hält diesen Mutex, solange er läuft
static std::wstring apply_mutex_name() { return std::wstring(L"Global\\Poltergeist.UpdateApply") + (data_dir_custom() ? L"." + std::to_wstring(data_tag()) : L""); }
static bool helper_alive() {
    HANDLE h = OpenMutexW(SYNCHRONIZE | READ_CONTROL, FALSE, apply_mutex_name().c_str());
    if (!h) return false;
    bool ok = owner_ok(h);
    CloseHandle(h);
    return ok;
}

// Version laut update-run.json, wenn der Host nach einem Austausch gestartet wurde: Stand "restarting", oder "running" ohne laufenden Hilfsprozess (Absturz nach dem Austausch)
static std::string ack_version(bool helper) {
    Json r;
    if (!read_json(dfile(L"update-run.json"), r)) return "";
    std::string st = r.str("state");
    return st == "restarting" || (st == "running" && !helper) ? r.str("version") : "";
}

// Reste eines unterbrochenen Austauschs (Absturz, Stromausfall): ein Add-on-Ordner, der in .update-alt liegt, am Ziel aber fehlt, kommt zurück.
// Muss vor jedem Aufräumen laufen. Fehlt Poltergeist.exe selbst, kann nichts starten: dann von Hand Poltergeist.exe.alt zurückbenennen (core/README).
static void recover_addons() {
    std::wstring root = addons_dir(), alt = root + L"\\.update-alt";
    std::error_code ec;
    for (auto& d : fs::directory_iterator(alt, ec)) {
        if (!d.is_directory(ec)) continue;
        std::wstring name = d.path().filename().wstring(), dst = root + L"\\" + name;
        if (fs::exists(dst, ec)) continue;
        if (move_retry(d.path().wstring(), dst, false)) log("[update] Add-on '" + narrow(name) + "' aus .update-alt zurückgestellt (unterbrochenes Update)");
        else log("[update] FEHLER: Add-on '" + narrow(name) + "' ließ sich nicht aus .update-alt zurückstellen");
    }
}

static void cleanup_leftovers(const std::wstring& dir, bool full) {
    std::error_code ec;
    if (full) fs::remove_all(dir + L"\\addons\\.update-alt", ec);
    else fs::remove(dir + L"\\addons\\.update-alt", ec);   // nur leer: sonst liegt dort noch ein alter Add-on-Ordner, der zurückgestellt werden muss
    fs::remove_all(dir + L"\\addons\\.update-neu", ec);
}

// Nach erfolgreichem Update: alte exe und Downloads löschen. Die alte exe läuft evtl. noch kurz (Hilfsprozess, altes Tray): bis 60 s wiederholen.
static void finish_update(std::wstring exe, bool full) {
    for (int i = 0; i < 30; i++) {
        std::error_code ec;
        fs::remove(exe + L".alt", ec);
        bool gone = !fs::exists(exe + L".alt", ec);
        if (gone) {
            cleanup_leftovers(exe.substr(0, exe.find_last_of(L'\\')), full);
            fs::remove_all(dfile(L"updates"), ec);
            return;
        }
        Sleep(2000);
    }
    log("[update] FEHLER: Poltergeist.exe.alt ließ sich nicht löschen");
}

static HANDLE make_event(const wchar_t* base, bool strict) {
    std::wstring name = std::wstring(L"Global\\Poltergeist.") + base + (data_dir_custom() ? L"." + std::to_wstring(data_tag()) : L"");
    // SYSTEM und Administratoren alles, angemeldete Benutzer nur Setzen und Warten: damit kann ein Tray eine Anfrage stellen, mehr nicht
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa = { sizeof sa };
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x100002;;;IU)", SDDL_REVISION_1, &sd, nullptr)) sa.lpSecurityDescriptor = sd;
    HANDLE h = CreateEventW(&sa, FALSE, FALSE, name.c_str());
    DWORD err = GetLastError();
    if (sd) LocalFree(sd);
    if (h && err == ERROR_ALREADY_EXISTS && !owner_ok(h, strict)) {   // den Namen hat jemand vorab belegt (er könnte das Ereignis dauernd setzen oder nie): nicht benutzen
        log("[update] FEHLER: Ereignis " + narrow(std::wstring(base)) + " gehört weder SYSTEM noch den Administratoren, wird nicht benutzt");
        CloseHandle(h);
        h = nullptr;
    }
    return h;
}

static void make_public_dir() {
    std::wstring dir = data_dir() + L"\\public";
    SECURITY_ATTRIBUTES sa = { sizeof sa };
    PSECURITY_DESCRIPTOR sd = nullptr;
    // Benutzer dürfen die Ergebnisse lesen (Tray), schreiben nur SYSTEM und Administratoren. Mit --data erbt der Ordner die Rechte des Test-Ordners.
    if (!data_dir_custom() && ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;BU)", SDDL_REVISION_1, &sd, nullptr))
        sa.lpSecurityDescriptor = sd;
    if (!CreateDirectoryW(dir.c_str(), sd ? &sa : nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) log("[update] FEHLER: public-Ordner nicht anlegbar");
    if (sd) LocalFree(sd);
}

// Nach einem erfolgreichen Update trägt der neue Host seine Version in den vorhandenen Uninstall-Eintrag von Poltergeist ein (er läuft als SYSTEM).
// Mit --data nur in einen Testschlüssel (HKCU), nie in die echte Registry; ein fehlender Eintrag wird nicht angelegt.
static void set_display_version() {
    bool test = data_dir_custom();
    std::wstring sub = test ? L"Software\\Poltergeist-Test\\" + std::to_wstring(data_tag()) : L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" APP_NAME;
    HKEY k;
    if (RegOpenKeyExW(test ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE, sub.c_str(), 0, KEY_SET_VALUE, &k)) return;
    static const wchar_t v[] = L"" APP_VERSION;
    if (RegSetValueExW(k, L"DisplayVersion", 0, REG_SZ, (const BYTE*)v, sizeof v)) log("[update] FEHLER: DisplayVersion nicht schreibbar");
    RegCloseKey(k);
}

static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

static unsigned long long start_time(HANDLE p) {   // FILETIME des Prozessstarts
    FILETIME c, e, k, u;
    if (!GetProcessTimes(p, &c, &e, &k, &u)) return 0;
    return (unsigned long long)c.dwHighDateTime << 32 | c.dwLowDateTime;
}

// Hilfsprozess starten und warten (hidden). timeout_ms überschritten: beenden.
static DWORD run_helper(const std::wstring& args, DWORD timeout_ms, bool breakaway) {
    std::wstring cmd = quote(exe_path()) + L" " + args + (data_dir_custom() ? L" --data " + quote(data_dir()) : L"");
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    DWORD flags = CREATE_NO_WINDOW | (breakaway ? CREATE_BREAKAWAY_FROM_JOB : 0);
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi)) {
        if (breakaway) {
            log("[update] Hilfsprozess konnte nicht aus dem Job ausbrechen (Fehler " + std::to_string(GetLastError()) + "), er startet im Job der Aufgabe");
            return run_helper(args, timeout_ms, false);   // die Aufgabe erlaubt kein Ausbrechen aus ihrem Job
        }
        return (DWORD)-1;
    }
    if (breakaway) {
        BOOL in_job = FALSE;
        IsProcessInJob(pi.hProcess, nullptr, &in_job);
        log(in_job ? "[update] Hilfsprozess läuft trotz Ausbrechen noch in einem Job" : "[update] Hilfsprozess ist aus dem Job ausgebrochen (läuft in keinem Job)");
    }
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, timeout_ms) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else { TerminateProcess(pi.hProcess, 1); log("[update] Hilfsprozess nach Zeitüberschreitung beendet"); }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static long long g_last_check = 0;
static void do_check() {   // Hilfsprozess, nie zwei zugleich; höchstens alle 30 s (mit --data alle 1 s)
    long long now = (long long)time(nullptr);
    if (now - g_last_check < (data_dir_custom() ? 1 : 30)) return;
    g_last_check = now;
    run_helper(L"--update-check", 100000, false);
    std::lock_guard<std::mutex> l(g_um);
    refresh_locked();
}

static void do_install_thread() {
    Json chk;
    read_json(dfile(L"update-check.json"), chk);
    std::string ver = chk.str("latest");
    std::wstring dir = dfile(L"updates") + L"\\" + widen(ver);
    std::error_code ec;
    fs::remove_all(dfile(L"updates"), ec);
    fs::create_directories(dir, ec);
    log("[update] Installation von " + ver + " beginnt");
    DWORD code = run_helper(L"--update-apply " + quote(dir) + L" " + std::to_wstring(GetCurrentProcessId()) + L" " + std::to_wstring(start_time(GetCurrentProcess())), 40 * 60 * 1000, true);
    log("[update] Installation beendet, Code " + std::to_string((int)code));
    std::lock_guard<std::mutex> l(g_um);
    g_installing = false;
    refresh_locked();
}

Reply update_install(const std::string& ip, bool via_event) {
    Reply r;
    std::lock_guard<std::mutex> l(g_um);
    long long now = (long long)time(nullptr);
    auto refuse = [&](int code, const char* why) {
        r.code = code;
        r.body["error"] = why;
        if (via_event) {   // das Ereignis kann jeder Benutzer beliebig oft setzen: höchstens eine Abweisung je 30 s wird verarbeitet, der Rest still verworfen
            if (now - g_last_event_refuse < (data_dir_custom() ? 3 : 30)) return r;
            g_last_event_refuse = now;
        }
        log("[update] Installation abgewiesen (" + ip + "): " + why);
        Json run;
        std::string st = read_json(dfile(L"update-run.json"), run) ? run.str("state") : "";
        if (via_event && !g_installing && st != "running" && st != "restarting") { write_run(g_info.str("latest"), "failed", why); refresh_locked(); }   // das Tray hat keine Antwort: es zeigt das Ergebnis
        return r;
    };
    if (g_installing) return refuse(409, "busy");
    refresh_locked();
    if (!g_info.flag("available", false)) return refuse(404, "no_update");
    g_installing = true;   // erst setzen, dann Aktionen zählen: Aktionen prüfen es unter derselben Sperre, so rutscht keine dazwischen
    if (actions_running()) { g_installing = false; return refuse(409, "busy"); }
    if (now - g_last_install < (data_dir_custom() ? 2 : 60)) { g_installing = false; return refuse(429, "rate_limited"); }
    g_last_install = now;
    refresh_locked();
    std::thread(do_install_thread).detach();
    r.code = 202;
    r.body["status"] = "started";
    return r;
}

// Ist die automatische Suche jetzt an der Reihe? Config "update_check": "off" nie, "weekly" nur 7 Tage nach der letzten Suche (auch einer von Hand),
// alles andere (auch fehlend) "daily".
static bool auto_check_due(long long now) {
    std::string mode = read_cfg().str("update_check");
    if (mode == "off") return false;
    if (mode != "weekly") return true;
    Json chk;
    long long last = read_json(dfile(L"update-check.json"), chk) ? chk.num("checked", 0) : 0;
    return last > now || now - last >= 7 * 86400;   // eine Zeit in der Zukunft (Uhr zurückgestellt) zählt nicht
}

static void update_thread() {
    Json c = read_cfg();
    long long delay = data_dir_custom() ? c.num("update_check_delay", 600) : 600;
    long long next = (long long)time(nullptr) + delay;
    HANDLE ev[2] = { g_ev_check, g_ev_install };
    for (;;) {
        long long iv = data_dir_custom() ? read_cfg().num("update_check_interval", 86400) : 86400;
        long long now = (long long)time(nullptr);
        if (now >= next && auto_check_due(now)) {
            do_check();
            next = (long long)time(nullptr) + iv;
            continue;
        }
        // höchstens stündlich aufwachen (Standby verlängert Wartezeiten). Ist die Zeit um, aber nichts fällig, wird dann die Config neu angesehen:
        // eine Änderung in den Einstellungen wirkt so ohne Neustart.
        long long cap = std::min<long long>(iv, 3600), wait = next > now ? std::min(next - now, cap) : cap;
        DWORD r = WaitForMultipleObjects(2, ev, FALSE, (DWORD)wait * 1000);
        if (r == WAIT_OBJECT_0) do_check();
        else if (r == WAIT_OBJECT_0 + 1) update_install("lokal", true);
        else if (r != WAIT_TIMEOUT) Sleep(1000);
    }
}

void update_start() {
    make_public_dir();
    Json c = read_cfg();
    bool test = data_dir_custom();
    bool strict = test && c.flag("update_strict_owner", false);   // nur Tests: auch den eigenen Besitzer als fremd behandeln
    bool no_ack = test && c.flag("update_test_no_ack", false);    // nur Tests: der Host meldet sich nach einem Austausch nicht (löst das Zurückrollen aus)
    g_ev_check = make_event(L"UpdateCheck", strict);
    g_ev_install = make_event(L"UpdateInstall", strict);
    std::wstring exe = exe_path();
    bool helper = helper_alive();
    if (!helper) recover_addons();   // zuerst, noch bevor irgendetwas aufgeräumt wird
    {
        std::lock_guard<std::mutex> l(g_um);
        std::string v = ack_version(helper);
        Json run;
        std::string st = read_json(dfile(L"update-run.json"), run) ? run.str("state") : "";
        if (no_ack) log("[update] Test: keine Meldung an den Hilfsprozess");
        else if (!v.empty() && v == APP_VERSION) {   // der neue Host meldet sich: das Update hat geklappt
            write_run(v, "ok", "");
            set_display_version();
            log("[update] Update auf " + v + " erfolgreich");
        } else if (!helper && (st == "running" || st == "restarting")) {
            write_run(run.str("version"), "failed", "interrupted");   // der Hilfsprozess lebt nicht mehr: das Update wurde unterbrochen, Aufräumen darf wieder laufen
            log("[update] Ein früheres Update (" + run.str("version") + ") wurde unterbrochen, als abgebrochen vermerkt");
        }
        refresh_locked();
    }
    Json run;
    std::string state = read_json(dfile(L"update-run.json"), run) ? run.str("state") : "";
    if (state == "failed" && run.str("message") == "rollback_failed") log("[update] FEHLER: Das Zurückstellen nach einem Update ist unvollständig. Poltergeist.exe.alt und addons\\.update-alt bleiben liegen (Wiederherstellung von Hand: core/README)");
    else if (state != "running" && state != "restarting") std::thread(finish_update, exe, state == "ok").detach();   // Reste eines früheren Updates
    if (g_ev_check && g_ev_install) std::thread(update_thread).detach();
    else log("[update] FEHLER: Ereignisse nicht anlegbar, Updates nur über HA");
}

// ---------------------------------------------------------------- --selftest
// Die neue exe prüft sich selbst, bevor sie eingesetzt wird: Version, bcrypt, JSON, Umwandlung und alle DLLs, die sie später lädt.
// Kein Fenster, kein Netz, nichts wird geschrieben. 0 = in Ordnung.
int run_selftest() {
    if (strcmp(version_marker(), APP_VERSION)) return 10;
    if (sha256("abc") != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") return 11;
    Json j;
    if (!Json::parse("{\"a\":[1,2]}", j) || j.type != Json::Obj || !j.find("a")) return 12;
    if (widen(narrow(L"äx")) != L"äx") return 13;
    static const wchar_t* const dlls[] = { L"httpapi.dll", L"bcrypt.dll", L"winhttp.dll", L"wtsapi32.dll", L"userenv.dll", L"iphlpapi.dll", L"version.dll",
                                           L"powrprof.dll", L"comdlg32.dll", L"comctl32.dll", L"wevtapi.dll", L"dwmapi.dll" };
    for (auto d : dlls) if (!LoadLibraryExW(d, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return 20;
    return 0;
}

// ---------------------------------------------------------------- --update-apply
static std::string g_target;
static std::wstring g_exe, g_dir_neu, g_dir_alt;

static int apply_fail(const std::string& why, const std::wstring& dir) {
    log("[update] Update auf " + g_target + " abgebrochen: " + why);
    write_run(g_target, "failed", why);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::remove(fs::path(dir).parent_path(), ec);   // "updates", wenn es leer ist
    fs::remove(g_exe + L".neu", ec);
    fs::remove_all(g_dir_neu, ec);
    return 1;
}

static BOOL CALLBACK tray_window(HWND w, LPARAM lp) {
    wchar_t cls[64];
    DWORD pid;
    if (GetClassNameW(w, cls, 64) && !wcscmp(cls, APP_NAME L".Tray") && GetWindowThreadProcessId(w, &pid)) ((std::vector<DWORD>*)lp)->push_back(pid);
    return TRUE;
}
// Prozesse beenden, auf die pred(pid, Bildpfad) passt; nie uns selbst und nie ein Tray
static void kill_where(const std::function<bool(DWORD, const std::wstring&)>& pred) {
    std::vector<DWORD> trays;
    EnumWindows(tray_window, (LPARAM)&trays);
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = { sizeof e };
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) {
        if (e.th32ProcessID == GetCurrentProcessId() || std::find(trays.begin(), trays.end(), e.th32ProcessID) != trays.end()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, e.th32ProcessID);
        if (!p) continue;
        wchar_t img[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(p, 0, img, &n) && pred(e.th32ProcessID, img) && TerminateProcess(p, 1)) WaitForSingleObject(p, 5000);
        CloseHandle(p);
    }
    CloseHandle(s);
}
// Ein hängender neuer Host: nur Prozesse in Sitzung 0 (die des Aufgabenplaners und der Hilfsprozesse). Mit --data die eigene Sitzung (Tests laufen als Benutzer).
static void kill_image(const std::wstring& path) {
    DWORD mine = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mine);
    kill_where([&](DWORD pid, const std::wstring& img) {
        DWORD sid = 0xFFFFFFFF;
        return !_wcsicmp(img.c_str(), path.c_str()) && ProcessIdToSessionId(pid, &sid) && (sid == 0 || (data_dir_custom() && sid == mine));
    });
}
// Prozesse aus einem Add-on-Ordner (ein laufendes status_command hielte ihn fest und ließe ihn sich nicht verschieben)
static void kill_under(const std::wstring& dir) {
    std::wstring prefix = dir + L"\\";
    kill_where([&](DWORD, const std::wstring& img) { return img.size() > prefix.size() && !_wcsnicmp(img.c_str(), prefix.c_str(), prefix.size()); });
}

// Host (neu) starten. host: der alte Host wird vorher beendet (Handle, vorher als derselbe Prozess geprüft). Mit Exit-Code 1: Falls die Aufgabe ihren Job
// noch hält, startet sie der Aufgabenplaner dank "bei Fehler neu starten" nach einer Minute selbst.
static bool restart_host(HANDLE host) {
    if (host) { TerminateProcess(host, 1); WaitForSingleObject(host, 10000); }
    if (data_dir_custom()) {   // Test: ohne die echte Aufgabe, der Testhost wird selbst gestartet
        std::wstring cmd = quote(g_exe) + L" --host --data " + quote(data_dir());
        STARTUPINFOW si = { sizeof si };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    return run_hidden(sys32(L"schtasks.exe") + L"/Run /TN " APP_NAME) == 0;
}

static bool wait_for(const std::function<bool()>& f, int seconds, const std::function<void(int)>& each = nullptr) {
    for (int i = 0; i < seconds * 2; i++) {
        if (f()) return true;
        if (each && i && i % 30 == 0) each(i / 2);   // alle 15 s
        Sleep(500);
    }
    return f();
}

// Selbsttest der (schon geprüften) neuen exe in einem eigenen Prozess; ms überschritten gilt als nicht bestanden
static bool selftest(const std::wstring& exe, DWORD ms) {
    std::wstring cmd = quote(exe) + L" --selftest";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        log("[update] Selbsttest: neue exe nicht startbar (Fehler " + std::to_string(GetLastError()) + ")");
        return false;
    }
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code) log("[update] Selbsttest der neuen exe fehlgeschlagen, Code " + std::to_string((int)code));
    return code == 0;
}

// Den alten Add-on-Ordner zurückstellen: den neuen (samt Prozessen daraus) entfernen, den alten aus .update-alt zurückbewegen.
// false = nicht geschafft; dann bleibt der alte Ordner in .update-alt liegen.
static bool put_back(const std::wstring& n, const std::wstring& root) {
    std::wstring dst = root + L"\\" + n, src = g_dir_alt + L"\\" + n;
    std::error_code ec;
    for (int i = 0; i < 15; i++) {
        kill_under(dst);
        fs::remove_all(dst, ec);
        if (!fs::exists(dst, ec)) break;
        Sleep(300);
    }
    if (fs::exists(dst, ec)) return false;
    return move_retry(src, dst, false) && fs::exists(dst, ec);
}
static bool undo_addons(const std::vector<std::wstring>& done, const std::wstring& root) {
    bool ok = true;
    for (auto it = done.rbegin(); it != done.rend(); ++it)
        if (!put_back(*it, root)) { ok = false; log("[update] FEHLER: Add-on-Ordner '" + narrow(*it) + "' ließ sich nicht zurückstellen, der alte liegt in addons\\.update-alt"); }
    return ok;
}
static bool same_process(HANDLE p, unsigned long long start) {
    wchar_t img[1024];
    DWORD n = 1024;
    return start && start_time(p) == start && QueryFullProcessImageNameW(p, 0, img, &n) && !_wcsicmp(img, g_exe.c_str());
}

int run_update_apply(const std::wstring& dir, DWORD host_pid, unsigned long long host_start) {
    log_to(dfile(L"poltergeist.log"));
    g_exe = exe_path();
    std::wstring root = addons_dir();
    g_dir_neu = root + L"\\.update-neu";
    g_dir_alt = root + L"\\.update-alt";
    std::error_code ec;

    // 0. Eingaben prüfen, bevor irgendetwas gelöscht werden kann: der Ordner muss ein Unterordner von updates\ sein, die Config muss lesbar sein
    fs::path updates = fs::weakly_canonical(dfile(L"updates"), ec), given = fs::weakly_canonical(dir, ec);
    if (ec || given.filename().empty() || _wcsicmp(given.parent_path().c_str(), updates.c_str())) {
        log("[update] abgebrochen: der Ordner liegt nicht in " + narrow(updates.wstring()) + ", nichts gelöscht");
        return 1;
    }
    Json c, chk;
    if (!read_json(dfile(L"config.json"), c)) { log("[update] abgebrochen: config.json nicht lesbar, nichts verändert"); return 1; }
    HANDLE running = CreateMutexW(nullptr, TRUE, apply_mutex_name().c_str());   // bleibt bis zum Ende des Prozesses offen
    if (running && GetLastError() == ERROR_ALREADY_EXISTS && owner_ok(running)) { log("[update] abgebrochen: ein anderer Hilfsprozess läuft schon"); return 1; }

    if (!read_json(dfile(L"update-check.json"), chk)) return apply_fail("check", dir);
    g_target = chk.str("latest");
    Ver tv = parse_ver(g_target), iv = parse_ver(APP_VERSION);
    if (!tv.ok || cmp(tv, iv) <= 0) return apply_fail("version", dir);   // nur höher, nie gleich oder herunter
    if (!data_dir_custom() && _wcsicmp(exe_dir().c_str(), install_dir().c_str())) return apply_fail("path", dir);
    // der Host, den wir später beenden: dasselbe Programm und dieselbe Startzeit wie beim Start (eine wiederverwendete PID trifft keinen Fremden)
    HANDLE host = host_pid ? OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, host_pid) : nullptr;
    if (!host || !same_process(host, host_start)) return apply_fail("host", dir);
    int ack_seconds = data_dir_custom() ? (int)c.num("update_ack_seconds", 60) : 60;
    write_run(g_target, "running", "");
    auto assets = chk.find("assets");
    auto url_of = [&](const std::string& n) { return assets && assets->find(n) ? widen(assets->find(n)->str("url")) : std::wstring(); };
    auto size_of = [&](const std::string& n) { return assets && assets->find(n) ? assets->find(n)->num("size", 0) : 0; };
    std::string err;

    // 1. Prüfsummen und Signatur
    std::string sums, sig;
    if (!has_assets(chk) || !http_mem(url_of("SHA256SUMS"), false, SUMS_MAX, sums, err) || !http_mem(url_of("SHA256SUMS.sig"), false, 64, sig, err))
        return apply_fail("download", dir);
    if (!verify_any(sums, sig, c)) return apply_fail("signature", dir);
    std::map<std::string, std::string> hashes;
    if (!parse_sums(sums, hashes)) return apply_fail("sums", dir);

    // 2. neue exe: im Speicher laden, prüfen, erst danach schreiben
    std::string exe_bytes;
    auto h = hashes.find(SETUP_ASSET);
    if (h == hashes.end() || size_of(SETUP_ASSET) > (long long)EXE_MAX) return apply_fail("sums", dir);
    if (!http_mem(url_of(SETUP_ASSET), false, EXE_MAX, exe_bytes, err)) return apply_fail("download", dir);
    if (sha_mem(exe_bytes) != h->second) return apply_fail("hash", dir);
    if (marker_version(exe_bytes) != g_target) return apply_fail("version", dir);   // eine alte, echt signierte exe wäre ein Herabstufen

    // 3. installierte Add-ons, für die das Release ein Zip hat: laden, Datei festhalten (kein Schreiben und Löschen), prüfen
    struct Hold { std::vector<HANDLE> h; ~Hold() { for (auto x : h) CloseHandle(x); } } hold;
    std::vector<std::pair<std::string, std::wstring>> zips;   // Add-on, Pfad
    for (auto& a : scan_addons()) {
        std::string zn = a.name + ".zip";
        if (!assets || !assets->find(zn)) continue;
        auto zh = hashes.find(zn);
        if (zh == hashes.end()) { log("[update] " + zn + " steht nicht in SHA256SUMS und wird übergangen"); continue; }
        if (size_of(zn) > (long long)ZIP_MAX) return apply_fail("size", dir);
        std::wstring path = dir + L"\\" + widen(zn);
        HANDLE w = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (w == INVALID_HANDLE_VALUE) return apply_fail("download", dir);
        bool ok = http_get(url_of(zn), false, ZIP_MAX, [&](const char* p, DWORD n) { DWORD x; return WriteFile(w, p, n, &x, nullptr) && x == n; }, err) && FlushFileBuffers(w);
        CloseHandle(w);
        if (!ok) return apply_fail("download", dir);
        HANDLE rd = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);   // ab jetzt kann niemand sie ändern
        if (rd == INVALID_HANDLE_VALUE) return apply_fail("download", dir);
        hold.h.push_back(rd);
        if (sha_handle(rd) != zh->second) return apply_fail("hash", dir);
        zips.push_back({ a.name, path });
    }

    // 4. bereitstellen: exe als Nebendatei (noch einmal geprüft, per Handle: sie kann größer sein, als read_file liest), Add-ons ausgepackt
    fs::remove_all(g_dir_neu, ec);
    fs::remove_all(g_dir_alt, ec);
    fs::create_directories(g_dir_neu, ec);
    std::wstring neu = g_exe + L".neu";
    if (!write_file(neu, exe_bytes) || sha_file(neu) != h->second) return apply_fail("write", dir);
    for (auto& [name, zip] : zips) {
        if (!unpack_zip(zip, g_dir_neu)) return apply_fail("unpack", dir);
        std::string text;
        Json m;
        std::wstring mf = g_dir_neu + L"\\" + widen(name) + L"\\addon.json";
        std::string exe_name;
        if (!read_file(mf, text) || !Json::parse(text, m) || (exe_name = m.str("exe")).empty() || exe_name.find_first_of("\\/:\"") != std::string::npos
            || !fs::exists(g_dir_neu + L"\\" + widen(name) + L"\\" + widen(exe_name), ec))
            return apply_fail("manifest", dir);
    }
    if (!selftest(neu, 20000)) return apply_fail("selftest", dir);   // erst jetzt, mit allem geprüft: die neue exe muss sich starten und selbst prüfen lassen

    // 5. austauschen: erst Add-ons (atomar je Ordner), dann die exe. Der Host startet seit "installing" keine Add-on-Prozesse mehr; die noch laufenden werden beendet.
    fs::create_directories(g_dir_alt, ec);
    std::vector<std::wstring> done;
    auto move_dir = [&](const std::wstring& from, const std::wstring& to, const std::wstring& folder) {
        for (int i = 0; i < 3; i++) {
            kill_under(folder);
            if (move_retry(from, to, false)) return true;
        }
        return false;
    };
    for (auto& [name, zip] : zips) {
        std::wstring n = widen(name);
        if (!move_dir(root + L"\\" + n, g_dir_alt + L"\\" + n, root + L"\\" + n)) {
            bool ok = undo_addons(done, root);
            return apply_fail(ok ? "swap" : "rollback_failed", dir);
        }
        if (!move_retry(g_dir_neu + L"\\" + n, root + L"\\" + n, false)) {
            done.push_back(n);   // der alte Ordner liegt schon in .update-alt
            bool ok = undo_addons(done, root);
            return apply_fail(ok ? "swap" : "rollback_failed", dir);
        }
        done.push_back(n);
        log("[update] Add-on '" + name + "' aktualisiert");
    }
    fs::remove(g_exe + L".alt", ec);
    // eine laufende exe lässt sich umbenennen, aber nicht überschreiben: die alte wird zur .alt, die neue nimmt ihren Platz
    if (!move_retry(g_exe, g_exe + L".alt", false) || !move_retry(neu, g_exe, false)) {
        bool exe_ok = !fs::exists(g_exe + L".alt", ec) || move_retry(g_exe + L".alt", g_exe, true);   // .alt gibt es nur, wenn die alte schon umbenannt war
        bool ok = undo_addons(done, root) && exe_ok && fs::exists(g_exe, ec);
        return apply_fail(ok ? "swap" : "rollback_failed", dir);
    }
    log("[update] exe ausgetauscht, Host wird neu gestartet");

    // 6. neu starten und auf den neuen Host warten
    write_run(g_target, "restarting", "");
    bool started = restart_host(host);
    bool up = started && wait_for([&] { Json r; return read_json(dfile(L"update-run.json"), r) && r.str("state") == "ok" && r.str("version") == g_target; }, ack_seconds,
                                  [&](int) { if (!data_dir_custom() && !host_running()) run_hidden(sys32(L"schtasks.exe") + L"/Run /TN " APP_NAME); });
    if (up) {
        log("[update] neuer Host meldet sich, Update auf " + g_target + " fertig");
        return 0;   // Aufräumen übernimmt der neue Host (diese Prozess-Datei ist noch die .alt)
    }

    // 7. zurück: erst den neuen Host beenden (sonst startet er weiter Add-on-Prozesse), dann exe und Add-on-Ordner zurückstellen und alles prüfen
    log("[update] FEHLER: der neue Host meldet sich nicht binnen " + std::to_string(ack_seconds) + " s, die alte Fassung wird zurückgestellt");
    kill_image(g_exe);
    std::wstring bad = g_exe + L".fehler";
    fs::remove(bad, ec);
    bool exe_back = move_retry(g_exe, bad, true) && move_retry(g_exe + L".alt", g_exe, true);
    if (!exe_back) log("[update] FEHLER: die alte exe ließ sich nicht zurückstellen");
    bool addons_back = undo_addons(done, root);
    if (!exe_back || !addons_back) {   // nicht aufräumen: .alt und .update-alt sind die einzigen Kopien der alten Fassung
        log("[update] FEHLER: Das Zurückstellen ist unvollständig. Poltergeist.exe.alt und addons\\.update-alt bleiben liegen, nichts wird gelöscht (Wiederherstellung von Hand: core/README)");
        write_run(g_target, "failed", "rollback_failed");
        if (exe_back) restart_host(nullptr);
        return 1;
    }
    write_run(g_target, "rolled_back", "no_ack");   // erst jetzt: der alte Host liest es beim Start, und niemand soll es vor dem Zurückstellen sehen
    restart_host(nullptr);
    wait_for([] { return data_dir_custom() || host_running(); }, 30);
    fs::remove(bad, ec);
    cleanup_leftovers(exe_dir(), true);
    fs::remove_all(dir, ec);
    fs::remove(fs::path(dir).parent_path(), ec);
    return 1;
}
