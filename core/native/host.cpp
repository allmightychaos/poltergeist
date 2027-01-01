// Host: HTTP über http.sys, Token, Challenge-Response, Rate-Limit, Add-ons. Wartet blockierend, kein Polling.
//   GET  /status              {"addons": {name: {"enabled": .., ...}}, "busy": [..], "info": "<16 Hex>", "push": "<16 Hex>" oder ""}
//                             "plugins": Kopie von "addons" für Integrationen vor 1.0 und eigene YAML
//                             info: Prüfsumme von Add-on-Beschreibung und Version; ändert sie sich, holt Home Assistant /info neu
//   GET  /info                {"id", "name", "version", "mac": [..], "addons": [{"name", "title", "title_en", "enabled", "actions", "sensors", "selects"}]}
//                             Beschreibung für Home Assistant, startet keinen Add-on-Prozess. id: Hash der MachineGuid, nicht in der Config
//   POST /subscribe          {"webhook_id": "<64 Hex>", "port": 8123} -> {"status": "subscribed"}; Ziel ist die IP der Anfrage (notify.cpp)
//   GET  /challenge           {"nonce": ".."}  einmalig, nonce_ttl Sekunden gültig, eine neue ersetzt die alte
//   POST /update/install     startet die Installation des geprüften Updates: 202 started, 404 no_update, 409 busy, 429 (update.cpp)
//                             Während der Installation antworten Aktionen 409 {"error":"updating"} und /status startet kein status_command (letzter Wert)
//   POST /<add-on>/<aktion>   Antwort des Add-ons; bei run_as "user" sofort 202 started / 200 busy
// Challenge-Antwort im Body: {"response": sha256(secret + nonce) als Hex}
#include "app.h"
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <http.h>
#include <iphlpapi.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>
namespace fs = std::filesystem;

static std::recursive_mutex g_lock;
using Guard = std::lock_guard<std::recursive_mutex>;
static Json g_cfg;
static std::string g_nonce;
static ULONGLONG g_nonce_until = 0;
static std::map<std::string, ULONGLONG> g_last;   // "add-on/aktion" -> letzter Versuch
static std::set<std::string> g_busy;              // laufende Benutzer-Aktionen
static std::atomic<int> g_active;                 // laufende Aktionen als SYSTEM
static std::map<std::string, Json> g_status_cache;   // letzte gute Antwort von "<exe> status" je Add-on (für die Dauer eines Updates)
bool actions_running() { Guard l(g_lock); return g_active > 0 || !g_busy.empty(); }

static std::string hex(const unsigned char* p, size_t n) {
    std::string o;
    char t[3];
    for (size_t i = 0; i < n; i++) { sprintf_s(t, "%02x", p[i]); o += t; }
    return o;
}
static std::string random_hex() {
    unsigned char b[16];
    if (BCryptGenRandom(nullptr, b, sizeof b, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) { log("FEHLER: kein Zufall verfügbar"); ExitProcess(4); }
    return hex(b, sizeof b);
}
std::string sha256(const std::string& s) {
    unsigned char d[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)s.data(), (ULONG)s.size(), d, sizeof d)) {
        log("FEHLER: SHA-256 nicht verfügbar");
        ExitProcess(4);
    }
    return hex(d, sizeof d);
}
static bool same(const std::string& a, const std::string& b) {   // Laufzeit hängt nicht vom Inhalt ab
    unsigned char x = a.size() != b.size();
    for (size_t i = 0; i < a.size(); i++) x |= a[i] ^ (i < b.size() ? b[i] : 0);
    return !x;
}

