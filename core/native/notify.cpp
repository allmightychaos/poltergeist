// Meldungen an Home Assistant: "changed" (gesperrt, entsperrt, an-/abgemeldet, Host gestartet, aufgewacht, angezeigtes Programm gestartet oder beendet), "suspend", "shutdown".
// Die Meldung enthält nur die Ereignisart; HA fragt danach selbst /status ab. Ziel ist die Adresse, von der die Anmeldung kam.
// Im Leerlauf läuft nichts: ein Nachrichten-Thread wartet auf Windows, der Sende-Thread auf eine Bedingung. Timer gibt es nur
// während eines Wiederholversuchs oder des Nachmeldens. Gesendet wird über einen Winsock-Socket (klartext HTTP), ohne WinHTTP.
#include "app.h"
#include <ws2tcpip.h>
#include <wtsapi32.h>
#include <powrprof.h>
#include <winevt.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>

struct Sub { std::string ip, id; int port = 0; };

static std::mutex g_m, g_wm;               // g_wm ordnet gleichzeitige Anmeldungen; auf die Platte wird nie unter g_m geschrieben
static std::condition_variable g_cv;
static Sub g_sub;                          // id leer = kein Abo
static bool g_want, g_retry, g_follow;     // "changed" ist zu melden / bei Fehlschlag wiederholen / einmal nachmelden
static ULONGLONG g_due, g_until;           // nächster Versuch / Ende der Wiederholungen
static DWORD g_gap;                        // Abstand zum nächsten Wiederholversuch (ms), verdoppelt sich
static ULONGLONG g_quiet;                  // bis dahin (nach "suspend"/"shutdown") werden Sitzungsereignisse verworfen; "aufgewacht" hebt es auf
static std::string g_last;                 // letzter geloggter Grund eines fehlgeschlagenen Versuchs von "changed" (gegen Log-Flut)
static std::atomic<unsigned> g_gen;        // zählt jedes Ereignis; ein laufender Versuch bricht ab, sobald sich der Wert ändert
static UINT g_test;                        // nur mit --data: registrierte Fensternachricht, um Stromereignisse nachzustellen

static std::wstring file() { return data_dir() + L"\\webhook.json"; }

