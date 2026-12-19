#define NOMINMAX
#include "draw.h"
#include <algorithm>
#include <cmath>

namespace ui {

static HBITMAP make_bitmap(int w, int h, DWORD*& bits) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // erste Zeile oben
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    return CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
}

static void blend(DWORD& d, Ink c, float cov) {
    float a = c.a * cov, k = 1 - a;
    if (a <= 0) return;
    auto ch = [&](int shift, int src) { return (DWORD)(src * a + ((d >> shift) & 255) * k + 0.5f) << shift; };
    d = ch(16, c.r) | ch(8, c.g) | ch(0, c.b);
}

Canvas::Canvas(int w, int h, int dpi_) : width(std::max(w, 1)), height(std::max(h, 1)), dpi(dpi_) {
    dc = CreateCompatibleDC(nullptr);
    bmp = make_bitmap(width, height, bits);
    if (!bmp) width = height = 0;   // kein Speicher: alle Zeichenaufrufe tun nichts
    else old = SelectObject(dc, bmp);
}
Canvas::~Canvas() {
    if (old) SelectObject(dc, old);
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
}

void Canvas::fill(Ink c) {
    for (int i = 0; i < width * height; i++) blend(bits[i], c, 1);
}

void Canvas::shape(const RECT& r, int radius, Ink c, int stroke) {
    double rad = radius;
    for (int y = std::max<int>(0, r.top); y < std::min<int>(height, r.bottom); y++)
        for (int x = std::max<int>(0, r.left); x < std::min<int>(width, r.right); x++) {
            // Abstand der Pixelmitte zum Rand, innen negativ
            double px = x + 0.5, py = y + 0.5;
            double qx = std::max(r.left + rad - px, px - (r.right - rad)), qy = std::max(r.top + rad - py, py - (r.bottom - rad));
            double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
            double d = sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - rad;
            double cov = std::min(1.0, std::max(0.0, 0.5 - d));
            if (stroke) cov -= std::min(1.0, std::max(0.0, 0.5 - (d + stroke)));
            blend(bits[y * width + x], c, (float)cov);
        }
}

// Schriften für die zuletzt benutzte DPI; fehlt eine (Windows 10), gilt der Ersatz
static HFONT fonts[FONT_COUNT];
static int built[FONT_COUNT];

void release_fonts() {
    for (int f = 0; f < FONT_COUNT; f++) {
        if (fonts[f]) DeleteObject(fonts[f]);
        fonts[f] = nullptr;
        built[f] = 0;
    }
}

HFONT create_font(Font f, int dpi) {
    const FontDef& d = FONTS[f];
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = nullptr;
    for (const wchar_t* face : { d.face, d.fallback }) {
        font = CreateFontW(-MulDiv(d.size, dpi, 96) * d.oversample, 0, 0, 0, d.weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
        if (face == d.fallback) break;
        wchar_t got[LF_FACESIZE] = L"";
        HGDIOBJ prev = SelectObject(dc, font);
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, prev);
        if (!_wcsicmp(got, face)) break;
        DeleteObject(font);
    }
    DeleteDC(dc);
    return font;
}

static HFONT font_for(Font f, int dpi) {
    if (built[f] == dpi) return fonts[f];
    if (fonts[f]) DeleteObject(fonts[f]);
    fonts[f] = create_font(f, dpi);
    built[f] = dpi;
    return fonts[f];
}

// Weiß auf Schwarz in eine Hilfsbitmap, Helligkeit = Deckung
void Canvas::text(Font font, Ink c, const wchar_t* str, const RECT& r, UINT flags) {
    int w = r.right - r.left, h = r.bottom - r.top, f = FONTS[font].oversample;
    if (w <= 0 || h <= 0 || !*str) return;
    int mw = w * f, mh = h * f;
    DWORD* m = nullptr;
    HBITMAP mask = make_bitmap(mw, mh, m);
    if (!mask) return;
    HDC md = CreateCompatibleDC(nullptr);
    HGDIOBJ old_bmp = SelectObject(md, mask), old_font = SelectObject(md, font_for(font, dpi));
    SetBkMode(md, TRANSPARENT);
    SetTextColor(md, RGB(255, 255, 255));
    RECT all = { 0, 0, mw, mh };
    if (flags & DT_WORDBREAK) {   // mehrzeilig: selbst senkrecht mittig
        RECT calc = { 0, 0, mw, 0 };
        DrawTextW(md, str, -1, &calc, flags | DT_CALCRECT | DT_NOPREFIX);
        all.top = std::max<int>(0, (mh - calc.bottom) / 2);
        DrawTextW(md, str, -1, &all, flags | DT_NOPREFIX);
    } else DrawTextW(md, str, -1, &all, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    GdiFlush();
    // leichte Kontrastanhebung, damit dünne Striche nicht blass wirken (dunkle Schrift mehr als helle)
    bool light = c.r + c.g + c.b > 3 * 127;
    float gamma = light ? 0.95f : f > 1 ? 0.75f : 0.85f;
    for (int y = std::max<int>(0, -r.top); y < h && r.top + y < height; y++)
        for (int x = std::max<int>(0, -r.left); x < w && r.left + x < width; x++) {
            int sum = 0;
            for (int j = 0; j < f; j++)
                for (int i = 0; i < f; i++) sum += (m[(y * f + j) * mw + x * f + i] >> 8) & 255;
            if (sum) blend(bits[(r.top + y) * width + r.left + x], c, powf(sum / (255.0f * f * f), gamma));
        }
    SelectObject(md, old_font);
    SelectObject(md, old_bmp);
    DeleteObject(mask);
    DeleteDC(md);
}

int Canvas::text_width(Font font, const wchar_t* str) const {
    HGDIOBJ prev = SelectObject(dc, font_for(font, dpi));
    SIZE size = {};
    GetTextExtentPoint32W(dc, str, (int)wcslen(str), &size);
    SelectObject(dc, prev);
    return size.cx / FONTS[font].oversample;
}

int Canvas::text_height(Font font, const wchar_t* str, int max_w) const {
    HGDIOBJ prev = SelectObject(dc, font_for(font, dpi));
    RECT r = { 0, 0, max_w * FONTS[font].oversample, 0 };
    DrawTextW(dc, str, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, prev);
    return r.bottom / FONTS[font].oversample;
}

void Canvas::copy_to(HDC target) const {
    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
}

}   // namespace ui