// Feste Kennung dieses PCs für Home Assistant: aus der MachineGuid von Windows, nicht aus der Config. Sie übersteht eine Neuinstallation
// und einen neuen Token. Ist die MachineGuid nicht lesbar, gilt der Computername.
static std::string machine_id() {
    static const std::string id = [] {
        wchar_t g[128] = {};
        DWORD n = sizeof g - sizeof(wchar_t), type = 0;
        HKEY k;
        std::string src;
        if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY, &k)) {
            if (!RegQueryValueExW(k, L"MachineGuid", nullptr, &type, (LPBYTE)g, &n) && type == REG_SZ) src = narrow(g);
            RegCloseKey(k);
        }
        if (src.empty()) {
            wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1];
            DWORD m = MAX_COMPUTERNAME_LENGTH + 1;
            if (GetComputerNameW(pc, &m)) src = narrow(std::wstring(pc, m));
        }
        return sha256("poltergeist" + src).substr(0, 32);
    }();
    return id;
}

// Config neu lesen und fehlende Standardwerte ergänzen. Änderungen wirken dadurch ohne Neustart (außer host/port).
// Eine kaputte Datei wird nie überschrieben: dann gilt die letzte gültige Fassung weiter. Fehlt die Datei bei laufendem Host, wird sie
// aus der letzten gültigen Fassung wiederhergestellt (gleicher Token und Geheimnis); neue entstehen nur ohne eine solche (erster Start;
// Einstellungen und Setup haben keine).
static bool read_fill(const std::vector<Addon>& addons, Json& out, bool& changed) {
    std::wstring path = data_dir() + L"\\config.json";
    std::string text;
    Json c = Json::object();
    bool missing = false;
    if (read_file(path, text)) {
        if (!Json::parse(text, c) || c.type != Json::Obj) { log("FEHLER: config.json ist kein gültiges JSON"); return false; }
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) { log("FEHLER: config.json nicht lesbar"); return false; }
    else {
        Guard l(g_lock);
        if (g_cfg.type == Json::Obj && !g_cfg.str("token").empty()) { c = g_cfg; missing = true; log("config.json fehlte, wird wiederhergestellt"); }
    }
    // Vor "before": die Umbenennung allein schreibt die Datei nicht. Rollt ein Update zurück, fände der alte Host seine Add-on-Einstellungen sonst nicht mehr.
    plugins_to_addons(c);
    std::string before = c.dump();
    auto def = [&](const char* k, const Json& v) { if (!c.find(k)) c[k] = v; };
    def("host", "0.0.0.0");
    def("port", Json::number(8766));
    if (c.str("token").empty()) c["token"] = random_hex();     // Header X-Token
    if (c.str("secret").empty()) c["secret"] = random_hex();   // Geheimnis der Challenge-Antwort, geht nie über die Leitung
    def("nonce_ttl", Json::number(30));
    Json alias = Json::object();
    alias["/unlock"] = "/unlock/unlock";
    def("aliases", alias);
    def("addons", Json::object());
    for (auto& a : addons) {
        Json& s = c["addons"][a.name];
        if (s.type != Json::Obj) s = Json::object();
        if (auto d = a.manifest.find("defaults"))
            for (size_t i = 0; i < d->k.size(); i++) if (!s.find(d->k[i])) s[d->k[i]] = d->a[i];
        if (!s.find("enabled")) s["enabled"] = true;
    }
    changed = missing || c.dump() != before;
    out = std::move(c);
    return true;
}

// Geschrieben wird nur mit der Sperre und nach erneutem Lesen (jemand anderes kann zwischendurch geändert haben). Ist sie belegt, gilt
// die gelesene Fassung mit den Standardwerten weiter; ergänzt wird bei einer späteren Anfrage.
bool read_config(const std::vector<Addon>& addons, Json& out, bool locked) {
    bool changed;
    if (!read_fill(addons, out, changed)) return false;
    if (!changed) return true;
    HANDLE lk = locked ? nullptr : lock_config(0);
    if (!locked && !lk) return true;
    bool ok = locked || read_fill(addons, out, changed);
    if (ok && changed && !write_file(data_dir() + L"\\config.json", out.dump(2))) log("FEHLER: config.json nicht schreibbar");
    unlock_config(lk);
    return ok;
}

static bool load_config(const std::vector<Addon>& addons, bool locked = false) {
    Json c;
    if (!read_config(addons, c, locked)) return false;
    g_cfg = std::move(c);
    return true;
}

