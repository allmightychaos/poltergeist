#include "ablauf.h"
#include <cstdio>
#include <cstdlib>

static const double POLL = 1.0, SETTLE = 1.5;
static const int LOGIN_WAIT = 20;   // Sekunden Wartezeit nach einem Klick auf "Anmelden", bevor erneut geklickt/aufgegeben wird
static const int GONE_START = 10;   // so oft in Folge (rund 10 s) muss der Launcher vor dem Anmelden fehlen: nach einem eigenen Update startet er sich neu

static std::string fmt2(double v) {
    char b[32];
    snprintf(b, sizeof b, "%.2f", v);
    return b;
}

// Maus (fast) an derselben Stelle? Unbekannte Position gilt als bewegt.
static bool same(const Point& a, const Point& b) {
    return a.known && b.known && abs(a.x - b.x) <= 3 && abs(a.y - b.y) <= 3;
}

// Nutzer am PC? Maus woanders als von uns zurückgelassen, oder eine Eingabe, die nicht von uns stammt.
bool Flow::user_active(const Point& mouse) {
    if (!same(sys.cursor(), mouse)) return true;
    uint32_t li;
    if (!sys.last_input(li)) return false;
    uint32_t d = li - own;
    return d > 100 && d < 0x80000000u;
}

// Launcher-Fenster wiederherstellen und nach vorne holen (auch über andere Apps). Steht es schon vorn, passiert nichts
// (kein Alt-Tipp). -> true, wenn es ein Fenster gibt.
bool Flow::focus_gw2() {
    std::vector<Window> wins = sys.gw2_windows();
    for (Window w : wins) {
        Window fg = sys.foreground();
        if (fg && (uint32_t)fg == (uint32_t)w) continue;
        if (sys.is_iconic(w)) sys.restore(w);
        sys.keybd_event(0x12, 0);   // Alt kurz tippen: umgeht die Foreground-Sperre
        sys.keybd_event(0x12, 2);
        sys.raise(w, fg);
        own = sys.tick();
    }
    return !wins.empty();
}

bool Flow::click(const Match& m) {
    if (!sys.set_cursor(m.x, m.y)) {
        sys.log("SetCursorPos abgewiesen (Fehler " + std::to_string(sys.last_error()) + "): ein Fenster mit Adminrechten im Vordergrund "
                "blockiert Eingaben normaler Programme (5 = Zugriff verweigert)");
        return false;
    }
    sys.sleep(0.15);
    sys.mouse_event(0x0002);   // links drücken
    sys.sleep(0.05);
    sys.mouse_event(0x0004);   // links loslassen
    own = sys.tick();
    return true;
}

std::string Flow::run() {
    double thr = cfg.threshold;
    sys.load_templates(cfg);

    if (sys.gw2_running()) {
        sys.log("Gw2-64.exe läuft bereits -> nichts zu tun");
        return "already-running";
    }

    uint32_t li;   // alles bis jetzt (auch die PIN-Eingabe beim Entsperren) zählt nicht als Nutzer
    own = sys.last_input(li) ? li : sys.tick();
    sys.launch(cfg.gw2_exe);
    sys.sleep(3);

    // Phase 1: auf "Anmelden" ODER "Spielen" warten (bei Auto-Login kann Anmelden entfallen).
    // Das Fenster kommt beim Erscheinen und vor dem Klick nach vorn. Dazwischen nur, solange niemand am PC ist: nach einem Kaltstart
    // legen sich andere Programme darüber (steht es schon vorn, tut focus_gw2 nichts).
    double deadline = sys.now() + cfg.login_timeout;
    int stage = 0;   // 1 = Anmelden geklickt, 2 = Spielen schon da
    int gone = 0;
    bool shown = false;
    Point mouse = sys.cursor();
    while (sys.now() < deadline) {
        if (!sys.gw2_running()) {
            if (++gone >= GONE_START) {
                sys.log("Launcher wurde geschlossen -> Abbruch");
                return "closed";
            }
            sys.sleep(POLL);
            continue;
        }
        gone = 0;
        if (!shown || !user_active(mouse)) shown = focus_gw2() || shown;
        sys.sleep(0.3);
        Scan r = sys.scan();
        if (r.login.score >= thr) {
            focus_gw2();
            sys.log("Anmelden gefunden (score " + fmt2(r.login.score) + ") -> klicke");
            if (click(r.login)) {
                stage = 1;
                break;
            }
            sys.log("Klick auf Anmelden nicht möglich -> neuer Versuch");
        } else if (r.play.score >= thr) {
            sys.log("Spielen schon sichtbar (score " + fmt2(r.play.score) + ") -> kein Login nötig");
            stage = 2;
            break;
        }
        sys.sleep(POLL);
    }
    if (!stage) {
        sys.log("TIMEOUT: weder Anmelden noch Spielen gefunden");
        return "timeout-login";
    }

    sys.sleep(SETTLE);

    // Phase 2: auf "Spielen" warten und klicken
    return wait_play(stage == 1);
}

// Phase 2. "Anmelden" wird höchstens zweimal geklickt, danach je 20 s Wartezeit. Das Fenster steht nach dem
// Klick schon vorn: kein focus_gw2, solange "Anmelden" sichtbar ist oder der Nutzer am PC ist (Maus oder Tastatur).
std::string Flow::wait_play(bool stage_login) {
    double thr = cfg.threshold;
    int clicks = stage_login ? 1 : 0;
    Point mouse = sys.cursor();   // hier haben wir die Maus nach dem Klick zurückgelassen
    double attempt_end = sys.now() + LOGIN_WAIT;
    double deadline = sys.now() + cfg.play_timeout;
    bool login_visible = clicks > 0;
    int gone = 0;
    while (sys.now() < deadline) {
        if (!sys.gw2_running()) {
            if (++gone >= 2) {   // einmal "nicht da" kann ein Fehlgriff der Prozessliste sein
                sys.log("Gw2-64.exe wurde beendet -> Abbruch");
                return "closed";
            }
            sys.sleep(POLL);
            continue;
        }
        gone = 0;
        bool active = user_active(mouse);
        if (!active && !login_visible) focus_gw2();
        sys.sleep(0.3);
        Scan r = sys.scan();
        if (r.play.score >= thr) {
            sys.log("Spielen gefunden (score " + fmt2(r.play.score) + ") -> klicke");
            if (click(r.play)) return "ok";
            sys.log("Klick auf Spielen nicht möglich -> Abbruch");
            return "click-failed";
        }
        login_visible = stage_login && r.login.score >= thr;
        if (login_visible && sys.now() >= attempt_end) {
            if (clicks >= 2) {
                sys.log("Anmeldung fehlgeschlagen: Im Launcher ist kein Passwort gespeichert oder es wurde abgelehnt. "
                        "Melde dich einmal im Launcher selbst an (Passwort speichern lassen).");
                return "login-failed";
            }
            if (active) {
                sys.log("Nutzer ist am PC (Maus oder Tastatur) -> kein weiterer Klick auf Anmelden");
                return "user-active";
            }
            sys.log("Anmelden noch sichtbar -> klicke noch einmal");
            if (!click(r.login)) return "click-failed";
            clicks++;
            mouse = sys.cursor();
            attempt_end = sys.now() + LOGIN_WAIT;
        }
        sys.sleep(POLL);
    }
    sys.log("TIMEOUT: Spielen nicht gefunden");
    return "timeout-play";
}
