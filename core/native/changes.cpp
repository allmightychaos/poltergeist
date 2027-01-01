// Die Grenze zwischen "ohne Adminrechte ansehen" und "mit Adminrechten ändern":
// - public\settings.json: die nicht geheimen Werte, lesbar für Benutzer (schreibt der Host bzw. der erhöhte Prozess, nie der Benutzer).
// - "--apply <Änderungen>" und "--add-files <Prüfsumme> <Datei>": Die Übergabe steht in der Befehlszeile (keine Zwischendatei, die jemand
//   austauschen könnte). Der erhöhte Prozess vertraut ihr nicht und prüft alles selbst neu.
#include "app.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <algorithm>

static bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
static const Json* conf_of(const Json& cfg, const std::string& name) {
    const Json* p = cfg.find("addons");
    return p ? p->find(name) : nullptr;
}
// Bei beiden Schlüsseln gewinnt "addons" je Add-on, aber "enabled": false gilt aus beiden: "plugins" stammt dann von einer später gelaufenen
// alten Version oder von Hand, und ein dort ausgeschaltetes Entsperren darf nicht wieder angehen.
void plugins_to_addons(Json& c) {
    auto it = std::find(c.k.begin(), c.k.end(), "plugins");
    if (c.type != Json::Obj || it == c.k.end()) return;
    size_t i = it - c.k.begin();
    if (!c.find("addons")) { c.k[i] = "addons"; return; }
    Json old = std::move(c.a[i]);
    c.k.erase(it);
    c.a.erase(c.a.begin() + i);
    Json& now = c["addons"];
    for (size_t j = 0; j < old.k.size(); j++)
        if (!now.find(old.k[j])) now[old.k[j]] = old.a[j];
        else if (!old.a[j].flag("enabled", true)) now[old.k[j]]["enabled"] = false;
}
// Standardwert einer Einstellung, die das Fenster zeigt (Schalter, Zahl oder Text), sonst nullptr
static const Json* default_of(const Addon& a, const std::string& key) {
    const Json* d = a.manifest.find("defaults");
    const Json* v = d ? d->find(key) : nullptr;
    return v && (v->type == Json::Bool || v->type == Json::Num || v->type == Json::Str) ? v : nullptr;
}

bool needs_setup(const Addon& a, const Json* plug) {   // eingerichtet? Dann gibt es die "setup_file" (Pfad aus der Config, sonst Standard)
    std::string sf = a.manifest.str("setup_file");
    if (a.manifest.str("setup").empty() || sf.empty()) return false;
    const Json* d = a.manifest.find("defaults");
    std::string std_path = d ? d->str(sf) : "";
    return !exists(widen(plug ? plug->str(sf, std_path) : std_path));
}

// Nur ausgewählte Werte: nie Token, Geheimnis oder andere Schlüssel der Config, je Add-on nur "enabled" und die Felder aus "settings".
void publish_view() {
    std::wstring file = data_dir() + L"\\public\\settings.json";
    std::string text, old;
    Json c;
    if (!read_file(data_dir() + L"\\config.json", text)) {
        DWORD e = GetLastError();   // gerade beim Ersetzen nicht lesbar: die alte Fassung bleibt, die nächste Änderung schreibt neu
        if (e == ERROR_FILE_NOT_FOUND) DeleteFileW(file.c_str());
        return;
    }
    if (!Json::parse(text, c) || c.type != Json::Obj) { DeleteFileW(file.c_str()); return; }   // kaputt: das Fenster fragt dann nach Adminrechten
    plugins_to_addons(c);
    Json v = Json::object(), confs = Json::object();
    v["ha_ip"] = c.str("ha_ip");
    v["update_check"] = c.str("update_check");
    for (const Addon& a : scan_addons()) {
        const Json* conf = conf_of(c, a.name);
        const Json* d = a.manifest.find("defaults");
        Json o = Json::object();
        bool on = d ? d->flag("enabled", true) : true;
        o["enabled"] = conf ? conf->flag("enabled", on) : on;
        o["todo"] = needs_setup(a, conf);
        const Json* list = a.manifest.find("settings");
        for (size_t i = 0; list && list->type == Json::Arr && i < list->a.size(); i++) {
            std::string key = list->a[i].str("key");
            const Json* def = default_of(a, key);
            if (!def || key == "enabled" || key == "todo") continue;
            const Json* cur = conf ? conf->find(key) : nullptr;
            o[key] = cur && cur->type == def->type ? *cur : *def;
        }
        confs[a.name] = o;
    }
    v["addons"] = confs;
    std::string out = v.dump(2);
    if (read_file(file, old) && old == out) return;
    write_file(file, out);
}