static void add_vars(Vars& out, const char* prefix, const Json* src) {
    if (!src || src->type != Json::Obj) return;
    for (size_t i = 0; i < src->k.size(); i++) {
        std::string k = src->k[i];
        bool ok = !k.empty() && k.size() <= 32;
        for (char& c : k) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) ok = false;
            else c = (char)toupper(c);
        }
        const Json& v = src->a[i];
        if (!ok || v.type == Json::Null || v.type == Json::Arr || v.type == Json::Obj) continue;
        out.push_back({ prefix + k, v.type == Json::Bool ? (v.b ? "true" : "false") : v.s });
    }
}
// Einstellungen als SET_<NAME>, Felder aus dem Anfrage-Body als ARG_<NAME>. Token und Geheimnis bekommt ein Add-on nie.
static Vars make_vars(const Addon& a, const Json* body) {
    Vars v;
    add_vars(v, "SET_", g_cfg["addons"].find(a.name));
    add_vars(v, "ARG_", body);
    v.push_back({ "SET_LOG_FILE", g_cfg.str("child_log_file", narrow(data_dir() + L"\\logs\\child.log")) });
    return v;
}

static Reply error(int code, const char* msg) { Reply r; r.code = code; r.body["error"] = msg; return r; }
static Reply state(int code, const char* msg) { Reply r; r.code = code; r.body["status"] = msg; return r; }

// Beschreibung für Home Assistant. Nur ausgewählte Felder der Manifeste (nie Standard- oder Einstellungswerte); versteckte Aktionen fehlen.
// Ein ungültiges Manifest hat scan_addons() schon übersprungen; unerwartete Typen in "sensors" und "selects" werden hier ignoriert.
static void put(Json& to, const Json& from, const char* key) {
    std::string v = from.str(key);
    if (!v.empty()) to[key] = v;
}
static Json describe(const std::vector<Addon>& addons) {
    Json list = Json::array();
    for (auto& a : addons) {
        Json o = Json::object(), acts = Json::array(), sensors = Json::array(), selects = Json::array();
        o["name"] = a.name;
        o["title"] = a.manifest.str("title", a.name);
        put(o, a.manifest, "title_en");
        auto ac = a.manifest.find("actions");
        if (ac)
            for (size_t i = 0; i < ac->k.size(); i++) {
                const Json& d = ac->a[i];
                if (d.flag("hidden", false)) continue;
                Json x = Json::object();
                x["name"] = ac->k[i];
                x["title"] = d.str("title", ac->k[i]);
                put(x, d, "title_en");
                put(x, d, "icon");
                if (d.str("auth", "token") != "token") x["auth"] = "challenge";
                acts.a.push_back(std::move(x));
            }
        if (auto m = a.manifest.find("sensors"); m && m->type == Json::Obj)
            for (size_t i = 0; i < m->k.size(); i++) {
                Json x = Json::object();
                x["key"] = m->k[i];
                x["title"] = m->a[i].str("title", m->k[i]);
                put(x, m->a[i], "title_en");
                put(x, m->a[i], "icon");
                sensors.a.push_back(std::move(x));
            }
        if (auto m = a.manifest.find("selects"); m && m->type == Json::Arr)
            for (auto& d : m->a) {
                Json x = Json::object();
                put(x, d, "title");
                put(x, d, "title_en");
                put(x, d, "icon");
                for (auto f : { "action", "arg", "options", "value" }) put(x, d, f);
                if (!x.find("action") || !x.find("arg") || !x.find("options") || !x.find("value")) continue;
                // eine versteckte Aktion steht nicht in "actions": dann erfährt HA nur hier von der Challenge
                if (auto act = ac ? ac->find(x.str("action")) : nullptr; act && act->flag("hidden", false) && act->str("auth", "token") != "token") x["auth"] = "challenge";
                selects.a.push_back(std::move(x));
            }
        o["actions"] = acts;
        if (!sensors.a.empty()) o["sensors"] = sensors;
        if (!selects.a.empty()) o["selects"] = selects;
        list.a.push_back(std::move(o));
    }
    return list;
}
// Kurzprüfsumme für /status: ändert sie sich, holt Home Assistant /info neu. Ohne "enabled" und ohne MACs.
static std::string info_hash(const std::vector<Addon>& addons) { return sha256(std::string(APP_VERSION) + describe(addons).dump()).substr(0, 16); }