static bool hex_id(const std::string& s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
// webhook_id und port streng prüfen (Body der Anmeldung und webhook.json); ip kommt nie aus dem Body, Unbekanntes wird ignoriert
static bool read_sub(const Json& j, Sub& s) {
    auto p = j.find("port");
    s.id = j.str("webhook_id");
    if (!hex_id(s.id) || !p || p->type != Json::Num || p->s.empty() || p->s.size() > 5) return false;
    if (!std::all_of(p->s.begin(), p->s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    s.port = atoi(p->s.c_str());
    return s.port >= 1 && s.port <= 65535;
}

std::string notify_push(const std::string& ip) {   // nur für die Adresse, die angemeldet hat: wer anders fragt, sieht das Abo nicht
    std::lock_guard<std::mutex> l(g_m);
    return g_sub.id.empty() || g_sub.ip != ip ? "" : sha256(g_sub.id).substr(0, 16);
}

Reply notify_subscribe(const std::string& ip, const Json& body) {
    Reply r;
    Sub s;
    s.ip = ip;
    if (!read_sub(body, s)) { r.code = 400; r.body["error"] = "bad_request"; return r; }
    std::lock_guard<std::mutex> w(g_wm);
    bool same;
    {
        std::lock_guard<std::mutex> l(g_m);
        same = g_sub.ip == s.ip && g_sub.id == s.id && g_sub.port == s.port;
    }
    if (!same) {   // Unverändertes wird nicht neu geschrieben
        Json j = Json::object();
        j["ip"] = s.ip;
        j["webhook_id"] = s.id;
        j["port"] = Json::number(s.port);
        if (!write_file(file(), j.dump(2))) { log("FEHLER: webhook.json nicht schreibbar"); r.code = 500; r.body["error"] = "write_failed"; return r; }
        {
            std::lock_guard<std::mutex> l(g_m);
            g_sub = s;
        }
        log(ip + " Anmeldung für Meldungen: Port " + std::to_string(s.port));   // die Kennung steht nie im Log
    }
    r.code = 200;
    r.body["status"] = "subscribed";
    return r;
}

// ---------------------------------------------------------------- Senden
// Wartet auf das Socket-Ereignis (POLLIN/POLLOUT) in Scheiben von 100 ms bis zum Endzeitpunkt; bricht ab, wenn sich g_gen ändert.
static bool wait_for(SOCKET sock, short events, ULONGLONG end, unsigned gen) {
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (g_gen != gen || now >= end) return false;
        WSAPOLLFD p = { sock, events, 0 };
        int n = WSAPoll(&p, 1, (INT)std::min<ULONGLONG>(end - now, 100));
        if (n > 0) return true;
        if (n < 0) return false;
    }
}

// POST /api/webhook/<Kennung> mit {"event": ..}: ein Versuch mit EINEM Endzeitpunkt (ms ab jetzt) für Verbinden, Senden und Statuszeile.
// Nur die Statuszeile zählt (2xx), höchstens 256 Byte werden gelesen. Kein Proxy, keine Umleitung. Die IPv6-Scope-Id der Remote-Adresse
// kennt der Host nicht (http.sys liefert sie hier nicht mit): link-lokale Ziele klappen daher nicht.
// Bei Misserfolg steht in why die Phase und der Grund (nie die Kennung); leer, wenn der Versuch abgebrochen wurde (g_gen hat sich geändert).
// Vor jedem Senden werden Endzeit und g_gen erneut geprüft; nach einem Misserfolg schließt SO_LINGER mit 0 hart, damit Windows nichts verspätet zustellt.
static bool post(const Sub& s, const char* event, DWORD ms, unsigned gen, std::string& why) {
    ULONGLONG end = GetTickCount64() + ms;
    bool v6 = s.ip.find(':') != std::string::npos;
    sockaddr_storage addr = {};
    why = "Adresse ungültig";
    if (v6) { auto a = (sockaddr_in6*)&addr; a->sin6_family = AF_INET6; a->sin6_port = htons((u_short)s.port); if (inet_pton(AF_INET6, s.ip.c_str(), &a->sin6_addr) != 1) return false; }
    else { auto a = (sockaddr_in*)&addr; a->sin_family = AF_INET; a->sin_port = htons((u_short)s.port); if (inet_pton(AF_INET, s.ip.c_str(), &a->sin_addr) != 1) return false; }
    SOCKET sock = socket(addr.ss_family, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) { why = "Socket, Fehler " + std::to_string(WSAGetLastError()); return false; }
    u_long nb = 1;
    ioctlsocket(sock, FIONBIO, &nb);
    std::string body = std::string("{\"event\": \"") + event + "\"}";
    std::string req = "POST /api/webhook/" + s.id + " HTTP/1.1\r\nHost: " + (v6 ? "[" + s.ip + "]" : s.ip) + ":" + std::to_string(s.port) +
                      "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    auto fail = [&](const char* phase, int err) { if (why.empty()) why = std::string(phase) + (err ? ", Fehler " + std::to_string(err) : ", Zeitlimit"); };
    auto stop = [&] { return g_gen != gen || GetTickCount64() >= end; };
    why.clear();
    int e = connect(sock, (sockaddr*)&addr, v6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in)) == 0 ? 0 : WSAGetLastError();
    if (e == WSAEWOULDBLOCK) {
        if (wait_for(sock, POLLOUT, end, gen)) { int len = sizeof e; e = 0; getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&e, &len); }   // nach dem Warten: wurde verbunden?
        else e = 0, fail("Verbinden", 0);
    }
    if (e) fail("Verbinden", e);
    size_t sent = 0;
    while (why.empty() && sent < req.size()) {
        if (stop()) { fail("Senden", 0); break; }
        int n = send(sock, req.data() + sent, (int)(req.size() - sent), 0);
        if (n > 0) sent += n;
        else if (int w = WSAGetLastError(); w != WSAEWOULDBLOCK) fail("Senden", w);
        else if (!wait_for(sock, POLLOUT, end, gen)) fail("Senden", 0);
    }
    std::string line;
    char buf[256];
    while (why.empty() && line.size() < sizeof buf && line.find("\r\n") == std::string::npos) {
        int n = recv(sock, buf, (int)(sizeof buf - line.size()), 0);
        if (n > 0) line.append(buf, n);
        else if (n == 0) break;
        else if (int w = WSAGetLastError(); w != WSAEWOULDBLOCK) fail("Antwort", w);
        else if (!wait_for(sock, POLLIN, end, gen)) fail("Antwort", 0);
    }
    bool ok = false;
    if (why.empty()) {
        bool http = line.size() >= 12 && !line.compare(0, 5, "HTTP/") && line[8] == ' ' && isdigit((unsigned char)line[9]) && isdigit((unsigned char)line[10]) && isdigit((unsigned char)line[11]);
        ok = http && line[9] == '2';
        if (!ok) why = http ? "Antwort, Status " + line.substr(9, 3) : "Antwort, ungültig";
    }
    if (g_gen != gen && !ok) why.clear();
    if (!ok) { linger l = { 1, 0 }; setsockopt(sock, SOL_SOCKET, SO_LINGER, (char*)&l, sizeof l); }
    closesocket(sock);
    return ok;
}

