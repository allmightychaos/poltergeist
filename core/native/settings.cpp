// Einstellungsfenster (vom Tray gestartet): HA-Adresse, Suche nach Updates, je Add-on ein/aus und die Felder aus "settings" im Manifest.
// Ohne Adminrechte zeigt es public\settings.json; erst "Speichern" startet "--apply" mit Adminrechten (changes.cpp).
// Gespeichert wird in config.json, und zwar nur, was hier geändert wurde: Der Host und das Einrichten schreiben auch in die Datei.
// Aussehen: Windows-11-Stil aus ui/ (Karten, Schalter, hell/dunkel). Bedienung bleibt bei echten Steuerelementen (EDIT, BUTTON, COMBOBOX),
// die nur selbst gezeichnet werden; dieses Fenster legt sie an und ordnet sie an, Farben und Maße stehen in ui/theme.h.
#include "app.h"
#include "ui.h"
#include "ui/control.h"
#include <algorithm>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

enum { ID_IP = 100, ID_OPEN = 101, ID_UPD_ON = 102, ID_UPD_EVERY = 103, ID_UPD_LAST = 104, ID_ADDON = 1000 };   // Add-on i: 1000 + 100 * i = Schalter, +1+j = Feld j, +51+j = "Durchsuchen…"
enum Role { R_PAGE, R_CARD, R_GREY };   // Beschriftungen: auf dem Fensterhintergrund, auf einer Karte, grau auf einer Karte
static const wchar_t PAGE_CLASS[] = APP_NAME L".SettingsPage";
static const wchar_t TAG[] = L"Poltergeist.Data";

struct Field {
    std::string addon, key;   // addon leer = HA-Adresse
    std::wstring label, first;   // first: Wert beim Öffnen ("1"/"0" bei Schaltern)
    Json::Type kind;
    HWND ctl;
    bool decimal, has_min, has_max;
    double lo, hi;
    bool file = false;   // Dateipfad: umgebende Anführungszeichen ("Als Pfad kopieren") fallen weg
};
static std::vector<Field> g_fields;
static HWND g_main, g_page;
static std::wstring g_cfg_path;
static bool g_public;      // ohne Adminrechte: Werte aus public\settings.json, Ändern startet einen erhöhten Prozess
static bool g_busy;        // der erhöhte Prozess läuft: Fenster nicht schließen
static std::string g_info; // Add-on im Fenster "ist eingerichtet", sonst leer (Einstellungen)
static int g_exit;         // Exit-Code des Fensters "ist eingerichtet": 1 = abgebrochen, sonst wie --setup
static HWND g_upd_on, g_upd_every;   // Updates: Schalter und Häufigkeit, zusammen der Config-Wert "update_check"
static std::string g_upd_first;      // Wert beim Öffnen

// Gezeichnet wird auf der Seite (Koordinaten im Inhalt, ohne Scrollen): Karten mit Trennlinien, Symbole, Rahmen der Eingabefelder
struct Block { RECT r; std::vector<int> lines; };
struct Frame { RECT r; HWND edit; };
struct Glyph { RECT r; const wchar_t* glyph; };
static std::vector<Block> g_cards;
static std::vector<Frame> g_frames;
static std::vector<Glyph> g_glyphs;
static ui::Theme g_t;
static HBRUSH g_b_window, g_b_card, g_b_field;
static HFONT g_f[ui::FONT_COUNT];
static int g_view;   // Höhe der Seite; darunter die Knopfleiste
static bool g_combo_hot;

static int S(int v) { return px(v); }

static std::wstring text_of(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, 0);
    s.resize(GetWindowTextW(h, s.data(), n + 1));
    return s;
}
static std::wstring value(const Field& f) {
    if (f.kind == Json::Bool) return SendMessageW(f.ctl, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0";
    std::wstring s = text_of(f.ctl);
    if (f.file) {
        while (!s.empty() && iswspace(s.back())) s.pop_back();
        while (!s.empty() && iswspace(s.front())) s.erase(0, 1);
        if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') s = s.substr(1, s.size() - 2);
    }
    return s;
}

static void open_config() {   // direkt starten: ShellExecute fragt die Dateizuordnung des Benutzers ab, hier läuft aber ein Administrator
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\notepad.exe\" \"" + g_cfg_path + L"\"";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
static void broken(HWND w) {   // die Datei wird nie überschrieben
    if (MessageBoxW(w, T(L"Die Einstellungsdatei ist beschädigt oder nicht lesbar. Es wurde nichts verändert.\n\nSoll die Datei zum Reparieren geöffnet werden?",
                         L"The settings file is damaged or can\u2019t be read. Nothing was changed.\n\nOpen the file to repair it?"),
                    APP_NAME, MB_YESNO | MB_ICONERROR) == IDYES) open_config();
}

static std::wstring num_text(double v) {
    wchar_t b[32];
    swprintf_s(b, L"%g", v);
    return b;
}
static std::wstring num_hint(const Field& f) {
    std::wstring s = f.decimal ? T(L"eine Zahl", L"a number") : T(L"eine ganze Zahl", L"a whole number");
    if (f.has_min && f.has_max) s += T(L" von ", L" from ") + num_text(f.lo) + T(L" bis ", L" to ") + num_text(f.hi);
    else if (f.has_min) s += T(L" ab ", L" of at least ") + num_text(f.lo);
    else if (f.has_max) s += T(L" bis ", L" of at most ") + num_text(f.hi);
    return s;
}

// ---------------------------------------------------------------- Updates
static std::string upd_mode() {
    if (SendMessageW(g_upd_on, BM_GETCHECK, 0, 0) != BST_CHECKED) return "off";
    return SendMessageW(g_upd_every, CB_GETCURSEL, 0, 0) == 1 ? "weekly" : "daily";
}
// aus der Ergebnisdatei der Prüfung, Datum und Uhrzeit im Format des Benutzers
static std::wstring last_checked() {
    std::wstring never = T(L"Noch nie gesucht", L"Never checked");
    std::string text;
    Json j;
    if ((!read_file(data_dir() + L"\\update-check.json", text)   // ohne Adminrechte: dieselben Werte aus public\update.json
         && !read_file(data_dir() + L"\\public\\update.json", text)) || !Json::parse(text, j)) return never;
    long long at = j.num("checked", 0);
    if (at <= 0) return never;
    ULARGE_INTEGER u;
    u.QuadPart = (at + 11644473600ll) * 10000000ull;
    FILETIME ft = { u.LowPart, u.HighPart };
    SYSTEMTIME utc, local;
    wchar_t d[80], t[80];
    if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)
        || !GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, d, 80, nullptr)
        || !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, t, 80)) return never;
    return std::wstring(T(L"Zuletzt gesucht: ", L"Last checked: ")) + d + L" " + t + (j.str("error").empty() ? L"" : T(L", fehlgeschlagen", L", failed"));
}
// ---------------------------------------------------------------- Aussehen
static HBRUSH brush(ui::Ink c) { return CreateSolidBrush(RGB(c.r, c.g, c.b)); }
static COLORREF rgb(ui::Ink c) { return RGB(c.r, c.g, c.b); }

