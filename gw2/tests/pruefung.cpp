// Testprogramm (nicht im Release): Ablauflogik mit Attrappen und Bildvergleich auf Bilddateien. Keine Eingaben, kein Bildschirm.
//   pruefung.exe liste                             Namen aller Testfälle
//   pruefung.exe test <name> <images> <tmp>        ein Testfall, Exit 0 = bestanden
//   pruefung.exe find <images> <bild>...           Güte und Position je Knopf, dazu die Dauer
#include "../native/ablauf.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <random>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { printf("Zeile %d: %s\n", __LINE__, #x); failures++; } } while (0)

static std::wstring g_images, g_tmp;

static Match hit(double score, int x = 0, int y = 0) { return { score, x || y, x, y }; }
static const Match NONE = hit(0.1), LOGIN = hit(1.0, 10, 20), PLAY = hit(1.0, 30, 40);

struct Fake : System {
    double clock = 0;
    std::vector<Scan> scans;                               // je Scan ein Eintrag, der letzte bleibt stehen
    std::function<Scan(double)> scan_at;                   // oder: Zeit -> Scan
    std::function<Point(double, size_t)> mouse;            // Standard: Maus bleibt, wo geklickt wurde
    std::function<uint32_t(double)> keys = [](double) { return 1000u; };   // Tick der letzten Eingabe
    bool running = false, click_ok = true;                 // running: läuft schon vor dem Start
    double closed_after = -1;
    std::vector<bool> alive_seq;                           // Antworten von gw2_running() nach dem Start (danach läuft es)
    std::vector<std::pair<int, int>> clicks;
    int started = 0, focus_calls = 0, alt = 0, raised = 0;
    size_t calls = 0, alive_i = 0;
    Point last;
    std::vector<Window> windows = { 77 };
    Window front = 77;

    void log(const std::string&) override {}
    double now() override { return clock; }
    void sleep(double s) override { clock += s; }
    uint32_t tick() override { return 1000; }
    bool last_input(uint32_t& out) override { out = keys(clock); return true; }
    Point cursor() override { return mouse ? mouse(clock, clicks.size()) : last; }
    bool set_cursor(int x, int y) override {
        clicks.push_back({ x, y });
        last = { x, y };
        return click_ok;
    }
    uint32_t last_error() override { return 5; }
    void mouse_event(uint32_t) override {}
    void keybd_event(uint8_t, uint32_t) override { alt++; }
    bool gw2_running() override {
        if (!started) return running;
        if (alive_i < alive_seq.size()) return alive_seq[alive_i++];
        return closed_after < 0 || clock < closed_after;
    }
    void launch(const std::wstring&) override { started++; }
    std::vector<Window> gw2_windows() override { focus_calls++; return windows; }
    Window foreground() override { return front; }
    bool is_iconic(Window) override { return false; }
    void restore(Window) override {}
    void raise(Window w, Window) override { CHECK(w == 77); raised++; }
    void load_templates(const Settings&) override {}
    Scan scan() override {
        if (scan_at) return scan_at(clock);
        size_t i = calls++;
        return scans[i < scans.size() ? i : scans.size() - 1];
    }
};

using Clicks = std::vector<std::pair<int, int>>;
static const Clicks BOTH = { { 10, 20 }, { 30, 40 } }, ONE = { { 10, 20 } }, TWICE = { { 10, 20 }, { 10, 20 } }, PLAY_ONLY = { { 30, 40 } };

static std::string run(Fake& f, int login_timeout = 5, int play_timeout = 300) {
    Settings c;
    c.login_timeout = login_timeout;
    c.play_timeout = play_timeout;
    return Flow(f, c).run();
}

// ---- Bilder ----

static Gray noise(int w, int h) {
    std::mt19937 rng(1);
    Gray g(w, h);
    for (auto& p : g.px) p = (uint8_t)(rng() % 255);
    return g;
}

static void paste(Gray& dst, const Gray& src, int x0, int y0) {
    for (int y = 0; y < src.h; y++)
        for (int x = 0; x < src.w; x++) dst.px[(size_t)(y0 + y) * dst.w + x0 + x] = src.px[(size_t)y * src.w + x];
}

static Gray image(const wchar_t* name) { return load_gray(g_images + L"\\" + name); }