// "changed" vormerken. retry: bis zu 5 Minuten mit wachsendem Abstand wiederholen (nach Start und Aufwachen ist das Netz oft noch nicht da).
// follow: einmal nach 2 s nachmelden: `locked` in /status kommt aus dem Programm LogonUI.exe, und das Ereignis von Windows kann vor dessen
// Start bzw. Ende kommen; HA würde sonst den alten Wert lesen.
// Nach "suspend"/"shutdown" gelten bis "aufgewacht" (retry) höchstens 10 s lang Sitzungsereignisse (kein retry) als verworfen: sie dürfen
// das gerade sendende "suspend" nicht abbrechen. GetTickCount64 läuft im Standby weiter; bleibt "aufgewacht" aus, löst sich das von selbst.
static void changed(bool retry, bool follow) {
    std::lock_guard<std::mutex> l(g_m);
    ULONGLONG now = GetTickCount64();
    if (retry) g_quiet = 0;
    else if (now < g_quiet) return;
    if (g_sub.id.empty()) return;
    g_gen++;
    g_follow = g_follow || follow || (g_want && !g_retry && g_due > now);   // ein noch wartendes Nachmelden nicht verschlucken
    g_want = true;
    g_due = now;
    if (retry) { g_retry = true; g_until = now + 300000; g_gap = 1000; g_last.clear(); }
    g_cv.notify_one();
}

// Programme, deren Laufen ein Add-on anzeigt (z. B. ein Spiel): je Programm wartet ein Thread auf das Ende, ohne CPU zu brauchen.
bool notify_when_ended(DWORD pid) {
    static std::mutex m;
    static std::set<DWORD> watched;
    std::lock_guard<std::mutex> l(m);
    if (pid == GetCurrentProcessId() || watched.count(pid)) return false;
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return false;   // schon beendet oder geschützt: dann bleibt es bei der Abfrage
    watched.insert(pid);
    std::thread([h, pid] {
        WaitForSingleObject(h, INFINITE);
        {
            std::lock_guard<std::mutex> l(m);
            watched.erase(pid);   // vor CloseHandle: danach kann Windows die Nummer neu vergeben
        }
        CloseHandle(h);
        changed(false, true);
    }).detach();
    return true;
}

// Das Tray setzt "Changed", sobald ein solches Programm ein Fenster nach vorn bringt. Dem Signal wird nicht getraut (jeder angemeldete
// Benutzer darf es setzen): gemeldet wird nur, wenn wirklich eines läuft, das noch nicht beobachtet wird. Eigener Thread, weil die
// Update-Suche lange blockieren kann.
static void watch_started(HANDLE signal) {
    while (WaitForSingleObject(signal, INFINITE) == WAIT_OBJECT_0) {
        std::vector<Process> running = processes();
        bool fresh = false;
        for (auto& a : scan_addons())
            if (auto st = a.manifest.find("status"))
                for (auto& s : st->a) {
                    std::wstring exe = widen(s.str("process"));
                    for (auto& p : running)
                        if (!_wcsicmp(p.name.c_str(), exe.c_str()) && notify_when_ended(p.pid)) fresh = true;
                }
        if (fresh) changed(false, false);
        Sleep(1000);   // höchstens eine Prüfung je Sekunde, egal wie oft jemand das Ereignis setzt; ein Signal währenddessen bleibt gesetzt
    }
}

