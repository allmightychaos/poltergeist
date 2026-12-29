// Ablauflogik: GW2 starten, "Anmelden" und "Spielen" klicken. Alles, was den PC berührt (Eingaben, Uhr, Schlafen,
// Prozess- und Fenstersuche, Bildschirm), liegt hinter System, damit die Tests Attrappen einsetzen können.
#pragma once
#include "bild.h"
#include <cstdint>
#include <string>
#include <vector>

struct Settings {
    bool enabled = true;
    std::wstring gw2_exe = L"C:\\Program Files\\Guild Wars 2\\Gw2-64.exe";
    std::wstring images_dir = L"images";   // Vorlagen je Knopf und Sprache (.png oder .jpg)
    double threshold = 0.80;               // Match-Schwelle (0..1); echter Treffer ~1.00, ohne Launcher <= 0.66
    int login_timeout = 120;               // Sekunden, bis "Anmelden" oder "Spielen" erscheint (Updates!)
    int play_timeout = 180;                // Sekunden, bis "Spielen" nach dem Login erscheint
};

struct Point { int x = 0, y = 0; bool known = true; };
struct Scan { Match login, play; };
using Window = uintptr_t;

struct System {
    virtual ~System() = default;
    virtual void log(const std::string& msg) = 0;
    virtual double now() = 0;                          // Sekunden
    virtual void sleep(double seconds) = 0;
    virtual uint32_t tick() = 0;                       // wie GetTickCount
    virtual bool last_input(uint32_t& out) = 0;        // Tick der letzten Eingabe in dieser Sitzung
    virtual Point cursor() = 0;
    virtual bool set_cursor(int x, int y) = 0;
    virtual uint32_t last_error() = 0;                 // nach einem gescheiterten set_cursor
    virtual void mouse_event(uint32_t flags) = 0;
    virtual void keybd_event(uint8_t vk, uint32_t flags) = 0;
    virtual bool gw2_running() = 0;
    virtual void launch(const std::wstring& exe) = 0;
    virtual std::vector<Window> gw2_windows() = 0;
    virtual Window foreground() = 0;
    virtual bool is_iconic(Window w) = 0;
    virtual void restore(Window w) = 0;
    virtual void raise(Window w, Window foreground_before) = 0;
    virtual void load_templates(const Settings& cfg) = 0;
    virtual Scan scan() = 0;
};

class Flow {
public:
    Flow(System& s, const Settings& c) : sys(s), cfg(c) {}
    // -> "ok" | "already-running" | "timeout-login" | "timeout-play" | "closed" | "user-active" | "login-failed" | "click-failed"
    std::string run();
    bool focus_gw2();

private:
    std::string wait_play(bool stage_login);
    bool click(const Match& m);
    bool user_active(const Point& mouse);
    System& sys;
    const Settings& cfg;
    uint32_t own = 0;   // Tick der letzten eigenen Eingabe bzw. beim Start: alles Spätere kommt vom Nutzer
};