// Farben nach Windows (hell/dunkel/hoher Kontrast), beim Öffnen und wenn Windows sie ändert
static void apply_theme() {
    bool dark = dark_mode();
    g_t = ui::theme(dark);
    HBRUSH old[] = { g_b_window, g_b_card, g_b_field };
    g_b_window = brush(g_t.window);
    g_b_card = brush(g_t.card);
    g_b_field = brush(g_t.field);
    for (HBRUSH b : old) if (b) DeleteObject(b);
    if (!g_main) return;
    BOOL title = dark && !g_t.contrast;   // dunkle Titelleiste
    DwmSetWindowAttribute(g_main, DWMWA_USE_IMMERSIVE_DARK_MODE, &title, sizeof title);
    RedrawWindow(g_main, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static int text_h(ui::Font f, const std::wstring& s, int width) {
    ui::Canvas cv(1, 1, g_dpi);
    return cv.text_height(f, s.c_str(), width);
}

// Knöpfe, die eine Windows-Abfrage auslösen, tragen das Schild
static bool shielded(int id) { return (g_public && (id == IDOK || id == ID_OPEN)) || (!g_info.empty() && id == IDOK); }

// Schalter und Knöpfe sind echte Schaltflächen und werden hier gezeichnet (Windows meldet "zeichne dich", Zustand kommt von Windows)
static LRESULT draw_button(const NMCUSTOMDRAW& d) {
    if (d.dwDrawStage != CDDS_PREERASE && d.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = d.hdr.hwndFrom;
    RECT rc;
    GetClientRect(h, &rc);
    unsigned state = ui::native_state(d);
    if (!IsWindowEnabled(h)) state |= ui::DISABLED;
    ui::Canvas cv(rc.right, rc.bottom, g_dpi);
    cv.fill(g_t.card);
    if ((GetWindowLongW(h, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX) {
        ui::Switch s;
        s.r = rc;
        s.state = state;
        s.label = text_of(h);
        s.on = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
        s.state_text = s.on ? T(L"An", L"On") : T(L"Aus", L"Off");
        s.paint(cv, g_t);
    } else {
        ui::Button b;
        b.r = rc;
        b.state = state;
        b.text = text_of(h);
        b.primary = GetDlgCtrlID(h) == IDOK;
        int size = S(ui::sz::ICON);
        if (shielded(GetDlgCtrlID(h))) b.lead = size + S(ui::sz::BUTTON_GAP);
        b.paint(cv, g_t);
        cv.copy_to(d.hdc);
        if (b.lead) {   // Schild und Text stehen zusammen in der Mitte
            int x = (rc.right - b.lead - cv.text_width(ui::TEXT, b.text.c_str())) / 2;
            HICON shield = (HICON)LoadImageW(nullptr, IDI_SHIELD, IMAGE_ICON, size, size, LR_SHARED);
            DrawIconEx(d.hdc, x, (rc.bottom - size) / 2, shield, size, size, 0, nullptr, DI_NORMAL);
        }
        return CDRF_SKIPDEFAULT;
    }
    cv.copy_to(d.hdc);
    return CDRF_SKIPDEFAULT;
}

// Auswahl "Täglich/Wöchentlich": echtes COMBOBOX, die geschlossene Anzeige zeichnen wir
static void paint_combo(HWND h, HDC dc) {
    RECT rc;
    GetClientRect(h, &rc);
    ui::Canvas cv(rc.right, rc.bottom, g_dpi);
    cv.fill(g_t.card);
    ui::Choice c;
    c.r = rc;
    c.text = text_of(h);
    if (!IsWindowEnabled(h)) c.state |= ui::DISABLED;
    else if (SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) c.state |= ui::PRESSED;
    else if (g_combo_hot) c.state |= ui::HOVER;
    if (GetFocus() == h && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) c.state |= ui::FOCUS;
    c.paint(cv, g_t);
    cv.copy_to(dc);
}
static LRESULT CALLBACK combo_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint_combo(h, BeginPaint(h, &ps));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_combo(h, (HDC)wp); return 0;
    case WM_MOUSEMOVE:
        if (!g_combo_hot) {
            g_combo_hot = true;
            TRACKMOUSEEVENT te = { sizeof te, TME_LEAVE, h, 0 };
            TrackMouseEvent(&te);
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        g_combo_hot = false;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case WM_UPDATEUISTATE: case CB_SETCURSEL: {
        LRESULT r = DefSubclassProc(h, m, wp, lp);
        InvalidateRect(h, nullptr, FALSE);
        return r;
    }
    case WM_NCDESTROY: RemoveWindowSubclass(h, combo_proc, 0); break;
    }
    return DefSubclassProc(h, m, wp, lp);
}
// Die Ausklappliste rahmt Windows in der Systemfarbe (blau): Rahmen in der Linienfarbe darübermalen
static LRESULT CALLBACK list_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, list_proc, 0);
    LRESULT res = DefSubclassProc(h, m, wp, lp);
    if (m == WM_NCPAINT || m == WM_PRINT) {   // WM_PRINT: beim Aufklappen mit Animation
        HDC dc = m == WM_PRINT ? (HDC)wp : GetWindowDC(h);
        RECT r;
        GetWindowRect(h, &r);
        OffsetRect(&r, -r.left, -r.top);
        HBRUSH b = CreateSolidBrush(rgb(g_t.line));
        FrameRect(dc, &r, b);
        DeleteObject(b);
        if (m != WM_PRINT) ReleaseDC(h, dc);
    }
    return res;
}
static void draw_choice_item(const DRAWITEMSTRUCT& d) {
    int w = d.rcItem.right - d.rcItem.left, h = d.rcItem.bottom - d.rcItem.top;
    ui::Canvas cv(w, h, g_dpi);
    cv.fill(g_t.menu);
    bool sel = (d.itemState & ODS_SELECTED) != 0;
    RECT in = { 0, 0, w, h };
    InflateRect(&in, -S(ui::sz::FOCUS_GAP), -S(ui::sz::FOCUS_GAP));
    if (sel) cv.shape(in, S(ui::sz::RADIUS), g_t.hover);
    wchar_t buf[64] = L"";
    SendMessageW(d.hwndItem, CB_GETLBTEXT, d.itemID, (LPARAM)buf);
    RECT tr = { in.left + S(ui::sz::PAD), 0, in.right, h };
    cv.text(ui::TEXT, sel && g_t.contrast ? g_t.hover_text : g_t.text, buf, tr);
    SetViewportOrgEx(d.hDC, d.rcItem.left, d.rcItem.top, nullptr);
    cv.copy_to(d.hDC);
    SetViewportOrgEx(d.hDC, 0, 0, nullptr);
}

static void paint_page(HDC dc) {
    RECT rc;
    GetClientRect(g_page, &rc);
    ui::Canvas cv(rc.right, rc.bottom, g_dpi);
    cv.fill(g_t.window);
    SCROLLINFO si = { sizeof si, SIF_POS };
    GetScrollInfo(g_page, SB_VERT, &si);
    auto at = [&](RECT r) { OffsetRect(&r, 0, -si.nPos); return r; };
    int line = S(ui::sz::BORDER);
    for (const Block& b : g_cards) {
        ui::Card c;
        c.r = at(b.r);
        c.paint(cv, g_t);
        for (int y : b.lines) cv.shape(at({ b.r.left + line, y, b.r.right - line, y + line }), 0, g_t.line);
    }
    for (const Glyph& g : g_glyphs) cv.text(ui::ICON, g_t.icon, g.glyph, at(g.r), DT_CENTER);
    for (const Frame& f : g_frames) {
        ui::Field fr;
        fr.r = at(f.r);
        if (GetFocus() == f.edit) fr.state = ui::FOCUS;
        fr.paint(cv, g_t);
    }
    cv.copy_to(dc);
}
static void paint_bar(HDC dc) {
    RECT rc;
    GetClientRect(g_main, &rc);
    ui::Canvas cv(rc.right, std::max<int>(1, rc.bottom - g_view), g_dpi);
    cv.fill(g_t.card);
    cv.shape({ 0, 0, rc.right, S(ui::sz::BORDER) }, 0, g_t.line);
    SetViewportOrgEx(dc, 0, g_view, nullptr);
    cv.copy_to(dc);
    SetViewportOrgEx(dc, 0, 0, nullptr);
}

// ---------------------------------------------------------------- Inhalt
static HWND make(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, ui::Font font) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_f[font], TRUE);
    return c;
}
static HWND label(const std::wstring& text, ui::Font font, Role role, int x, int y, int w, int h, int id = 0) {
    HWND c = make(g_page, L"STATIC", text.c_str(), SS_NOPREFIX | SS_LEFT, x, y, w, h, id, font);
    SetWindowLongPtrW(c, GWLP_USERDATA, role);
    return c;
}
// Eingabefeld: echtes EDIT im selbst gezeichneten Rahmen
static HWND field(const RECT& frame, const std::wstring& text, int id) {
    ui::Canvas cv(1, 1, g_dpi);
    ui::Field f;
    f.r = frame;
    RECT in = f.inner(cv);
    HWND e = make(g_page, L"EDIT", text.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, in.left, in.top, in.right - in.left, in.bottom - in.top, id, ui::TEXT);
    g_frames.push_back({ frame, e });
    return e;
}