// Zahl prüfen und als JSON-Text liefern. Ganze Zahlen, außer der Standardwert ist eine Dezimalzahl. lo/hi: nullptr = keine Grenze
bool parse_number(const std::wstring& in, bool decimal, const double* lo, const double* hi, std::string& out) {
    std::string s = narrow(in);
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    while (!s.empty() && isspace((unsigned char)s.front())) s.erase(0, 1);
    if (decimal) for (char& c : s) if (c == ',') c = '.';
    size_t i = !s.empty() && s[0] == '-', d = i;
    while (i < s.size() && isdigit((unsigned char)s[i])) i++;
    if (i == d || s.size() > 15) return false;
    bool dot = decimal && i < s.size() && s[i] == '.';
    if (dot) {
        size_t e = ++i;
        while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        if (i == e) return false;
    }
    double v = strtod(s.c_str(), nullptr);
    if (i != s.size() || (lo && v < *lo) || (hi && v > *hi)) return false;
    char b[32];
    if (dot) sprintf_s(b, "%.15g", v); else sprintf_s(b, "%lld", (long long)v);
    out = b;
    return true;
}

static bool plain_text(const Json& v) {   // Text ohne Steuerzeichen (ein NUL würde Pfade und Adressen abschneiden)
    return v.type == Json::Str && v.s.size() <= 4096 && std::none_of(v.s.begin(), v.s.end(), [](unsigned char c) { return c < 0x20; });
}

// Ein Wert eines Add-ons: nur "enabled" und die Felder aus "settings", Typ wie der Standardwert, Zahlen in den Grenzen des Manifests
static bool check_value(const Addon& a, const Json& cfg, const std::string& key, const Json& v, Json& out) {
    out = v;
    if (key == "enabled") return v.type == Json::Bool && !(v.b && needs_setup(a, conf_of(cfg, a.name)));
    const Json* def = default_of(a, key);
    const Json* list = a.manifest.find("settings");
    const Json* s = nullptr;
    for (size_t i = 0; list && list->type == Json::Arr && i < list->a.size(); i++)
        if (list->a[i].str("key") == key) { s = &list->a[i]; break; }
    if (!def || !s || v.type != def->type) return false;
    if (v.type == Json::Str) return plain_text(v);
    if (v.type != Json::Num) return true;
    double lo = 0, hi = 0;
    const Json *mn = s->find("min"), *mx = s->find("max");
    bool has_lo = mn && mn->type == Json::Num, has_hi = mx && mx->type == Json::Num;
    if (has_lo) lo = atof(mn->s.c_str());
    if (has_hi) hi = atof(mx->s.c_str());
    return parse_number(widen(v.s), def->s.find_first_of(".eE") != std::string::npos, has_lo ? &lo : nullptr, has_hi ? &hi : nullptr, out.s);
}

// Der Ablauf, damit nichts verloren geht: alles prüfen, Firewall (ohne Sperre, netsh dauert), dann unter der Sperre
// config.json frisch lesen, nur die geänderten Werte eintragen, schreiben. Scheitert das, kommt die Firewall-Regel auf die alte Adresse zurück.
// ch: {"ha_ip": "…", "update_check": "…", "addons": {"name": {"feld": Wert}}}. Ein ungültiger Eintrag verwirft alles.
Apply apply_changes(const Json& ch) {
    auto addons = scan_addons();
    Json c;   // frisch lesen: Host und Einrichten haben seit dem Öffnen evtl. selbst geschrieben
    if (!read_config(addons, c)) return APPLY_BROKEN;
    if (ch.type != Json::Obj || ch.k.empty()) return APPLY_INVALID;
    struct Value { std::string addon, key; Json v; };
    std::vector<Value> values;
    const Json *ip = nullptr, *mode = nullptr;
    for (size_t i = 0; i < ch.k.size(); i++) {
        const std::string& k = ch.k[i];
        const Json& v = ch.a[i];
        if (k == "ha_ip" && plain_text(v) && valid_ip(widen(v.s))) ip = &v;
        else if (k == "update_check" && v.type == Json::Str && (v.s == "off" || v.s == "daily" || v.s == "weekly")) mode = &v;
        else if (k == "addons" && v.type == Json::Obj) {
            for (size_t j = 0; j < v.k.size(); j++) {
                const Json& fields = v.a[j];
                auto a = std::find_if(addons.begin(), addons.end(), [&](const Addon& x) { return x.name == v.k[j]; });
                if (a == addons.end() || fields.type != Json::Obj) return APPLY_INVALID;
                for (size_t f = 0; f < fields.k.size(); f++) {
                    Json out;
                    if (!check_value(*a, c, fields.k[f], fields.a[f], out)) return APPLY_INVALID;
                    values.push_back({ a->name, fields.k[f], out });
                }
            }
        } else return APPLY_INVALID;
    }
    std::string old_ip = c.str("ha_ip");
    std::wstring port = std::to_wstring(c.num("port", 8766));
    bool fw = false;
    if (ip && !data_dir_custom()) {
        if (!set_firewall(port, widen(ip->s))) return APPLY_FIREWALL;   // nur bei Erfolg die neue Adresse speichern
        fw = true;
    }
    Apply err = APPLY_OK;
    if (HANDLE lk = lock_config()) {
        if (!read_config(addons, c, true)) err = APPLY_BROKEN;
        else {
            if (ip) c["ha_ip"] = ip->s;
            for (const Value& v : values)
                if (c["addons"].find(v.addon)) c["addons"][v.addon][v.key] = v.v;
            if (mode) c["update_check"] = mode->s;
            if (!write_file(data_dir() + L"\\config.json", c.dump(2))) err = APPLY_WRITE;
        }
        unlock_config(lk);
    } else err = APPLY_BUSY;
    if (!err) publish_view();
    else if (fw && valid_ip(widen(old_ip))) set_firewall(port, widen(old_ip));   // die Datei hat die neue Adresse nicht, die Regel auch nicht
    return err;
}

