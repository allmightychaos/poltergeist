#define NOMINMAX
#include "control.h"

namespace ui {

unsigned native_state(const NMCUSTOMDRAW& d) {
    unsigned s = NORMAL;
    if (d.uItemState & CDIS_HOT) s |= HOVER;
    if (d.uItemState & CDIS_SELECTED) s |= PRESSED;
    if (d.uItemState & CDIS_DISABLED) s |= DISABLED;
    if ((d.uItemState & CDIS_FOCUS) && !(SendMessageW(d.hdr.hwndFrom, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) s |= FOCUS;   // nur bei Tastenbedienung
    return s;
}

void Control::paint(Canvas& cv, const Theme& t) const {
    draw(cv, t);
    RECT f = focus_rect(cv);
    IntersectRect(&f, &f, &r);   // Rundung bei 125/175 % schiebt den Rahmen sonst um 1 px aus dem Bild (Strich fehlt)
    if (is(FOCUS) && !IsRectEmpty(&f)) cv.shape(f, cv.s(sz::RADIUS), t.text, cv.s(sz::FOCUS));
}

Ink Control::ink(const Theme& t, Ink normal) const {
    if (is(DISABLED)) return t.off;
    return t.contrast && (state & (HOVER | PRESSED)) ? t.hover_text : normal;
}

void Control::surface(Canvas& cv, const Theme& t, const RECT& at, int radius, Ink base) const {
    cv.shape(at, radius, base);
    if (!is(DISABLED) && (state & (HOVER | PRESSED))) cv.shape(at, radius, is(PRESSED) ? t.press : t.hover);
}

// ---------------------------------------------------------------- Schalter
RECT Switch::pill(const Canvas& cv) const {
    int right = r.right - cv.s(sz::FOCUS_GAP), top = (r.top + r.bottom - cv.s(sz::SWITCH_H)) / 2;
    return { right - cv.s(sz::SWITCH_W), top, right, top + cv.s(sz::SWITCH_H) };
}
RECT Switch::focus_rect(const Canvas& cv) const {
    RECT f = pill(cv);
    InflateRect(&f, cv.s(sz::FOCUS_GAP), cv.s(sz::FOCUS_GAP));
    return f;
}
void Switch::draw(Canvas& cv, const Theme& t) const {
    RECT p = pill(cv);
    int h = p.bottom - p.top;
    cv.text(TEXT, is(DISABLED) ? t.off : t.text, label.c_str(), { r.left, r.top, p.left - cv.s(sz::GAP), r.bottom });
    bool hot = !is(DISABLED) && (state & (HOVER | PRESSED));
    Ink rim = is(DISABLED) ? t.off : on ? t.accent : t.grey;
    if (on) cv.shape(p, h / 2, rim);
    if (hot && !t.contrast) cv.shape(p, h / 2, is(PRESSED) ? t.press : t.hover);
    if (!on) cv.shape(p, h / 2, rim, cv.s(sz::BORDER));
    int d = cv.s(hot ? sz::KNOB_HOVER : sz::KNOB), gap = (h - d) / 2;
    int x = on ? p.right - gap - d : p.left + gap;
    cv.shape({ x, p.top + gap, x + d, p.top + gap + d }, d / 2, on ? t.on_accent : rim);
}

// ---------------------------------------------------------------- Knopf und Auswahl
void Button::draw(Canvas& cv, const Theme& t) const {
    bool accent = primary && !is(DISABLED);
    int radius = cv.s(sz::RADIUS);
    surface(cv, t, r, radius, accent ? t.accent : t.button);
    cv.shape(r, radius, accent ? t.accent : t.line, cv.s(sz::BORDER));
    cv.text(TEXT, ink(t, primary ? t.on_accent : t.text), text.c_str(), r, DT_CENTER);
}

void Choice::draw(Canvas& cv, const Theme& t) const {
    int radius = cv.s(sz::RADIUS), pad = cv.s(sz::PAD);
    surface(cv, t, r, radius, t.button);
    cv.shape(r, radius, t.line, cv.s(sz::BORDER));
    int arrow = r.right - pad - cv.s(sz::CHEVRON);
    cv.text(TEXT, ink(t, t.text), text.c_str(), { r.left + pad, r.top, arrow, r.bottom });
    cv.text(ICON, ink(t, t.icon), sym::DROPDOWN, { arrow, r.top, r.right - pad, r.bottom }, DT_CENTER);
}

// ---------------------------------------------------------------- Eingabefeld
RECT Field::inner(const Canvas& cv) const {
    int top = (r.top + r.bottom - cv.s(sz::FIELD_TEXT)) / 2;
    return { r.left + cv.s(sz::FIELD_PAD), top, r.right - cv.s(sz::FIELD_PAD), top + cv.s(sz::FIELD_TEXT) };
}
void Field::draw(Canvas& cv, const Theme& t) const {
    int radius = cv.s(sz::RADIUS), line = cv.s(is(FOCUS) ? sz::FIELD_LINE : sz::BORDER);
    cv.shape(r, radius, is(DISABLED) ? t.card : t.field);
    cv.shape(r, radius, t.line, cv.s(sz::BORDER));
    // betonte Unterkante; beim Fokus in der Akzentfarbe
    cv.shape({ r.left + radius / 2, r.bottom - line, r.right - radius / 2, r.bottom }, 0, is(DISABLED) ? t.off : is(FOCUS) ? t.accent : t.grey);
}

// ---------------------------------------------------------------- Menüzeile und Karte
void MenuRow::draw(Canvas& cv, const Theme& t) const {
    RECT area = r;   // r ist die Zeile samt Platz für den Fokusrahmen
    InflateRect(&area, -cv.s(sz::FOCUS_GAP), -cv.s(sz::FOCUS_GAP));
    if (!is(DISABLED) && (state & (HOVER | PRESSED))) cv.shape(area, cv.s(sz::RADIUS), is(PRESSED) ? t.press : t.hover);
    int pad = cv.s(sz::PAD), left = area.left + pad, right_edge = area.right - pad;
    cv.text(ICON, ink(t, t.icon), icon, { left, r.top, left + cv.s(sz::ICON), r.bottom }, DT_CENTER);
    RECT body = { left + cv.s(sz::ICON + sz::GAP), r.top, right_edge, r.bottom };
    cv.text(TEXT, ink(t, muted ? t.grey : t.text), text.c_str(), body);
    cv.text(SMALL, ink(t, t.text), right.c_str(), body, DT_RIGHT);
    if (submenu) cv.text(ICON, ink(t, t.icon), sym::SUBMENU, { right_edge - cv.s(sz::CHEVRON), r.top, right_edge, r.bottom }, DT_CENTER);
}

void Card::draw(Canvas& cv, const Theme& t) const {
    cv.shape(r, cv.s(sz::CARD_RADIUS), t.card);
    cv.shape(r, cv.s(sz::CARD_RADIUS), t.line, cv.s(sz::BORDER));
}

}   // namespace ui