static Reply status(const std::vector<Addon>& addons, const std::string& ip) {
    Json states = Json::object(), busy = Json::array();
    std::vector<Process> running = processes();   // einmal je Anfrage
    for (auto& a : addons) {
        Json info = Json::object();
        Vars vars;
        bool enabled;
        {
            Guard l(g_lock);
            enabled = g_cfg["addons"][a.name].flag("enabled", false);
            vars = make_vars(a, nullptr);
        }
        info["enabled"] = enabled;
        if (auto st = a.manifest.find("status"))          // {"feld": {"process": "x.exe"}} -> läuft das Programm?
            for (size_t i = 0; i < st->k.size(); i++) {
                std::wstring exe = widen(st->a[i].str("process"));
                bool runs = false;
                for (auto& p : running)
                    if (!_wcsicmp(p.name.c_str(), exe.c_str())) { runs = true; notify_when_ended(p.pid); }   // sonst sähe HA das Ende erst bei der nächsten Abfrage
                info[st->k[i]] = runs;
            }
        if (enabled && a.manifest.flag("status_command", false)) {   // "<exe> status" liefert weitere Felder (ein ausgeschaltetes Add-on startet nicht)
            if (update_installing()) {   // während eines Updates wird der Add-on-Ordner getauscht: kein Prozess daraus, es gilt der letzte bekannte Wert
                Guard l(g_lock);
                auto old = g_status_cache.find(a.name);
                if (old != g_status_cache.end())
                    for (size_t i = 0; i < old->second.k.size(); i++) info[old->second.k[i]] = old->second.a[i];
            } else {
                Reply s = run_system(a, "status", vars, 5000);
                for (size_t i = 0; i < s.body.k.size(); i++) info[s.body.k[i]] = s.body.a[i];
                if (s.code == 200) { Guard l(g_lock); g_status_cache[a.name] = s.body; }
            }
        }
        info["enabled"] = enabled;   // Felder aus "status" und vom status_command überschreiben das nicht
        states[a.name] = info;
    }
    Guard l(g_lock);
    for (auto& b : g_busy) busy.a.push_back(b);
    Reply r;
    r.code = 200;
    r.body["addons"] = states;
    r.body["plugins"] = states;   // Kopie für Integrationen vor 1.0 und eigene YAML
    r.body["busy"] = busy;
    r.body["info"] = info_hash(addons);
    r.body["push"] = notify_push(ip);   // nur für die Adresse, die angemeldet hat
    r.body["update"] = update_info();
    return r;
}