static std::map<std::string, std::function<void()>> tests = {
    { "login_dann_spielen", [] {
        Fake f;
        f.scans = { { LOGIN, NONE }, { NONE, NONE }, { NONE, PLAY } };
        CHECK(run(f) == "ok"); CHECK(f.clicks == BOTH); CHECK(f.started == 1);
    } },
    { "spielen_direkt_ohne_login_klick", [] {
        Fake f;
        f.scans = { { NONE, PLAY } };
        CHECK(run(f) == "ok"); CHECK(f.clicks == PLAY_ONLY);
    } },
    { "laeuft_schon_startet_und_klickt_nichts", [] {
        Fake f;
        f.running = true;
        CHECK(run(f) == "already-running"); CHECK(f.clicks.empty()); CHECK(f.started == 0);
    } },
    { "timeout_ohne_buttons", [] {
        Fake f;
        f.scans = { { NONE, NONE } };
        CHECK(run(f, 0) == "timeout-login"); CHECK(f.clicks.empty());
    } },
    { "login_schlaegt_fehl_genau_zwei_klicks_dann_ende", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        CHECK(run(f) == "login-failed"); CHECK(f.clicks == TWICE);
    } },
    { "maus_bewegt_kein_zweiter_klick", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        f.mouse = [](double t, size_t) { return t < 10 ? Point{ 10, 20 } : Point{ 500, 500 }; };
        CHECK(run(f) == "user-active"); CHECK(f.clicks == ONE);
    } },
    { "spiel_beendet", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        f.closed_after = 8;
        CHECK(run(f) == "closed"); CHECK(f.clicks == ONE);
    } },
    { "anmelden_weg_und_spielen_erst_nach_langem_update", [] {
        Fake f;
        f.scan_at = [](double t) { return t < 6 ? Scan{ LOGIN, NONE } : Scan{ NONE, t > 120 ? PLAY : NONE }; };
        CHECK(run(f) == "ok"); CHECK(f.clicks == BOTH);
    } },
    { "phase_1_nutzer_am_pc_fenster_kommt_nur_einmal_nach_vorn", [] {
        Fake f;
        f.scans = { { NONE, NONE } };
        f.keys = [](double t) { return t < 1 ? 1000u : 5000u; };
        CHECK(run(f, 30) == "timeout-login"); CHECK(f.clicks.empty()); CHECK(f.focus_calls == 1);
    } },
    { "phase_1_niemand_da_fenster_wird_wieder_geholt", [] {
        Fake f;
        f.scans = { { NONE, NONE } };
        CHECK(run(f, 30) == "timeout-login"); CHECK(f.focus_calls > 5);
    } },
    { "vor_dem_login_klick_noch_einmal", [] {
        Fake f;
        f.scans = { { NONE, NONE }, { NONE, NONE }, { LOGIN, NONE }, { NONE, NONE } };
        CHECK(run(f, 5, 5) == "timeout-play"); CHECK(f.clicks == ONE); CHECK(f.focus_calls == 3 + 1 + 3);
    } },
    { "tastatur_des_nutzers_kein_fokus_und_kein_zweiter_klick", [] {
        Fake f;
        f.scan_at = [](double t) { return Scan{ t < 6 ? LOGIN : NONE, NONE }; };
        f.keys = [](double t) { return t < 8 ? 1000u : 5000u; };
        CHECK(run(f, 5, 30) == "timeout-play"); CHECK(f.clicks == ONE); CHECK(f.focus_calls == 2 + 1);
    } },
    { "tastatur_waehrend_anmelden_sichtbar_user_active", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        f.keys = [](double t) { return t < 8 ? 1000u : 5000u; };
        CHECK(run(f) == "user-active"); CHECK(f.clicks == ONE); CHECK(f.focus_calls == 2);
    } },
    { "eigene_eingabe_beim_entsperren_zaehlt_nicht", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        CHECK(run(f) == "login-failed"); CHECK(f.clicks == TWICE);
    } },
    { "klick_scheitert_ist_nicht_ok", [] {
        Fake f;
        f.scans = { { NONE, PLAY } };
        f.click_ok = false;
        CHECK(run(f) == "click-failed"); CHECK(f.clicks == PLAY_ONLY);
    } },
    { "klick_auf_anmelden_scheitert_dauerhaft_timeout", [] {
        Fake f;
        f.scans = { { LOGIN, NONE } };
        f.click_ok = false;
        CHECK(run(f) == "timeout-login");
    } },
    { "einmal_nicht_gefunden_ist_noch_nicht_beendet", [] {
        Fake f;
        f.scans = { { LOGIN, NONE }, { NONE, NONE }, { NONE, NONE }, { NONE, PLAY } };
        f.alive_seq = { true, false, true };
        CHECK(run(f) == "ok");
    } },
    { "zweimal_nicht_gefunden_ist_beendet", [] {
        Fake f;
        f.scans = { { LOGIN, NONE }, { NONE, NONE } };
        f.alive_seq = { true, false, false };
        CHECK(run(f) == "closed");
    } },
    { "launcher_vor_dem_anmelden_geschlossen_ist_beendet", [] {
        Fake f;
        f.scans = { { NONE, NONE } };
        f.closed_after = 8;
        CHECK(run(f, 120) == "closed"); CHECK(f.clicks.empty()); CHECK(f.clock < 25);
    } },
    { "launcher_startet_sich_nach_eigenem_update_neu", [] {   // kurz weg ist noch nicht beendet
        Fake f;
        f.scans = { { NONE, NONE }, { NONE, PLAY } };
        f.alive_seq = { true, false, false, false, false, true };
        CHECK(run(f, 120) == "ok"); CHECK(f.clicks == PLAY_ONLY);
    } },
    { "fokus_schon_im_vordergrund_kein_alt_tipp", [] {
        Fake f;
        Settings c;
        CHECK(Flow(f, c).focus_gw2()); CHECK(f.alt == 0); CHECK(f.raised == 0);
    } },
    { "fokus_anderes_fenster_vorn_wird_geholt", [] {
        Fake f;
        Settings c;
        f.front = 5;
        Flow(f, c).focus_gw2();
        CHECK(f.raised == 1); CHECK(f.alt == 2);
    } },
    { "fokus_kein_fenster_nichts_zu_tun", [] {
        Fake f;
        Settings c;
        f.windows.clear();
        f.front = 5;
        CHECK(!Flow(f, c).focus_gw2()); CHECK(f.alt == 0);
    } },
    { "standardwerte", [] {   // die Werte stehen auch in addon.json
        Settings c;
        printf("%d %.2f %d %d %ls|%ls\n", c.enabled, c.threshold, c.login_timeout, c.play_timeout, c.gw2_exe.c_str(), c.images_dir.c_str());
    } },
    { "treffer_an_bekannter_stelle", [] {
        Templates t;
        t.login = t.play = { image(L"anmelden-gw2.png") };
        const Gray& a = t.login[0];
        Gray s = noise(1600, 900);
        paste(s, a, 500, 300);
        Match l, p;
        find_buttons(s, t, l, p);
        CHECK(l.score >= 0.95); CHECK(abs(l.x - (500 + a.w / 2)) <= 2); CHECK(abs(l.y - (300 + a.h / 2)) <= 2);
    } },
    { "kein_treffer_unter_schwelle", [] {
        Templates t;
        t.login = t.play = { image(L"anmelden-gw2.png") };
        Match l, p;
        find_buttons(noise(1600, 900), t, l, p);
        CHECK(l.score < Settings().threshold);
    } },
    { "zwei_buttons_nicht_verwechselt", [] {
        Templates t;
        t.login = t.play = { image(L"anmelden-gw2.png") };
        Gray s = noise(1600, 900);
        paste(s, image(L"spielen-gw2.png"), 100, 100);
        Match l, p;
        find_buttons(s, t, l, p);
        CHECK(l.score < Settings().threshold);
    } },
    { "jede_vorlage_trifft_nur_ihren_knopf", [] {
        Templates all = load_templates(g_images);
        CHECK(all.login.size() == 2); CHECK(all.play.size() == 2);
        int button = 0;
        for (const auto* list : { &all.login, &all.play }) {
            for (const Gray& tpl : *list)
                for (uint8_t grey : { 20, 235 })
                    for (double scale : { 1.0, 1.25, 1.5 }) {
                        Gray s(500, 300, grey);
                        paste(s, tpl, 120, 100);
                        Match m[2];
                        find_buttons(resize(s, scale), all, m[0], m[1]);
                        if (!(m[button].score >= 0.90 && m[1 - button].score < 0.70)) {
                            printf("Knopf %d grau %d Skalierung %.2f: %.3f / %.3f\n", button, grey, scale, m[0].score, m[1].score);
                            failures++;
                        }
                    }
            button++;
        }
    } },
    { "eigener_ordner_mit_nur_einer_sprache", [] {
        std::wstring src = g_images + L"\\anmelden-gw2.png";
        CHECK(CopyFileW(src.c_str(), (g_tmp + L"\\anmelden-gw2.jpg").c_str(), FALSE));
        bool thrown = false;
        try { load_templates(g_tmp); } catch (const std::exception&) { thrown = true; }   // "Spielen" fehlt ganz
        CHECK(thrown);
        CHECK(CopyFileW(src.c_str(), (g_tmp + L"\\play-gw2-en.jpg").c_str(), FALSE));
        Templates t = load_templates(g_tmp);
        CHECK(t.login.size() == 1); CHECK(t.play.size() == 1);
    } },
};

int wmain(int argc, wchar_t** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
    std::wstring mode = argc > 1 ? argv[1] : L"";
    try {
        if (mode == L"liste") {
            for (auto& [name, fn] : tests) puts(name.c_str());
            return 0;
        }
        if (mode == L"test" && argc == 5) {
            std::wstring w = argv[2];
            g_images = argv[3];
            g_tmp = argv[4];
            auto it = tests.find(std::string(w.begin(), w.end()));
            if (it == tests.end()) return 2;
            it->second();
            return failures ? 1 : 0;
        }
        if (mode == L"find" && argc > 3) {
            Templates t = load_templates(argv[2]);
            for (int i = 3; i < argc; i++) {
                Gray s = load_gray(argv[i]);
                Match l, p;
                auto a = std::chrono::steady_clock::now();
                find_buttons(s, t, l, p);
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
                printf("%.6f %d %d %.6f %d %d %.1f\n", l.score, l.x, l.y, p.score, p.x, p.y, ms);
            }
            return 0;
        }
    } catch (const std::exception& e) {
        printf("FEHLER: %s\n", e.what());
        return 1;
    }
    return 2;
}
