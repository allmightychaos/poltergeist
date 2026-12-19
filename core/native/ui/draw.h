// Ebene 2: eigener Zeichner in ein 32-Bit-Bild (nur gdi32). Formen selbst geglättet, GDI liefert nur die Buchstaben als
// Graustufen-Schablone. Alle Rechtecke in Pixeln des Bildes; s() rechnet die Maße aus theme.h auf die DPI um.
#pragma once
#include "theme.h"

namespace ui {

struct Canvas {
    int width, height, dpi;
    Canvas(int w, int h, int dpi);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    int s(int v) const { return MulDiv(v, dpi, 96); }
    void fill(Ink c);
    // Abgerundetes Rechteck; Kreis: Quadrat mit radius = halbe Seite. stroke > 0: nur der Rand, nach innen
    void shape(const RECT& r, int radius, Ink c, int stroke = 0);
    void text(Font font, Ink c, const wchar_t* s, const RECT& r, UINT flags = 0);   // eine Zeile, senkrecht mittig; flags: DT_CENTER, DT_RIGHT
    int text_width(Font font, const wchar_t* s) const;
    void copy_to(HDC dc) const;
    const DWORD* pixels() const { return bits; }   // 0x00RRGGBB, erste Zeile oben

private:
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    DWORD* bits = nullptr;
};

void release_fonts();   // Schriften freigeben (Menü geschlossen); beim nächsten Zeichnen entstehen sie neu

}   // namespace ui