// "suspend"/"shutdown": wartende und laufende Versuche von "changed" werden abgebrochen (nie nach dem Ereignis gesendet), dann wird
// synchron gesendet, höchstens ms lang (Windows gibt dem Standby rund 2 s). Ein hängender anderer Versuch hält das nicht auf.
static void final_event(const char* event, DWORD ms) {
    Sub s;
    unsigned gen;
    {
        std::lock_guard<std::mutex> l(g_m);
        gen = ++g_gen;
        g_want = g_retry = g_follow = false;
        g_quiet = GetTickCount64() + 10000;
        s = g_sub;
    }
    if (s.id.empty()) return;
    std::string why;
    bool ok = post(s, event, ms, gen, why);
    log(std::string("Meldung '") + event + "' " + (ok ? "gesendet" : "fehlgeschlagen" + (why.empty() ? "" : ": " + why)));
}

static void worker() {
    std::unique_lock<std::mutex> l(g_m);
    for (;;) {
        g_cv.wait(l, [] { return g_want; });
        ULONGLONG now = GetTickCount64();
        if (g_due > now) { g_cv.wait_for(l, std::chrono::milliseconds(g_due - now)); continue; }
        unsigned gen = g_gen;
        Sub s = g_sub;
        l.unlock();
        std::string why;
        bool ok = post(s, "changed", 3000, gen, why);
        l.lock();
        if (gen != g_gen) continue;   // währenddessen kam ein neues Ereignis oder "suspend"/"shutdown": der Zustand gehört dem neuen
        now = GetTickCount64();
        if (ok) {
            log("Meldung 'changed' gesendet");
            g_want = g_retry = false;
            g_last.clear();
            if (g_follow) { g_follow = false; g_want = true; g_due = now + 2000; }
        } else {
            if (why != g_last) log("Meldung 'changed' fehlgeschlagen: " + why);   // erster Fehlschlag oder anderer Grund, nicht jeder Versuch
            g_last = why;
            if (g_retry && now < g_until) {
                g_due = now + g_gap;
                g_gap = std::min<DWORD>(g_gap * 2, 15000);
                continue;
            }
            log("FEHLER: Meldung 'changed' nicht zugestellt");
            g_want = g_retry = g_follow = false;
        }
    }
}

// ---------------------------------------------------------------- Ereignisse von Windows
// Standby und Aufwachen: PowerRegisterSuspendResumeNotification mit Rückruf (laut Doku muss Flags DEVICE_NOTIFY_CALLBACK sein; Typen
// PBT_APMSUSPEND, PBT_APMRESUMEAUTOMATIC/-SUSPEND). Der Host ist kein Dienst, und der Rückruf hängt an keiner Nachrichtenschleife, die
// beim Einschlafen noch drankommen müsste. PBT_APMSUSPEND gibt Windows "approximately two seconds": daher das kurze Limit.
// Unbelegt (die Doku schweigt zu Sitzung 0): ob der Rückruf hier wirklich kommt; bei Modern Standby (S0ix) gibt es kein Suspend-Ereignis.
// Herunterfahren oder Neustart: Windows schreibt dafür das Ereignis 1074 ins Systemprotokoll, sobald jemand es anstößt, also solange
// das Netz noch da ist. WM_ENDSESSION unten kam auf dem PC nie an (Sitzung 0). Bricht jemand das Herunterfahren ab, stellt die Abfrage von HA
// (alle 15 s) den Zustand wieder richtig.
static const UINT TEST_SHUTDOWN = 1074;    // nur mit --data: stellt das Ereignis nach
static DWORD WINAPI on_shutdown(EVT_SUBSCRIBE_NOTIFY_ACTION action, PVOID, EVT_HANDLE) {
    if (action == EvtSubscribeActionDeliver) final_event("shutdown", 800);
    return 0;
}
static void watch_shutdown() {   // das Abo gilt bis zum Ende des Hosts
    if (EvtSubscribe(nullptr, nullptr, L"System", L"*[System[Provider[@Name='User32'] and EventID=1074]]", nullptr, nullptr, on_shutdown,
                     EvtSubscribeToFutureEvents)) log("Meldungen: Herunterfahren aus dem Systemprotokoll");
    else log("FEHLER: kein Ereignis für das Herunterfahren (Fehler " + std::to_string(GetLastError()) + ")");
}