// MAC-Adressen der echten Netzwerkkarten: Ethernet oder WLAN, aktiv, mit IPv4-Gateway oder LAN-Adresse (10/8, 172.16/12, 192.168/16).
// Virtuelle (VPN, Hyper-V, VMware ...) erkennt Windows nicht zuverlässig als solche: sie werden am Namen aussortiert.
static Json macs() {
    Json out = Json::array();
    ULONG n = 16384;
    std::vector<char> buf(n);
    auto first = [&] { return (IP_ADAPTER_ADDRESSES*)buf.data(); };
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    DWORD e = GetAdaptersAddresses(AF_INET, flags, nullptr, first(), &n);
    if (e == ERROR_BUFFER_OVERFLOW) { buf.resize(n); e = GetAdaptersAddresses(AF_INET, flags, nullptr, first(), &n); }
    if (e) return out;
    static const wchar_t* const virt[] = { L"virtual", L"vethernet", L"vpn", L"tailscale", L"wireguard", L"zerotier", L"tap-", L"wintun", L"vmware",
                                           L"hyper-v", L"loopback", L"bluetooth", L"npcap", L"miniport", L"teredo", L"pseudo" };
    for (auto a = first(); a; a = a->Next) {
        if ((a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) || a->OperStatus != IfOperStatusUp || a->PhysicalAddressLength != 6) continue;
        std::wstring name = std::wstring(a->Description ? a->Description : L"") + L"|" + (a->FriendlyName ? a->FriendlyName : L"");
        for (auto& c : name) c = towlower(c);
        bool skip = false, lan = a->FirstGatewayAddress != nullptr;
        for (auto v : virt) skip = skip || name.find(v) != std::wstring::npos;
        for (auto u = a->FirstUnicastAddress; u && !lan; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
            const unsigned char* ip = (const unsigned char*)&((sockaddr_in*)u->Address.lpSockaddr)->sin_addr;
            lan = ip[0] == 10 || (ip[0] == 172 && (ip[1] & 0xF0) == 16) || (ip[0] == 192 && ip[1] == 168);
        }
        if (skip || !lan) continue;
        std::string m = hex(a->PhysicalAddress, 6), s;
        for (int i = 0; i < 6; i++) s += (i ? ":" : "") + m.substr(i * 2, 2);
        if (std::none_of(out.a.begin(), out.a.end(), [&](const Json& j) { return j.s == s; })) out.a.push_back(s);
    }
    return out;
}

static Reply info(const std::vector<Addon>& addons) {
    Json list = describe(addons);
    for (size_t i = 0; i < addons.size(); i++) {
        Guard l(g_lock);
        list.a[i]["enabled"] = g_cfg["addons"][addons[i].name].flag("enabled", false);
    }
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    if (!GetComputerNameW(pc, &n)) n = 0;
    Reply r;
    r.code = 200;
    r.body["id"] = machine_id();
    r.body["name"] = narrow(std::wstring(pc, n));
    r.body["version"] = APP_VERSION;
    r.body["mac"] = macs();
    r.body["addons"] = list;
    r.body["update"] = update_info();
    return r;
}

static Reply action(const Addon& a, const std::string& name, const Json& body, const std::string& ip) {
    auto acts = a.manifest.find("actions");
    auto act = acts ? acts->find(name) : nullptr;
    if (!act) return error(404, "not found");
    std::string key = a.name + "/" + name;
    bool user = act->str("run_as", "system") == "user";
    Vars vars;
    {
        Guard l(g_lock);
        if (update_installing()) {   // Prüfung und Zählen unter derselben Sperre wie actions_running(): so startet nach dem Beginn eines Updates keine Aktion mehr
            log(ip + " " + key + " abgewiesen: Update läuft");
            return error(409, "updating");
        }
        if (!g_cfg["addons"][a.name].flag("enabled", false)) {
            log(ip + " " + key + " abgewiesen: Add-on ist aus (enabled=false)");
            return error(403, "disabled");
        }
        ULONGLONG now = GetTickCount64(), limit = (ULONGLONG)act->num("rate_limit", 0) * 1000;
        if (limit) {
            auto it = g_last.find(key);
            if (it != g_last.end() && now - it->second < limit) {
                log(ip + " " + key + " abgewiesen: Rate-Limit");
                return error(429, "rate_limited");
            }
            g_last[key] = now;   // jeder Aufruf mit gültigem Token zählt, auch mit falscher Antwort
        }
        if (act->str("auth", "token") != "token") {   // "challenge"; Unbekanntes gilt als challenge, nie als lockerer
            std::string nonce = g_nonce;
            g_nonce.clear();     // jede Nonce gilt genau einmal, auch bei falscher Antwort
            if (nonce.empty() || now > g_nonce_until || !same(body.str("response"), sha256(g_cfg.str("secret") + nonce))) {
                log(ip + " " + key + " abgewiesen: Challenge-Antwort ungültig oder abgelaufen");
                return error(403, "bad_response");   // der Token stimmte schon: so erkennt Home Assistant ein geändertes Geheimnis
            }
        }
        if (user && !g_busy.insert(key).second) return state(200, "busy");
        if (!user) g_active++;
        vars = make_vars(a, &body);
    }
    log(ip + " " + key);
    if (!user) {
        Reply r = run_system(a, name, vars, 10000);
        g_active--;
        return r;
    }
    std::thread([a, name, key, vars] {
        int code = run_user(a, name, vars);
        log(key + ": beendet, Exit-Code " + std::to_string(code));
        Guard l(g_lock);
        g_busy.erase(key);
    }).detach();
    return state(202, "started");
}