static int build(const std::vector<Addon>& addons, const Json& cfg) {
    namespace sz = ui::sz;
    namespace sym = ui::sym;
    using ui::TEXT; using ui::SMALL; using ui::BOLD; using ui::TITLE;
    const int L = S(sz::MARGIN), R = S(sz::WIN_W - sz::MARGIN), F = S(sz::FOCUS_GAP), C = S(sz::CONTROL), PAD_Y = S(sz::ROW_PAD_Y);
    const int TX = L + S(sz::INDENT), TR = R - S(sz::ROW_PAD_X);   // Textspalte, rechter Rand der Zeilen
    int y = S(sz::TITLE_TOP);
    label(T(L"Einstellungen", L"Settings"), TITLE, R_PAGE, L, y, R - L, S(sz::TITLE_H));
    y += S(sz::TITLE_H);

    // Karte und Zeilen: row() trennt von der Zeile davor und liefert ihre Oberkante
    int rows = 0;
    auto heading = [&](const std::wstring& t) { y += S(sz::HEAD_TOP); label(t, BOLD, R_PAGE, L, y, R - L, S(sz::HEAD_H)); y += S(sz::HEAD_H + sz::HEAD_GAP); };
    auto card_begin = [&] { g_cards.push_back({ { L, y, R, y }, {} }); y += S(sz::BORDER); rows = 0; };
    auto card_end = [&] { y += S(sz::BORDER); g_cards.back().r.bottom = y; y += S(sz::CARD_GAP); };
    auto row = [&](int h, const wchar_t* glyph) {
        if (rows++) { g_cards.back().lines.push_back(y); y += S(sz::BORDER); }
        if (glyph) g_glyphs.push_back({ { L + S(sz::ROW_PAD_X), y, L + S(sz::ROW_PAD_X + sz::ROW_ICON), y + h }, glyph });
        int top = y;
        y += h;
        return top;
    };
    auto min_row = [&](int content) { return std::max(S(sz::ROW_MIN), content + 2 * PAD_Y); };
    // Schalter über die ganze Zeile (Text links, An/Aus und Schalter rechts)
    auto toggle = [&](const std::wstring& text, int id, const wchar_t* glyph) {
        int lw = TR + F - TX - F - S(sz::SWITCH_W + sz::GAP + sz::STATE_W + sz::GAP);
        int h = min_row(text_h(TEXT, text, lw));
        int top = row(h, glyph);
        return make(g_page, L"BUTTON", text.c_str(), WS_TABSTOP | BS_AUTOCHECKBOX, TX, top, TR + F - TX, h, id, TEXT);
    };

    heading(L"Home Assistant");
    card_begin();
    {
        const std::wstring name = T(L"Lokale IP-Adresse", L"Local IP address"), hint = ip_cue();
        int fx = TR - S(sz::IP_W), w = fx - S(sz::GAP) - TX;
        int nh = text_h(TEXT, name, w), hh = text_h(SMALL, hint, w);
        int h = min_row(nh + hh), top = row(h, sym::HOME), ty = top + (h - nh - hh) / 2;
        label(hint, SMALL, R_GREY, TX, ty + nh, w, hh);   // vor dem Feld angelegt: die Beschriftung steht direkt davor (Vorlesen)
        label(name, TEXT, R_CARD, TX, ty, w, nh);
        std::wstring ip = widen(cfg.str("ha_ip"));
        HWND e = field({ fx, top + (h - C) / 2, TR, top + (h - C) / 2 + C }, ip, ID_IP);
        SendMessageW(e, EM_SETCUEBANNER, TRUE, (LPARAM)ip_cue());
        g_fields.push_back({ "", "ha_ip", ip_label(), ip, Json::Str, e, false, false, false, 0, 0 });
    }
    card_end();

    heading(L"Updates");
    card_begin();
    std::string mode = cfg.str("update_check");
    g_upd_first = mode == "off" || mode == "weekly" ? mode : "daily";
    g_upd_on = toggle(T(L"Automatisch nach Updates suchen", L"Check for updates automatically"), ID_UPD_ON, sym::UPDATE);
    SendMessageW(g_upd_on, BM_SETCHECK, g_upd_first != "off" ? BST_CHECKED : BST_UNCHECKED, 0);
    {
        std::wstring last = last_checked();
        int cx = TX + S(sz::CHOICE_W) + S(sz::GAP), w = TR - cx;
        int h = min_row(C), lh = text_h(SMALL, last, w), top = row(h, nullptr);
        int ch = C + 2 * F;   // Fenster samt Platz für den Fokusrahmen; die Höhe der geschlossenen Anzeige bestimmt Windows aus dem Eintragshöhe -1
        g_upd_every = make(g_page, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, TX - F, 0, S(sz::CHOICE_W) + 2 * F, ch + 3 * C, ID_UPD_EVERY, TEXT);
        SendMessageW(g_upd_every, CB_ADDSTRING, 0, (LPARAM)T(L"Täglich", L"Daily"));
        SendMessageW(g_upd_every, CB_ADDSTRING, 0, (LPARAM)T(L"Wöchentlich", L"Weekly"));
        SendMessageW(g_upd_every, CB_SETCURSEL, g_upd_first == "weekly" ? 1 : 0, 0);
        SendMessageW(g_upd_every, CB_SETITEMHEIGHT, (WPARAM)-1, ch);
        RECT wr;
        GetWindowRect(g_upd_every, &wr);
        SendMessageW(g_upd_every, CB_SETITEMHEIGHT, (WPARAM)-1, ch - ((wr.bottom - wr.top) - ch));   // geschlossene Höhe = ch
        GetWindowRect(g_upd_every, &wr);
        SetWindowPos(g_upd_every, nullptr, TX - F, top + (h - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        SetWindowSubclass(g_upd_every, combo_proc, 0, 0);
        COMBOBOXINFO ci = { sizeof ci };
        if (GetComboBoxInfo(g_upd_every, &ci)) SetWindowSubclass(ci.hwndList, list_proc, 0, 0);
        EnableWindow(g_upd_every, g_upd_first != "off");
        label(last, SMALL, R_GREY, cx, top + (h - lh) / 2, w, lh, ID_UPD_LAST);
    }
    card_end();

    heading(L"Add-ons");
    if (addons.empty()) {
        card_begin();
        std::wstring none = T(L"Keine Add-ons installiert. Über das Tray-Symbol („Add-on hinzufügen…“) kommen welche dazu.", L"No add-ons installed. Add some from the tray icon (\u201cAdd add-on\u2026\u201d).");
        int w = R - L - 2 * S(sz::ROW_PAD_X), nh = text_h(TEXT, none, w), h = min_row(nh);
        int top = row(h, nullptr);
        label(none, TEXT, R_CARD, L + S(sz::ROW_PAD_X), top + (h - nh) / 2, w, nh);
        card_end();
    }
    for (size_t i = 0; i < addons.size(); i++) {
        const Addon& a = addons[i];
        const Json* plug = cfg.find("plugins") ? cfg.find("plugins")->find(a.name) : nullptr;
        static const Json none = Json::object();
        const Json* def = a.manifest.find("defaults");   // ohne "defaults" gibt es nur den Schalter
        if (!def) def = &none;
        if (!plug) continue;
        int base = ID_ADDON + 100 * (int)i;
        std::wstring title = mtext(a.manifest, "title", a.name);
        bool todo = g_public ? plug->flag("todo", false) : needs_setup(a, plug);
        if (todo) title += T(L" (erst über das Tray einrichten)", L" (set up from the tray icon first)");
        bool on = plug->flag("enabled", false);
        card_begin();
        HWND c = toggle(title, base, addon_icon(a.name));
        SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
        if (todo) EnableWindow(c, FALSE);
        g_fields.push_back({ a.name, "enabled", title, on ? L"1" : L"0", Json::Bool, c, false, false, false, 0, 0 });
        auto list = a.manifest.find("settings");
        int j = 0;
        for (size_t k = 0; list && list->type == Json::Arr && k < list->a.size() && j < 40; k++) {
            const Json& s = list->a[k];
            std::string key = s.str("key");
            const Json* dv = def->find(key);
            if (!dv || dv->type == Json::Null || dv->type == Json::Arr || dv->type == Json::Obj) continue;
            const Json* cur = plug->find(key);
            if (!cur || cur->type != dv->type) cur = dv;
            std::wstring text = mtext(s, "label", key), first = cur->type == Json::Bool ? (cur->b ? L"1" : L"0") : widen(cur->s);
            int id = base + 1 + j++;
            Field f = { a.name, key, text, first, dv->type, nullptr, false, false, false, 0, 0 };
            if (dv->type == Json::Bool) {
                f.ctl = toggle(text, id, nullptr);
                SendMessageW(f.ctl, BM_SETCHECK, cur->b ? BST_CHECKED : BST_UNCHECKED, 0);
            } else if (dv->type == Json::Num) {
                f.decimal = dv->s.find_first_of(".eE") != std::string::npos;
                auto lim = [&](const char* n, bool& has, double& v) { auto m = s.find(n); has = m && m->type == Json::Num; if (has) v = atof(m->s.c_str()); };
                lim("min", f.has_min, f.lo);
                lim("max", f.has_max, f.hi);
                int fx = TR - S(sz::NUMBER_W), w = fx - S(sz::GAP) - TX, lh = text_h(TEXT, text, w);
                int h = min_row(std::max(lh, C)), top = row(h, nullptr);
                label(text, TEXT, R_CARD, TX, top + (h - lh) / 2, w, lh);
                f.ctl = field({ fx, top + (h - C) / 2, TR, top + (h - C) / 2 + C }, first, id);
            } else {
                bool file = f.file = s.str("type") == "file";
                int w = TR - TX, lh = text_h(TEXT, text, w);
                int h = 2 * PAD_Y + lh + S(sz::LABEL_GAP) + C, top = row(h, nullptr), fy = top + PAD_Y + lh + S(sz::LABEL_GAP);
                label(text, TEXT, R_CARD, TX, top + PAD_Y, w, lh);
                int fr = file ? TR - S(sz::BROWSE_W + sz::BUTTON_GAP) : TR;
                f.ctl = field({ TX, fy, fr, fy + C }, first, id);
                if (file) make(g_page, L"BUTTON", T(L"Durchsuchen…", L"Browse…"), WS_TABSTOP, TR - S(sz::BROWSE_W) - F, fy - F, S(sz::BROWSE_W) + 2 * F, C + 2 * F, id + 50, TEXT);
            }
            g_fields.push_back(f);
        }
        card_end();
    }
    return y - S(sz::CARD_GAP) + S(sz::PAGE_BOTTOM);
}

// ---------------------------------------------------------------- Scrollen
static void scroll_to(int y) {
    SCROLLINFO si = { sizeof si, SIF_POS };
    GetScrollInfo(g_page, SB_VERT, &si);
    int old = si.nPos;
    si.nPos = y;
    SetScrollInfo(g_page, SB_VERT, &si, TRUE);
    GetScrollInfo(g_page, SB_VERT, &si);   // Windows hat auf den gültigen Bereich begrenzt
    ScrollWindowEx(g_page, 0, old - si.nPos, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    UpdateWindow(g_page);
}
static int scroll_pos() {
    SCROLLINFO si = { sizeof si, SIF_POS };
    GetScrollInfo(g_page, SB_VERT, &si);
    return si.nPos;
}
static void reveal(HWND c) {   // nur nach Tastenbedienung und Eingabefehlern, nie beim Mausklick: sonst wandert der Inhalt zwischen Drücken und Loslassen
    RECT r, v;
    if (!c || !IsChild(g_page, c)) return;
    GetWindowRect(c, &r);
    MapWindowPoints(nullptr, g_page, (POINT*)&r, 2);
    GetClientRect(g_page, &v);
    if (r.top < S(ui::sz::REVEAL_TOP)) scroll_to(scroll_pos() + r.top - S(ui::sz::REVEAL_TOP));
    else if (r.bottom > v.bottom - S(ui::sz::REVEAL_BOTTOM)) scroll_to(scroll_pos() + r.bottom - v.bottom + S(ui::sz::REVEAL_BOTTOM));
}

static void repaint_frame(HWND edit) {
    for (const Frame& f : g_frames)
        if (f.edit == edit) {
            RECT r = f.r;
            OffsetRect(&r, 0, -scroll_pos());
            InvalidateRect(g_page, &r, FALSE);
        }
}

static LRESULT CALLBACK page_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND: {
        HWND c = (HWND)lp;
        UINT n = HIWORD(wp);
        if (n == EN_SETFOCUS || n == EN_KILLFOCUS) repaint_frame(c);
        else if (c == g_upd_every) InvalidateRect(c, nullptr, FALSE);   // geöffnet, geschlossen, geändert
        return SendMessageW(g_main, m, wp, lp);
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint_page(BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_page((HDC)wp); return 0;
    case WM_LBUTTONDOWN:   // Klick in den Rand eines Eingabefelds gilt dem Feld
        for (const Frame& f : g_frames) {
            RECT r = f.r;
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) + scroll_pos() };
            if (PtInRect(&r, p)) { SetFocus(f.edit); return 0; }
        }
        break;
    case WM_CTLCOLORSTATIC: {
        LONG_PTR role = GetWindowLongPtrW((HWND)lp, GWLP_USERDATA);
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, rgb(role == R_GREY ? g_t.grey : g_t.text));
        return (LRESULT)(role == R_PAGE ? g_b_window : g_b_card);
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, rgb(g_t.text));
        SetBkColor((HDC)wp, rgb(g_t.field));
        return (LRESULT)g_b_field;
    case WM_MEASUREITEM:
        ((MEASUREITEMSTRUCT*)lp)->itemHeight = S(ui::sz::CONTROL);
        return TRUE;
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT* d = (const DRAWITEMSTRUCT*)lp;
        if (d->itemState & ODS_COMBOBOXEDIT) InvalidateRect(d->hwndItem, nullptr, FALSE);   // die geschlossene Anzeige zeichnet combo_proc
        else draw_choice_item(*d);
        return TRUE;
    }
    case WM_NOTIFY: {
        const NMCUSTOMDRAW* d = (const NMCUSTOMDRAW*)lp;
        if (d->hdr.code != NM_CUSTOMDRAW) break;
        return draw_button(*d);
    }
    case WM_MOUSEWHEEL:
        scroll_to(scroll_pos() - GET_WHEEL_DELTA_WPARAM(wp) * S(ui::sz::SCROLL_WHEEL) / WHEEL_DELTA);
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO si = { sizeof si, SIF_ALL };
        GetScrollInfo(w, SB_VERT, &si);
        int y = si.nPos;
        switch (LOWORD(wp)) {
        case SB_LINEUP: y -= S(ui::sz::SCROLL_LINE); break;
        case SB_LINEDOWN: y += S(ui::sz::SCROLL_LINE); break;
        case SB_PAGEUP: y -= (int)si.nPage; break;
        case SB_PAGEDOWN: y += (int)si.nPage; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = si.nMax; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: y = si.nTrackPos; break;
        }
        scroll_to(y);
        return 0;
    }
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---------------------------------------------------------------- Speichern
static void bad_input(HWND w, const std::wstring& msg, HWND ctl) {
    MessageBoxW(w, msg.c_str(), APP_NAME, MB_ICONINFORMATION);
    SetFocus(ctl);
    reveal(ctl);
}