static void power_event(ULONG type) {
    if (type == PBT_APMSUSPEND) final_event("suspend", 1300);
    else if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) changed(true, true);
}
static ULONG CALLBACK on_power(PVOID, ULONG type, PVOID) { power_event(type); return 0; }

// Scheitert die Anmeldung beim Start, wird sie einmal nach 30 s wiederholt (einmaliger Timer am Fenster, danach KillTimer; kein Dauer-Timer).
static bool sessions(HWND h) {
    if (WTSRegisterSessionNotification(h, NOTIFY_FOR_ALL_SESSIONS)) { log("Meldungen: Sitzungsereignisse aller Sitzungen"); return true; }
    if (WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION)) { log("Meldungen: Sitzungsereignisse nur dieser Sitzung (Fehler " + std::to_string(GetLastError()) + ")"); return true; }
    log("FEHLER: keine Sitzungsereignisse (Fehler " + std::to_string(GetLastError()) + ")");
    return false;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == 1) { KillTimer(h, 1); sessions(h); return 0; }
    if (m == WM_WTSSESSION_CHANGE) {
        if (w == WTS_SESSION_LOCK || w == WTS_SESSION_UNLOCK || w == WTS_SESSION_LOGON || w == WTS_SESSION_LOGOFF) changed(false, true);
        return 0;
    }
    // Herunterfahren oder Neustart (kein Abmelden eines Benutzers), nie verzögern: nur das kurze Limit; WM_QUERYENDSESSION bleibt TRUE.
    // Unbelegt: Die Doku sagt nicht, ob ein Fenster eines Nicht-Dienstes in Sitzung 0 WM_ENDSESSION bekommt. Sonst bleibt es beim Abfragen.
    if (m == WM_ENDSESSION) {
        if (w && !(l & ENDSESSION_LOGOFF)) final_event("shutdown", 800);
        return 0;
    }
    if (g_test && m == g_test) {
        if (w == TEST_SHUTDOWN) on_shutdown(EvtSubscribeActionDeliver, nullptr, nullptr);
        else power_event((ULONG)w);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// Ein normales, nie gezeigtes Fenster: Message-only-Fenster (HWND_MESSAGE) bekommen keine Broadcasts wie WM_ENDSESSION.
static void ui() {
    // Vor dem Start der Remotedesktopdienste scheitert die Anmeldung mit RPC_S_INVALID_BINDING (Doku), und der Host startet beim
    // Systemstart: erst auf Global\TermSrvReadyEvent warten (fehlt es, sofort), dann erst das Fenster anlegen, damit es nie ungepumpt steht.
    if (HANDLE ready = OpenEventW(SYNCHRONIZE, FALSE, L"Global\\TermSrvReadyEvent")) { WaitForSingleObject(ready, 180000); CloseHandle(ready); }
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"Poltergeist.Notify";
    HWND h = RegisterClassW(&c) ? CreateWindowExW(0, c.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, nullptr) : nullptr;
    if (!h) { log("FEHLER: Fenster für Meldungen nicht möglich"); return; }
    if (!sessions(h)) SetTimer(h, 1, 30000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
}

void notify_start() {
    std::string text;
    Json j;
    Sub s;
    if (read_file(file(), text)) {   // fehlt die Datei, gibt es kein Abo; eine kaputte wird nur gemeldet
        if (Json::parse(text, j) && j.type == Json::Obj && read_sub(j, s) && !(s.ip = j.str("ip")).empty() &&
            s.ip.size() <= 45 && std::all_of(s.ip.begin(), s.ip.end(), [](char c) { return isxdigit((unsigned char)c) || c == '.' || c == ':'; }))
            g_sub = s;
        else log("FEHLER: webhook.json ungültig, kein Abo");
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (data_dir_custom()) g_test = RegisterWindowMessageW(L"Poltergeist.Test");
    static DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params = { on_power, nullptr };
    static HPOWERNOTIFY reg;
    DWORD e = PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &params, &reg);
    if (e) log("FEHLER: keine Stromereignisse (Fehler " + std::to_string(e) + ")");
    watch_shutdown();
    if (HANDLE started = make_event(L"Changed", false)) std::thread(watch_started, started).detach();
    std::thread(ui).detach();
    std::thread(worker).detach();
    changed(true, false);
}
