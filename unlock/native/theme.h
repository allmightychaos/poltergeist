// Ebene 1: alle Farben, Maße, Schriften und Symbole der Oberfläche. Außerhalb dieser Datei steht kein Farbwert und kein Pixelmaß.
// Maße gelten bei 96 dpi (Canvas::s rechnet um). Bewusst nur <windows.h>: unlock hat eine Kopie (ein Test vergleicht beide).
#pragma once
#include <windows.h>

namespace ui {

struct Ink { BYTE r, g, b; float a; };
inline Ink sys(int index) {   // Systemfarbe (COLOR_...)
    COLORREF c = GetSysColor(index);
    return { GetRValue(c), GetGValue(c), GetBValue(c), 1 };
}

struct Theme {
    Ink window, menu, card, field, button;   // Flächen
    Ink line;                                // Rahmen und Trennlinien
    Ink text, grey, icon, off;               // off: abgeschaltet
    Ink hover, press, hover_text;            // Überlagerung bei Maus darüber und gedrückt, Schrift darauf
    Ink accent, on_accent, dot, error;       // dot: Statuspunkt "läuft"; error: Fehlermeldung im PIN-Fenster
    bool contrast;                           // hoher Kontrast: nur Systemfarben
};

inline Theme theme(bool dark) {
    HIGHCONTRASTW hc = { sizeof hc };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        Ink bg = sys(COLOR_WINDOW), fg = sys(COLOR_WINDOWTEXT), sel = sys(COLOR_HIGHLIGHT), sel_text = sys(COLOR_HIGHLIGHTTEXT);
        return { bg, bg, bg, bg, bg, fg, fg, fg, fg, sys(COLOR_GRAYTEXT), sel, sel, sel_text, sel, sel_text, fg, fg, true };
    }
    if (dark)
        return { {32,32,32,1}, {44,44,44,1}, {43,43,43,1}, {50,50,50,1}, {55,55,55,1}, {58,58,58,1},
                 {255,255,255,1}, {154,154,154,1}, {160,160,160,1}, {255,255,255,.36f},
                 {255,255,255,.08f}, {255,255,255,.12f}, {255,255,255,1},
                 {177,151,252,1}, {27,27,27,1}, {108,203,95,1}, {255,153,164,1}, false };   // Akzent im Dunkeln aufgehellt (wie im Entwurf)
    return { {243,243,243,1}, {249,249,249,1}, {251,251,251,1}, {255,255,255,1}, {253,253,253,1}, {229,229,229,1},
             {27,27,27,1}, {107,107,107,1}, {92,92,92,1}, {0,0,0,.36f},
             {0,0,0,.05f}, {0,0,0,.09f}, {27,27,27,1},
             {0x6b,0x46,0xc1,1}, {255,255,255,1}, {15,123,15,1}, {196,43,28,1}, false };   // Lila wie das Icon
}

// Maße
namespace sz {
constexpr int BORDER = 1, RADIUS = 4, CARD_RADIUS = 6;
constexpr int FOCUS = 1, FOCUS_GAP = 2;                      // Fokusrahmen: Strich, Abstand um den Schalter
constexpr int PAD = 12, GAP = 12;                            // Innenrand links/rechts, Abstand Text zu Bedienteil
constexpr int ROW = 44, CONTROL = 32;                        // Höhe: Menüzeile; Knopf, Feld, Auswahl
constexpr int ROW_EDGE = 2;                                  // Menüzeile: Luft über und unter der Hervorhebung
constexpr int MENU_W = 300, SUB_W = 180, MENU_PAD = 4;        // Mindestbreite Menü und Untermenü, Innenrand
constexpr int HEAD = 36, DOT = 8, DOT_GAP = 8;               // Menükopf mit Statuspunkt
constexpr int SEPARATOR = 9, SEPARATOR_INSET = 8;            // Trennlinie: Zeilenhöhe samt Luft, Einzug
constexpr int SWITCH_W = 40, SWITCH_H = 20, KNOB = 12, KNOB_HOVER = 14;
constexpr int FIELD_PAD = 10, FIELD_TEXT = 20, FIELD_LINE = 2;
constexpr int ICON = 16, CHEVRON = 16;
// Einstellungsfenster: Seite, Karten, Zeilen
constexpr int WIN_W = 520, MARGIN = 24;                      // Breite des Inhalts, Rand links/rechts
constexpr int TITLE_TOP = 8, TITLE_H = 40;                   // Überschrift
constexpr int HEAD_TOP = 20, HEAD_H = 20, HEAD_GAP = 8;      // Abschnittsüberschrift
constexpr int CARD_GAP = 4, PAGE_BOTTOM = 20;                // zwischen Karten; unter dem Inhalt
constexpr int ROW_MIN = 52, ROW_PAD_Y = 10, ROW_PAD_X = 16;  // Zeile einer Karte
constexpr int ROW_ICON = 20, INDENT = 52;                    // Symbolspalte; Einzug von Text und Unteroptionen
constexpr int LINE_H = 20, SMALL_H = 16, LABEL_GAP = 6;      // eine Zeile Text; kleine Schrift; Text über Eingabefeld
constexpr int STATE_W = 28;                                  // "An"/"Aus" neben dem Schalter
constexpr int NUMBER_W = 72, IP_W = 160, CHOICE_W = 140, BROWSE_W = 112;
constexpr int BUTTON_MIN = 100, BUTTON_PAD = 14, BUTTON_GAP = 8, BAR_PAD = 16;   // Knopfleiste unten
constexpr int SCROLL_LINE = 24, SCROLL_WHEEL = 48, REVEAL_TOP = 28, REVEAL_BOTTOM = 8;
// Installationsfenster und PIN-Fenster: Breite des Inhalts, Breite der PIN-Felder
constexpr int SETUP_W = 468, PIN_W = 408, PIN_FIELD_W = 160;
}

// Schriften. fallback: wenn face fehlt (Windows 10). oversample: Symbole werden 4-fach gezeichnet und verkleinert.
// Fett immer "Segoe UI Semibold": die Variable-Schriften fettet GDI bei FW_SEMIBOLD künstlich (verschwommen).
enum Font { TEXT, BOLD, SMALL, TITLE, ICON, FONT_COUNT };
struct FontDef { int size, weight; const wchar_t* face; const wchar_t* fallback; int oversample; };
constexpr FontDef FONTS[FONT_COUNT] = {
    { 14, FW_NORMAL, L"Segoe UI Variable Text", L"Segoe UI", 1 },
    { 14, FW_SEMIBOLD, L"Segoe UI Semibold", L"Segoe UI", 1 },
    { 12, FW_NORMAL, L"Segoe UI Variable Small", L"Segoe UI", 1 },
    { 28, FW_SEMIBOLD, L"Segoe UI Semibold", L"Segoe UI", 1 },
    { 13, FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets", 4 },
};

// Symbole (Segoe Fluent Icons, dieselben Codes in MDL2)
namespace sym {
constexpr const wchar_t *UNLOCK = L"\uE785", *POWER = L"\uE7E8", *ENERGY = L"\uE945", *GAME = L"\uE7FC", *HOME = L"\uE80F",
                        *UPDATE = L"\uE895", *ADD = L"\uE710", *FOLDER = L"\uE838", *COPY = L"\uE8C8", *CODE = L"\uE943",
                        *SETTINGS = L"\uE713", *DOWNLOAD = L"\uE896", *ADDON = L"\uEA86", *SUBMENU = L"\uE76C", *DROPDOWN = L"\uE70D";
}

}   // namespace ui