static void report(HWND w, Apply r) {
    if (r == APPLY_BROKEN) return broken(w);
    const wchar_t* t = r == APPLY_FIREWALL ? T(L"Die Firewall-Regel konnte nicht auf die neue Adresse geändert werden. Es wurde nichts gespeichert.", L"The firewall rule couldn\u2019t be changed to the new address. Nothing was saved.")
                     : r == APPLY_BUSY ? T(L"Die Einstellungsdatei wird gerade von einem anderen Programm geändert. Es wurde nichts gespeichert. Bitte noch einmal versuchen.",
                                           L"Another program is changing the settings file right now. Nothing was saved. Please try again.")
                     : r == APPLY_INVALID ? T(L"Ungültige Werte. Es wurde nichts gespeichert. Bitte das Fenster neu öffnen.", L"Invalid values. Nothing was saved. Please reopen the window.")
                     : T(L"Die Einstellungen konnten nicht gespeichert werden.", L"The settings couldn\u2019t be saved.");
    MessageBoxW(w, t, APP_NAME, MB_ICONERROR | MB_SETFOREGROUND);
}

// Erst alles prüfen (nur was geändert wurde), dann die Änderungen anwenden: mit Adminrechten direkt, sonst in einem erhöhten Prozess
static void save(HWND w) {
    std::vector<std::string> nums(g_fields.size());
    std::vector<bool> changed(g_fields.size());
    bool any = false;
    for (size_t i = 0; i < g_fields.size(); i++) {   // erst alles prüfen
        const Field& f = g_fields[i];
        std::wstring v = value(f);
        if (v == f.first) continue;   // ein alter, von Hand gesetzter Wert außerhalb der Grenzen soll das Speichern nicht blockieren
        changed[i] = any = true;
        if (f.addon.empty() && !valid_ip(v)) return bad_input(w, ip_error(), f.ctl);
        if (f.kind == Json::Num && !parse_number(v, f.decimal, f.has_min ? &f.lo : nullptr, f.has_max ? &f.hi : nullptr, nums[i]))
            return bad_input(w, T(L"„", L"\u201c") + f.label + T(L"“: Bitte ", L"\u201d: Please enter ") + num_hint(f) + T(L" eingeben.", L"."), f.ctl);
    }
    std::string mode = upd_mode();
    bool mode_changed = mode != g_upd_first;
    any = any || mode_changed;
    Json c;
    if (!g_public && !read_config(scan_addons(), c)) return broken(w);
    if (!any) { DestroyWindow(w); return; }
    Json ch = Json::object();
    for (size_t i = 0; i < g_fields.size(); i++) {
        const Field& f = g_fields[i];
        if (!changed[i]) continue;
        std::wstring v = value(f);
        if (f.addon.empty()) { ch["ha_ip"] = narrow(v); continue; }
        Json& s = ch["plugins"][f.addon];
        if (f.kind == Json::Bool) s[f.key] = Json(v == L"1");
        else if (f.kind == Json::Num) { Json n; n.type = Json::Num; n.s = nums[i]; s[f.key] = n; }
        else s[f.key] = Json(narrow(v));
    }
    if (mode_changed) ch["update_check"] = mode;
    if (g_public) {   // die Änderungen reisen hexadezimal in der Befehlszeile (keine Anführungszeichen, keine Zwischendatei)
        std::wstring hex;
        wchar_t t[3];
        for (unsigned char b : ch.dump()) { swprintf_s(t, L"%02x", b); hex += t; }
        g_busy = true;
        int rc = run_elevated(w, L"--apply " + hex);
        g_busy = false;
        if (!rc) DestroyWindow(w);   // sonst: abgelehnt oder Meldung schon gezeigt, die Eingaben bleiben stehen
        return;
    }
    Apply r = apply_changes(ch);
    if (r == APPLY_OK) DestroyWindow(w);
    else report(w, r);
}

