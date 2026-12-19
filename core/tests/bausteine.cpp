// Zeichnet alle Bausteine aus native/ui in allen Zuständen, links hell, rechts dunkel, in eine BMP-Datei. Öffnet kein Fenster.
// Nicht Teil des Releases. Bauen und starten (x64-Eingabeaufforderung von Visual Studio, in einem leeren Ordner):
//   cl /nologo /utf-8 /std:c++17 /EHsc /W4 /DUNICODE /D_UNICODE <core>\tests\bausteine.cpp <core>\native\ui\*.cpp user32.lib gdi32.lib
//   bausteine.exe bild.bmp [dpi]
#define NOMINMAX
#include "../native/ui/control.h"
#include <cstdio>
#include <cstdlib>

using namespace ui;

static const unsigned STATES[] = { NORMAL, HOVER, PRESSED, FOCUS, DISABLED };
static const wchar_t* NAMES[] = { L"normal", L"Maus darüber", L"gedrückt", L"Fokus", L"aus" };
static const int HALF = 560, HEIGHT = 1000;   // bei 96 dpi

static void column(Canvas& cv, int x0, const Theme& t) {
    auto at = [&](int x, int y, int w, int h) { return RECT{ cv.s(x0 + x), cv.s(y), cv.s(x0 + x + w), cv.s(y + h) }; };
    cv.shape(at(0, 0, HALF, HEIGHT), 0, t.window);
    cv.text(TITLE, t.text, L"Bausteine", at(16, 8, 300, 40));
    for (int i = 0; i < 5; i++) cv.text(SMALL, t.grey, NAMES[i], at(16 + i * 106, 52, 100, 16), DT_CENTER);
    auto paint = [&](Control& c, const RECT& r, unsigned state) { c.r = r; c.state = state; c.paint(cv, t); };
    for (int i = 0; i < 5; i++) {
        int x = 16 + i * 106;
        Switch s;
        paint(s, at(x + 25, 76, 50, 24), STATES[i]);
        s.on = true;
        paint(s, at(x + 25, 108, 50, 24), STATES[i]);
        Button b;
        b.text = L"Abbrechen";
        paint(b, at(x, 146, 100, sz::CONTROL + 2 * sz::FOCUS_GAP), STATES[i]);   // Knopf und Auswahl: r samt Platz für den Fokusrahmen
        b.text = L"Speichern";
        b.primary = true;
        paint(b, at(x, 186, 100, sz::CONTROL + 2 * sz::FOCUS_GAP), STATES[i]);
        Field f;
        paint(f, at(x, 236, 100, sz::CONTROL), STATES[i]);
        cv.text(TEXT, STATES[i] == DISABLED ? t.off : t.text, L"120", f.inner(cv));   // Stellvertreter für das EDIT
        Choice c;
        c.text = L"Täglich";
        paint(c, at(x, 278, 100, sz::CONTROL + 2 * sz::FOCUS_GAP), STATES[i]);
    }

    // Menü
    cv.shape(at(16, 332, 300, 370), cv.s(8), t.menu);
    cv.shape(at(16, 332, 300, 370), cv.s(8), t.line, cv.s(sz::BORDER));
    cv.shape(at(32, 348, 8, 8), cv.s(4), t.dot);
    cv.text(BOLD, t.text, L"Poltergeist läuft", at(48, 342, 200, 20));
    struct Row { const wchar_t* icon; const wchar_t* text; const wchar_t* right; bool submenu, muted; unsigned state; };
    const Row rows[] = {
        { sym::UNLOCK, L"Entsperren", L"PIN ändern…", false, true, NORMAL }, { sym::ENERGY, L"Energieplan", L"", false, true, NORMAL },
        { sym::GAME, L"Guild Wars 2", L"", false, true, NORMAL },            { sym::UPDATE, L"normal", L"", false, false, NORMAL },
        { sym::ADD, L"Maus darüber", L"", false, false, HOVER },             { sym::FOLDER, L"gedrückt", L"", false, false, PRESSED },
        { sym::COPY, L"Fokus", L"", false, false, FOCUS },                   { sym::CODE, L"Für YAML", L"", true, false, NORMAL },
        { sym::SETTINGS, L"aus", L"", false, false, DISABLED },              { sym::POWER, L"Poltergeist beenden", L"", false, false, NORMAL },
    };
    int y = 368;
    for (const Row& row : rows) {
        MenuRow m;
        m.icon = row.icon; m.text = row.text; m.right = row.right; m.submenu = row.submenu; m.muted = row.muted;
        paint(m, at(20, y, 292, sz::ROW), row.state);
        y += sz::ROW;
    }

    // Karte mit Zeilen wie in den Einstellungen
    Card card;
    paint(card, at(16, 720, 528, 105), NORMAL);
    cv.text(ICON, t.icon, sym::HOME, at(32, 720, sz::ICON, 52), DT_CENTER);
    cv.text(TEXT, t.text, L"Lokale IP-Adresse", at(68, 728, 300, 20));
    cv.text(SMALL, t.grey, L"Keine URL, z. B. 192.168.1.10", at(68, 748, 300, 16));
    Field ip;
    paint(ip, at(368, 730, 160, sz::CONTROL), NORMAL);
    cv.text(TEXT, t.text, L"192.168.1.10", ip.inner(cv));
    cv.shape(at(17, 772, 526, 1), 0, t.line);
    Switch s;
    s.label = L"Automatisch nach Updates suchen";
    s.on = true;
    paint(s, at(68, 787, 462, 24), NORMAL);
    s.label = L"Schalter mit Text und Fokus";
    paint(s, at(16, 840, 528, 24), FOCUS);
    s.label = L"Schalter mit Text, aus";
    s.on = false;
    paint(s, at(16, 872, 528, 24), DISABLED);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    SetProcessDPIAware();
    int dpi = argc > 2 ? _wtoi(argv[2]) : 96;
    Canvas cv(MulDiv(2 * HALF, dpi, 96), MulDiv(HEIGHT, dpi, 96), dpi);
    column(cv, 0, theme(false));
    column(cv, HALF, theme(true));
    GdiFlush();

    BITMAPINFOHEADER h = { sizeof h, cv.width, -cv.height, 1, 32 };
    DWORD bytes = (DWORD)cv.width * cv.height * 4;
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof h + bytes, 0, 0, sizeof fh + sizeof h };
    FILE* f = nullptr;
    if (_wfopen_s(&f, argv[1], L"wb") || !f) return 1;
    bool ok = fwrite(&fh, sizeof fh, 1, f) && fwrite(&h, sizeof h, 1, f) && fwrite(cv.pixels(), 1, bytes, f) == bytes;
    return fclose(f) || !ok;
}