// ---------------------------------------------------------------- HTTP
struct Request { HTTP_REQUEST_ID id; HTTP_VERB verb; std::string path, ip; };

static void respond(HANDLE q, HTTP_REQUEST_ID id, const Reply& r) {
    std::string body = r.body.dump();
    HTTP_RESPONSE resp = {};
    resp.StatusCode = (USHORT)r.code;
    auto& type = resp.Headers.KnownHeaders[HttpHeaderContentType];
    type.pRawValue = "application/json";
    type.RawValueLength = 16;
    HTTP_DATA_CHUNK chunk = {};
    chunk.DataChunkType = HttpDataChunkFromMemory;
    chunk.FromMemory.pBuffer = body.data();
    chunk.FromMemory.BufferLength = (ULONG)body.size();
    resp.EntityChunkCount = 1;
    resp.pEntityChunks = &chunk;
    HttpSendHttpResponse(q, id, 0, &resp, nullptr, nullptr, nullptr, 0, nullptr, nullptr);
}

// false = kein JSON-Objekt in gültigem UTF-8 oder über 4096 Bytes; ein leerer Body ist ein leeres Objekt
static bool read_body(HANDLE q, HTTP_REQUEST_ID id, Json& out) {
    std::string text;
    char buf[1024];
    ULONG n;
    while (text.size() <= 4096 && HttpReceiveRequestEntityBody(q, id, 0, buf, sizeof buf, &n, nullptr) == NO_ERROR) text.append(buf, n);
    out = Json::object();
    return text.empty() || (text.size() <= 4096 && Json::parse(text, out) && out.type == Json::Obj);
}

static Reply handle(HANDLE q, const Request& rq) {   // der Token ist hier schon geprüft
    if (rq.verb == HttpVerbGET && rq.path == "/challenge") {
        Guard l(g_lock);
        g_nonce = random_hex();
        g_nonce_until = GetTickCount64() + (ULONGLONG)g_cfg.num("nonce_ttl", 30) * 1000;
        log(rq.ip + " Challenge ausgegeben");
        Reply r;
        r.code = 200;
        r.body["nonce"] = g_nonce;
        return r;
    }
    Json body;
    if (rq.verb == HttpVerbPOST && rq.path == "/subscribe")   // kein Add-on heißt so: Aktionen haben immer einen zweiten Pfadteil
        return read_body(q, rq.id, body) ? notify_subscribe(rq.ip, body) : error(400, "bad_request");
    if (rq.verb == HttpVerbPOST && rq.path == "/update/install") return update_install(rq.ip, false);   // wie /subscribe: ein Add-on "update" ist so nicht erreichbar
    auto addons = scan_addons();
    {
        Guard l(g_lock);
        load_config(addons);
    }
    if (rq.verb == HttpVerbGET && rq.path == "/status") return status(addons, rq.ip);
    if (rq.verb == HttpVerbGET && rq.path == "/info") return info(addons);
    size_t sep = rq.path.find('/', 1);
    if (rq.verb == HttpVerbPOST && sep != std::string::npos)
        for (auto& a : addons)
            if (rq.path.substr(1, sep - 1) == a.name)
                return read_body(q, rq.id, body) ? action(a, rq.path.substr(sep + 1), body, rq.ip) : error(400, "bad_request");
    return error(404, "not found");
}