int run_apply(const std::wstring& hex) {
    g_cfg_path = data_dir() + L"\\config.json";
    std::string text;
    auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1; };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        int hi = digit(hex[i]), lo = digit(hex[i + 1]);
        if (hi < 0 || lo < 0) break;
        text += (char)(hi * 16 + lo);
    }
    Json ch;
    if (text.size() * 2 != hex.size() || !Json::parse(text, ch)) ch = Json();   // unvollständig oder kein JSON: nichts übernehmen
    Apply r = apply_changes(ch);
    if (r != APPLY_OK && !quiet()) report(nullptr, r);
    return r != APPLY_OK;
}

void run_open_config() {
    g_cfg_path = data_dir() + L"\\config.json";
    open_config();
}

static void browse(int id) {
    for (auto& f : g_fields) {
        if (GetDlgCtrlID(f.ctl) != id) continue;
        std::vector<wchar_t> buf(32768);
        wcsncpy_s(buf.data(), buf.size(), value(f).c_str(), _TRUNCATE);
        OPENFILENAMEW o = { sizeof o };
        o.hwndOwner = g_main;
        o.lpstrFilter = T(L"Alle Dateien (*.*)\0*.*\0", L"All files (*.*)\0*.*\0");
        o.lpstrFile = buf.data();
        o.nMaxFile = (DWORD)buf.size();
        o.lpstrTitle = f.label.c_str();
        o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (GetOpenFileNameW(&o)) SetWindowTextW(f.ctl, buf.data());
    }
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (g_busy) return 0;
        if (id == IDOK && !g_info.empty()) {   // "… ändern": das Einrichten mit Adminrechten, danach ist dieses Fenster fertig
            g_busy = true;
            int rc = run_elevated(w, L"--setup " + widen(g_info));
            g_busy = false;
            if (rc >= 0) { g_exit = rc; DestroyWindow(w); }
        }
        else if (id == IDOK) save(w);
        else if (id == IDCANCEL) DestroyWindow(w);
        else if (id == ID_OPEN && g_public) { g_busy = true; run_elevated(w, L"--open-config"); g_busy = false; }
        else if (id == ID_OPEN) open_config();
        else if (id == ID_UPD_ON && HIWORD(wp) == BN_CLICKED) EnableWindow(g_upd_every, upd_mode() != "off");
        else if (id >= ID_ADDON && (id - ID_ADDON) % 100 >= 50 && HIWORD(wp) == BN_CLICKED) browse(id - 50);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint_bar(BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_bar((HDC)wp); return 0;
    case WM_NOTIFY: {
        const NMCUSTOMDRAW* d = (const NMCUSTOMDRAW*)lp;
        if (d->hdr.code != NM_CUSTOMDRAW) break;
        return draw_button(*d);
    }
    case WM_SETTINGCHANGE:   // hell/dunkel oder hoher Kontrast wurde umgestellt
        if (wp == SPI_SETHIGHCONTRAST || (lp && !wcscmp((const wchar_t*)lp, L"ImmersiveColorSet"))) apply_theme();
        break;
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        apply_theme();
        break;
    case WM_CLOSE:
        if (g_busy) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// Fenster "ist eingerichtet": Überschrift und eine Karte mit dem Status
static int build_info(const Addon& a) {
    namespace sz = ui::sz;
    const int L = S(sz::MARGIN), R = S(sz::WIN_W - sz::MARGIN);
    int y = S(sz::TITLE_TOP);
    label(mtext(a.manifest, "title", a.name), ui::TITLE, R_PAGE, L, y, R - L, S(sz::TITLE_H));
    y += S(sz::TITLE_H + sz::HEAD_GAP);
    std::wstring done = mtext(a.manifest, "setup_done", narrow(T(L"Bereits eingerichtet.", L"Already set up.")));
    int w = R - L - 2 * S(sz::ROW_PAD_X), nh = text_h(ui::TEXT, done, w), h = std::max(S(sz::ROW_MIN), nh + 2 * S(sz::ROW_PAD_Y));
    g_cards.push_back({ { L, y, R, y + h + 2 * S(sz::BORDER) }, {} });
    label(done, ui::TEXT, R_CARD, L + S(sz::ROW_PAD_X), y + S(sz::BORDER) + (h - nh) / 2, w, nh);
    return y + h + 2 * S(sz::BORDER) + S(sz::PAGE_BOTTOM);
}

int run_settings(const std::string& setup_info) {
    g_info = setup_info;
    g_exit = g_info.empty() ? 0 : 1;
    g_public = g_info.empty() && !IsUserAnAdmin() && (!data_dir_custom() || GetEnvironmentVariableW(L"POLTERGEIST_PUBLIC", nullptr, 0));   // Tests (--data) erzwingen es so
    Json cfg;
    if (g_public) {
        std::string text;
        if (!read_file(data_dir() + L"\\public\\settings.json", text) || !Json::parse(text, cfg) || cfg.type != Json::Obj)
            return run_elevated(nullptr, L"--settings") ? 1 : 0;   // keine Ansicht (Host nie gelaufen, Datei kaputt): wie früher mit Adminrechten
    }
    const std::wstring cls = g_info.empty() ? APP_NAME L".Settings" : APP_NAME L".SetupInfo";
    HANDLE once = CreateMutexW(nullptr, FALSE, (L"Local\\" + cls + L"." + std::to_wstring(data_tag())).c_str());
    if (!once) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {   // schon offen: das vorhandene Fenster nach vorn
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, cls.c_str(), nullptr));)
            if (GetPropW(h, TAG) == (HANDLE)data_tag()) {
                if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
                SetForegroundWindow(h);
            }
        return g_exit;
    }
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    g_dpi = (int)GetDpiForSystem();
    g_cfg_path = data_dir() + L"\\config.json";
    auto addons = scan_addons();
    auto info = std::find_if(addons.begin(), addons.end(), [](const Addon& a) { return a.name == g_info; });
    if (!g_info.empty() && info == addons.end()) return 2;
    if (g_info.empty() && !g_public && !read_config(addons, cfg)) { broken(nullptr); return 1; }
    std::wstring title = !g_info.empty() ? mtext(info->manifest, "title", info->name) : std::wstring(T(APP_NAME L" Einstellungen", APP_NAME L" Settings"));
    for (ui::Font f : { ui::TEXT, ui::BOLD, ui::SMALL, ui::TITLE }) g_f[f] = ui::create_font(f, g_dpi);
    apply_theme();

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.lpszClassName = cls.c_str();
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    WNDCLASSW pc = c;
    pc.lpfnWndProc = page_proc;
    pc.lpszClassName = PAGE_CLASS;
    pc.hIcon = nullptr;
    RegisterClassW(&pc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    g_main = CreateWindowW(c.lpszClassName, title.c_str(), style, 0, 0, S(ui::sz::WIN_W), px(400), nullptr, nullptr, inst, nullptr);
    SetPropW(g_main, TAG, (HANDLE)data_tag());
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(g_main, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner);
    apply_theme();   // jetzt auch die Titelleiste
    g_page = CreateWindowExW(WS_EX_CONTROLPARENT, PAGE_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN, 0, 0, S(ui::sz::WIN_W), px(300),
                             g_main, nullptr, inst, nullptr);
    int content = g_info.empty() ? build(addons, cfg) : build_info(*info);

    // Größe: so hoch wie der Inhalt, höchstens der Arbeitsbereich (dann mit Scrollleiste); die Knopfleiste unten ist immer sichtbar
    namespace sz = ui::sz;
    const int bar = S(2 * sz::BAR_PAD + sz::CONTROL) + S(sz::BORDER), width = S(sz::WIN_W);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT r = { 0, 0, width, content + bar };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, g_dpi);
    int nc_h = r.bottom - r.top - content - bar, nc_w = r.right - r.left - width;
    int view = std::min<int>(content, work.bottom - work.top - nc_h - bar);
    bool scrolls = view < content;
    int cw = width + (scrolls ? GetSystemMetricsForDpi(SM_CXVSCROLL, g_dpi) : 0), ch = view + bar;
    int fw = cw + nc_w, fh = ch + nc_h;
    g_view = view;
    SetWindowPos(g_main, nullptr, work.left + (work.right - work.left - fw) / 2, work.top + (work.bottom - work.top - fh) / 2, fw, fh, SWP_NOZORDER);
    SetWindowPos(g_page, nullptr, 0, 0, cw, view, SWP_NOZORDER);

    // Knopfleiste: "Datei öffnen" links, "Speichern" und "Abbrechen" rechts (die Fenster lassen außen Platz für den Fokusrahmen)
    const int F = S(sz::FOCUS_GAP), by = view + S(sz::BORDER) + S(sz::BAR_PAD) - F, bh = S(sz::CONTROL) + 2 * F;
    ui::Canvas cv(1, 1, g_dpi);
    auto body_w = [&](const wchar_t* t) { return std::max(S(sz::BUTTON_MIN), cv.text_width(ui::TEXT, t) + 2 * S(sz::BUTTON_PAD)); };
    const std::wstring ok = g_info.empty() ? std::wstring(T(L"Speichern", L"Save")) : mtext(info->manifest, "setup_again");
    const wchar_t *t_open = T(L"Datei öffnen", L"Open file"), *t_cancel = T(L"Abbrechen", L"Cancel");
    const int shield = S(sz::ICON + sz::BUTTON_GAP);
    int right = S(sz::WIN_W - sz::MARGIN);
    if (g_info.empty()) make(g_main, L"BUTTON", t_open, WS_TABSTOP, S(sz::MARGIN) - F, by, body_w(t_open) + (shielded(ID_OPEN) ? shield : 0) + 2 * F, bh, ID_OPEN, ui::TEXT);
    int ok_w = body_w(ok.c_str()) + (shielded(IDOK) ? shield : 0);
    int x_cancel = right - body_w(t_cancel), x_ok = x_cancel - S(sz::BUTTON_GAP) - ok_w;
    make(g_main, L"BUTTON", ok.c_str(), WS_TABSTOP | BS_DEFPUSHBUTTON, x_ok - F, by, ok_w + 2 * F, bh, IDOK, ui::TEXT);
    make(g_main, L"BUTTON", t_cancel, WS_TABSTOP, x_cancel - F, by, body_w(t_cancel) + 2 * F, bh, IDCANCEL, ui::TEXT);
    SCROLLINFO si = { sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS, 0, content - 1, (UINT)view, 0 };
    SetScrollInfo(g_page, SB_VERT, &si, TRUE);

    ShowWindow(g_main, SW_SHOWNORMAL);
    SetForegroundWindow(g_main);
    SetFocus(g_fields.empty() ? GetDlgItem(g_main, IDOK) : g_fields[0].ctl);
    HWND last = nullptr;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        bool key = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
        if (!IsDialogMessage(g_main, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
        HWND f = GetFocus();
        if (f != last) { last = f; if (key) reveal(f); }
    }
    CloseHandle(once);
    return g_exit;
}
