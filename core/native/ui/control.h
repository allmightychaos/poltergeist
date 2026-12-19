// Ebene 3: die Bausteine. Sie zeichnen nur; Bedienung (Maus, Tastatur, Vorlesen) bleibt beim Fenster bzw. beim echten Steuerelement darunter.
#pragma once
#include "draw.h"
#include <commctrl.h>
#include <string>

namespace ui {

enum State : unsigned { NORMAL = 0, HOVER = 1, PRESSED = 2, FOCUS = 4, DISABLED = 8 };
unsigned native_state(const NMCUSTOMDRAW& d);   // Zustand eines Windows-Steuerelements beim Selberzeichnen

struct Control {
    RECT r = {};
    unsigned state = NORMAL;
    virtual ~Control() = default;
    void paint(Canvas& cv, const Theme& t) const;   // der Baustein, bei FOCUS mit Rahmen

protected:
    virtual void draw(Canvas& cv, const Theme& t) const = 0;
    virtual RECT focus_rect(const Canvas&) const { return r; }   // leer: der Baustein zeigt den Fokus selbst
    bool is(State s) const { return (state & s) != 0; }
    Ink ink(const Theme& t, Ink normal) const;                   // Schriftfarbe je nach Zustand
    void surface(Canvas& cv, const Theme& t, const RECT& at, int radius, Ink base) const;   // Fläche samt Maus darüber/gedrückt
};

struct Switch : Control {   // Text links, Schalter rechts
    std::wstring label;
    bool on = false;
protected:
    void draw(Canvas&, const Theme&) const override;
    RECT focus_rect(const Canvas&) const override;
    RECT pill(const Canvas&) const;
};
struct Button : Control {
    std::wstring text;
    bool primary = false;
protected:
    void draw(Canvas&, const Theme&) const override;
};
struct Field : Control {   // Rahmen um ein echtes EDIT, das in inner() liegt und die Farbe Theme::field bekommt
    RECT inner(const Canvas&) const;
protected:
    void draw(Canvas&, const Theme&) const override;
    RECT focus_rect(const Canvas&) const override { return {}; }
};
struct Choice : Control {   // geschlossene Auswahl
    std::wstring text;
protected:
    void draw(Canvas&, const Theme&) const override;
};
struct MenuRow : Control {
    const wchar_t* icon = L"";
    std::wstring text, right;   // right: kleiner Zusatz am rechten Rand
    bool submenu = false;
    bool muted = false;         // reine Anzeige (Add-on im Menü)
protected:
    void draw(Canvas&, const Theme&) const override;
};
struct Card : Control {
protected:
    void draw(Canvas&, const Theme&) const override;
};

}   // namespace ui