static void serve(HANDLE q) {
    std::vector<ULONGLONG> buf(2048);   // 16 KB, passend ausgerichtet
    auto req = (HTTP_REQUEST*)buf.data();
    for (;;) {
        ULONG n = 0;
        ULONG e = HttpReceiveHttpRequest(q, HTTP_NULL_ID, 0, req, (ULONG)(buf.size() * 8), &n, nullptr);
        if (e == ERROR_MORE_DATA) { respond(q, req->RequestId, error(431, "too large")); continue; }
        if (e == ERROR_CONNECTION_INVALID) continue;
        if (e != NO_ERROR) { log("FEHLER: HTTP-Empfang (Fehler " + std::to_string(e) + ")"); Sleep(1000); continue; }

        Request rq{ req->RequestId, req->Verb };
        rq.path = narrow(std::wstring(req->CookedUrl.pAbsPath, req->CookedUrl.AbsPathLength / sizeof(wchar_t)));
        char ip[64] = "?";
        auto sa = req->Address.pRemoteAddress;
        if (sa->sa_family == AF_INET) inet_ntop(AF_INET, &((sockaddr_in*)sa)->sin_addr, ip, sizeof ip);
        else inet_ntop(AF_INET6, &((sockaddr_in6*)sa)->sin6_addr, ip, sizeof ip);
        rq.ip = ip;
        std::string token;
        for (USHORT i = 0; i < req->Headers.UnknownHeaderCount; i++) {
            auto& h = req->Headers.pUnknownHeaders[i];
            if (h.NameLength == 7 && !_strnicmp(h.pName, "X-Token", 7)) token.assign(h.pRawValue, h.RawValueLength);
        }
        bool ok;
        {
            Guard l(g_lock);
            ok = same(token, g_cfg.str("token"));
            if (auto al = g_cfg.find("aliases")) rq.path = al->str(rq.path, rq.path);
        }
        if (!ok) {
            log(rq.ip + " " + rq.path + ": falscher Token");
            respond(q, rq.id, error(403, "forbidden"));
            continue;
        }
        std::thread([q, rq] { respond(q, rq.id, handle(q, rq)); }).detach();
    }
}