// Diese exe mit Adminrechten starten und auf ihr Ende warten (das Fenster w bleibt solange gesperrt, aber gezeichnet).
// Rückgabe: Exit-Code, -1 = nicht gestartet (Windows-Abfrage abgelehnt).
int run_elevated(HWND w, const std::wstring& args) {
    std::wstring self = exe_path(), all = args;
    if (data_dir_custom()) all += L" --data \"" + data_dir() + L"\"";
    // Tests (nur mit --data): ohne Windows-Abfrage starten; der neue Prozess gilt als "erhöht" und liest die Config selbst
    bool test = data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_NO_UAC", nullptr, 0);
    if (test) SetEnvironmentVariableW(L"POLTERGEIST_PUBLIC", nullptr);
    if (all.size() > 30000) {   // längste Befehlszeile, die Windows annimmt
        MessageBoxW(w, T(L"Zu viel auf einmal. Bitte in kleineren Schritten.", L"Too much at once. Please do it in smaller steps."), APP_NAME, MB_ICONERROR);
        return -1;
    }
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.hwnd = w;
    x.lpVerb = test ? L"open" : L"runas";
    x.lpFile = self.c_str();
    x.lpParameters = all.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) || !x.hProcess) return -1;
    if (w) EnableWindow(w, FALSE);
    MSG m;
    while (MsgWaitForMultipleObjects(1, &x.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    DWORD code = 1;
    GetExitCodeProcess(x.hProcess, &code);
    CloseHandle(x.hProcess);
    if (w) { EnableWindow(w, TRUE); SetForegroundWindow(w); }
    return (int)code;
}

std::string sha256_file(HANDLE h, HANDLE copy) {   // ab der aktuellen Position bis zum Ende, "" bei Fehler; copy: dieselben Bytes auch dorthin schreiben
    BCRYPT_HASH_HANDLE hash;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)) return "";
    std::vector<unsigned char> buf(1 << 16);
    DWORD n = 0, written = 0;
    bool ok = true;
    while ((ok = ReadFile(h, buf.data(), (DWORD)buf.size(), &n, nullptr) != 0) && n)
        if (BCryptHashData(hash, buf.data(), n, 0) || (copy && (!WriteFile(copy, buf.data(), n, &written, nullptr) || written != n))) { ok = false; break; }
    unsigned char d[32];
    ok = !BCryptFinishHash(hash, d, sizeof d, 0) && ok;
    BCryptDestroyHash(hash);
    std::string out;
    char t[3];
    for (unsigned char c : d) { sprintf_s(t, "%02x", c); out += t; }
    return ok ? out : "";
}

// Eine gewählte Zip-Datei in den Add-on-Ordner kopieren, aber nur mit genau dem Inhalt, der gewählt wurde. Prüfsumme und Kopie entstehen
// in einem Durchgang aus denselben gelesenen Bytes (ein zweites Lesen könnte bei Netzpfaden oder zugeordnetem Speicher anderes liefern).
static bool add_file(const std::string& hash, const std::wstring& src) {
    std::wstring name = src.substr(src.find_last_of(L'\\') + 1);
    if (name.size() <= 4 || _wcsicmp(name.c_str() + name.size() - 4, L".zip") || name.find_first_of(L":/") != std::wstring::npos) return false;
    HANDLE in = CreateFileW(src.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (in == INVALID_HANDLE_VALUE) return false;
    std::wstring dst = addons_dir() + L"\\" + name, tmp = dst + L".neu";
    bool ok = GetFileType(in) == FILE_TYPE_DISK && !hash.empty();
    if (ok) {
        HANDLE out = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        ok = out != INVALID_HANDLE_VALUE;
        if (ok) {
            ok = sha256_file(in, out) == hash;
            CloseHandle(out);
            ok = ok && MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
            if (!ok) DeleteFileW(tmp.c_str());
        }
    }
    CloseHandle(in);
    return ok;
}

int add_files(const std::vector<std::wstring>& a) {   // Paare aus Prüfsumme und Pfad
    if (a.empty() || a.size() % 2) return 1;
    for (size_t i = 0; i < a.size(); i += 2) {
        if (add_file(narrow(a[i]), a[i + 1])) continue;
        if (!quiet()) MessageBoxW(nullptr, (std::wstring(T(L"Konnte nicht kopiert werden:\n", L"Couldn\u2019t copy:\n")) + a[i + 1]).c_str(), APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
        return 1;
    }
    return 0;   // das Auspacken übernimmt der Host
}
