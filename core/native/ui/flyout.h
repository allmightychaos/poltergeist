// Ebene 4: das Menü am Tray-Symbol, ein eigenes Fenster aus den Bausteinen. Jede Zeile ist eine echte Windows-Schaltfläche (Tastatur,
// Vorlesen), gezeichnet wird sie selbst. Solange das Menü offen ist, läuft eine eigene Nachrichtenschleife; danach bleibt nichts übrig.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace ui {

struct Item {
    int id = 0;                  // Rückgabe von flyout(); 0 bei reiner Anzeige
    const wchar_t* icon = L"";
    std::wstring text, right;    // right: Aktion einer Add-on-Zeile ("PIN ändern…")
    bool enabled = true;
    bool muted = false;          // Add-on: Name grau, ohne Aktion nur Anzeige
    bool separator = false;
    std::vector<Item> sub;       // Untermenü
};
struct Menu {
    std::wstring status, version;
    bool running = false;
    std::vector<Item> items;
};

// Zeigt das Menü am Mauszeiger (at, work: nur für Tests) und wartet. Ergebnis: id des gewählten Eintrags, 0 = geschlossen.
// away: geschlossen, weil woandershin geklickt oder gewechselt wurde (nicht durch Esc oder Auswahl).
int flyout(HWND owner, const Menu& menu, bool dark, bool& away, const POINT* at = nullptr, const RECT* work = nullptr);
bool flyout_open(bool close);   // ist es schon offen? Dann wird es geschlossen (close) bzw. nach vorn geholt

}   // namespace ui