// ---------------------------------------------------------------- Add-on-Ordner: abgelegte .zip-Dateien auspacken
// false = später noch einmal versuchen (Datei wird noch kopiert oder das Add-on läuft gerade)
static bool install_zip(const fs::path& zip) {
    HANDLE h = CreateFileW(zip.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    CloseHandle(h);
    std::error_code ec;
    fs::path root = addons_dir(), tmp = root / L".auspacken", old = root / L".alt";
    fs::remove_all(tmp, ec);
    fs::remove_all(old, ec);
    fs::create_directory(tmp, ec);
    bool found = false, retry = false;
    if (unpack_zip(zip, tmp))
        for (auto& d : fs::directory_iterator(tmp, ec)) {
            if (!fs::exists(d.path() / L"addon.json", ec)) continue;
            found = true;
            fs::path dst = root / d.path().filename();
            bool had = fs::exists(dst, ec);
            if (had) {
                fs::rename(dst, old, ec);
                if (ec) { retry = true; break; }
            }
            fs::rename(d.path(), dst, ec);
            if (ec) {
                if (had) fs::rename(old, dst, ec);
                retry = true;
                break;
            }
            fs::remove_all(old, ec);
            log("Add-on '" + narrow(dst.filename().wstring()) + "' installiert");
        }
    fs::remove_all(tmp, ec);
    if (retry) return false;
    if (found) {
        for (int i = 0; i < 10 && fs::exists(zip, ec); i++) {   // ein Virenscanner kann die Datei noch halten: nur das Löschen wiederholen
            fs::remove(zip, ec);
            if (fs::exists(zip, ec)) Sleep(200);
        }
        if (fs::exists(zip, ec)) log("FEHLER: " + narrow(zip.filename().wstring()) + " ließ sich nicht löschen");
    } else {
        log("FEHLER: " + narrow(zip.filename().wstring()) + " enthält kein Add-on");
        MoveFileExW(zip.c_str(), (zip.wstring() + L".ungueltig").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    return true;
}

static void install_zips() {
    for (int attempt = 0; attempt < 60; attempt++) {
        bool done = true;
        std::error_code ec;
        std::vector<fs::path> zips;
        for (auto& f : fs::directory_iterator(addons_dir(), ec))
            if (!_wcsicmp(f.path().extension().c_str(), L".zip")) zips.push_back(f.path());
        for (auto& z : zips) done = install_zip(z) && done;
        if (done) return;
        Sleep(1000);
    }
    log("FEHLER: ein Add-on ließ sich nicht installieren (Datei gesperrt oder Add-on läuft)");
}

// Wartet auf neue Zip-Dateien und auf Änderungen im Datenordner (config.json, PIN-Datei): dann die Ansicht für die Fenster erneuern
static void watch_addons() {
    HANDLE h[2] = { FindFirstChangeNotificationW(addons_dir().c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME),
                    FindFirstChangeNotificationW(data_dir().c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE) };
    install_zips();
    publish_view();
    DWORD n = h[1] == INVALID_HANDLE_VALUE ? 1 : 2, r;
    while (h[0] != INVALID_HANDLE_VALUE && (r = WaitForMultipleObjects(n, h, FALSE, INFINITE) - WAIT_OBJECT_0) < n) {
        FindNextChangeNotification(h[r]);
        if (!r) install_zips();
        publish_view();
    }
}

// Add-on einrichten (Adminrechte, vom Tray aus): Das Add-on zeigt sein eigenes Fenster. Endet es mit 0, wird es eingeschaltet.
// Der laufende Host liest die Config bei jeder Anfrage neu, ein Neustart ist nicht nötig.
int setup_addon(const std::string& name) {
    auto addons = scan_addons();
    for (auto& a : addons) {
        if (a.name != name || a.manifest.str("setup").empty()) continue;
        if (!load_config(addons)) return 2;
        int code = run_setup(a, make_vars(a, nullptr));   // ohne Sperre: das Fenster des Add-ons bleibt beliebig lange offen
        if (code) return code;
        HANDLE lk = lock_config();
        if (!lk) return 2;
        bool ok = load_config(addons, true);   // könnte sich inzwischen geändert haben
        if (ok) {
            g_cfg["addons"][name]["enabled"] = true;
            ok = write_file(data_dir() + L"\\config.json", g_cfg.dump(2));
        }
        unlock_config(lk);
        return ok ? 0 : 2;
    }
    return 2;
}

int run_host() {
    std::error_code ec;
    fs::create_directories(data_dir() + L"\\logs", ec);
    fs::create_directories(addons_dir(), ec);
    log_to(data_dir() + L"\\poltergeist.log");
    auto addons = scan_addons();
    if (!load_config(addons)) return 2;
    if (!g_cfg.str("log_file").empty()) log_to(widen(g_cfg.str("log_file")));

    std::string port = std::to_string(g_cfg.num("port", 8766)), bind = g_cfg.str("host");
    if (bind == "0.0.0.0") bind = "+";                    // http.sys: alle Adressen
    else if (bind == "127.0.0.1") bind = "localhost";     // geht auch ohne Adminrechte (Entwicklung)
    HANDLE q = nullptr;
    ULONG e = HttpInitialize(HTTPAPI_VERSION_1, HTTP_INITIALIZE_SERVER, nullptr);
    if (!e) e = HttpCreateHttpHandle(&q, 0);
    if (!e) e = HttpAddUrl(q, widen("http://" + bind + ":" + port + "/").c_str(), nullptr);
    if (e) { log("FEHLER: Port " + port + " nicht nutzbar (Fehler " + std::to_string(e) + ")"); return 3; }

    CreateMutexW(nullptr, FALSE, L"Global\\" APP_NAME L".Host");   // daran erkennt das Tray, dass der Host läuft
    std::string names;
    for (auto& a : addons) names += (names.empty() ? "" : ", ") + a.name;
    log("Start. Port " + port + ", Add-ons: " + (names.empty() ? "keine" : names));
    log("Version " + std::string(version_marker()));
    std::thread(watch_addons).detach();
    notify_start();
    update_start();
    publish_view();   // erst jetzt gibt es sicher den Ordner public
    serve(q);
    return 0;
}
