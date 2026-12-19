// unlock.exe setup: Fenster zum Hinterlegen der PIN, gestartet vom Kern mit Adminrechten (Tray -> "PIN hinterlegen…").
// Die PIN landet nur DPAPI-verschlüsselt in SET_PIN_FILE, lesbar für SYSTEM und Administratoren.
// Aussehen: Windows-11-Stil wie die Fenster des Kerns. theme.h ist eine Kopie von dort (ein Test vergleicht beide), gezeichnet wird nur, was
// dieses Fenster braucht. Felder und Knöpfe bleiben echte Steuerelemente.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dpapi.h>
#include <dwmapi.h>
#include <sddl.h>
#include "theme.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace sz = ui::sz;

static HWND g_pin, g_again, g_hint;
static ui::Theme g_t;
static HBRUSH g_b_window, g_b_card, g_b_field;
static HFONT g_font;
static RECT g_card, g_frame[2];   // Karte, Rahmen der beiden Felder
static int g_line, g_view;        // Trennlinie in der Karte; Höhe über der Knopfleiste
static int g_dpi = 96, g_result = 1;
static int px(int v) { return MulDiv(v, g_dpi, 96); }

// Test: Die PIN-Datei liegt nicht im echten Datenordner (ProgramData\Poltergeist). Nur dann wirken POLTERGEIST_LANG und POLTERGEIST_THEME.
static bool testing() {
    wchar_t file[512] = L"", data[512] = L"";
    DWORD n = GetEnvironmentVariableW(L"SET_PIN_FILE", file, 512), d = GetEnvironmentVariableW(L"ProgramData", data, 512);
    return !(d && d < 480 && n && n < 512 && wcslen(file) > wcslen(data) + 12 && !_wcsnicmp(file, data, wcslen(data)) && !_wcsnicmp(file + wcslen(data), L"\\Poltergeist\\", 13));
}

// Sprache: Windows-Anzeigesprache des Benutzers (Deutsch, jede Region; sonst Englisch). Zum Testen erzwingt POLTERGEIST_LANG=de|en die Sprache.
static const wchar_t* T(const wchar_t* de, const wchar_t* en) {
    static int german = -1;
    if (german < 0) {
        wchar_t lang[8] = L"";
        bool test = GetEnvironmentVariableW(L"POLTERGEIST_LANG", lang, 8) && (!wcscmp(lang, L"de") || !wcscmp(lang, L"en")) && testing();
        german = test ? !wcscmp(lang, L"de") : PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    }
    return german ? de : en;
}

// Erst Nebendatei mit den engen Rechten, dann ersetzen: Bei einem Fehler bleibt die alte PIN erhalten
static bool save(const wchar_t (&pin)[16], int len) {
    wchar_t path[512] = L"";
    DWORD n = GetEnvironmentVariableW(L"SET_PIN_FILE", path, 512);
    if (!n || n >= 512) return false;
    BYTE raw[16];
    for (int i = 0; i < len; i++) raw[i] = (BYTE)pin[i];
    DATA_BLOB in = { (DWORD)len, raw }, out = {};
    BOOL ok = CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out);
    SecureZeroMemory(raw, sizeof raw);
    if (!ok) return false;
    std::wstring tmp = std::wstring(path) + L".neu";
    DeleteFileW(tmp.c_str());
    SECURITY_ATTRIBUTES sa = { sizeof sa };
    ok = ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
    if (ok) {
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE | DELETE, 0, &sa, CREATE_NEW, 0, nullptr);
        ok = h != INVALID_HANDLE_VALUE;
        if (ok) {
            // über das offene Handle umbenennen, denn die neuen Rechte gelten schon
            alignas(FILE_RENAME_INFO) BYTE buf[sizeof(FILE_RENAME_INFO) + sizeof path] = {};
            auto r = (FILE_RENAME_INFO*)buf;
            r->ReplaceIfExists = TRUE;
            r->FileNameLength = (DWORD)(wcslen(path) * sizeof(wchar_t));
            memcpy(r->FileName, path, r->FileNameLength);
            ok = WriteFile(h, out.pbData, out.cbData, &n, nullptr) && n == out.cbData
                 && SetFileInformationByHandle(h, FileRenameInfo, r, sizeof buf);
            FILE_DISPOSITION_INFO remove = { TRUE };
            if (!ok) SetFileInformationByHandle(h, FileDispositionInfo, &remove, sizeof remove);
            CloseHandle(h);
        }
        LocalFree(sa.lpSecurityDescriptor);
    }
    LocalFree(out.pbData);
    return ok;
}

static void submit(HWND w) {
    wchar_t pin[16] = L"", again[16] = L"";
    int len = GetWindowTextW(g_pin, pin, 16);
    GetWindowTextW(g_again, again, 16);
    bool digits = len >= 4 && len <= 12;
    for (int i = 0; i < len; i++) if (pin[i] < L'0' || pin[i] > L'9') digits = false;
    const wchar_t* error = nullptr;
    if (!digits) error = T(L"Die PIN muss aus 4 bis 12 Ziffern bestehen.", L"The PIN must be 4 to 12 digits.");
    else if (wcscmp(pin, again)) error = T(L"Die beiden Eingaben sind verschieden.", L"The two entries don\u2019t match.");
    else if (!save(pin, len)) error = T(L"Die PIN konnte nicht gespeichert werden.", L"The PIN couldn\u2019t be saved.");
    SecureZeroMemory(pin, sizeof pin);
    SecureZeroMemory(again, sizeof again);
    if (error) {
        SetWindowTextW(g_hint, error);
        InvalidateRect(g_hint, nullptr, TRUE);
        SetFocus(g_pin);
        return;
    }
    g_result = 0;
    DestroyWindow(w);
}

// ---------------------------------------------------------------- Aussehen
static HBRUSH brush(ui::Ink c) { return CreateSolidBrush(RGB(c.r, c.g, c.b)); }
static COLORREF rgb(ui::Ink c) { return RGB(c.r, c.g, c.b); }

// Farben nach Windows (hell/dunkel/hoher Kontrast), beim Öffnen und wenn Windows sie ändert
static void apply_theme(HWND w) {
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    wchar_t v[8] = L"";
    bool dark = testing() && GetEnvironmentVariableW(L"POLTERGEIST_THEME", v, 8) ? !wcscmp(v, L"dark") : !light;
    g_t = ui::theme(dark);
    HBRUSH old[] = { g_b_window, g_b_card, g_b_field };
    g_b_window = brush(g_t.window);
    g_b_card = brush(g_t.card);
    g_b_field = brush(g_t.field);
    for (HBRUSH b : old) if (b) DeleteObject(b);
    BOOL title = dark && !g_t.contrast;   // dunkle Titelleiste
    DwmSetWindowAttribute(w, DWMWA_USE_IMMERSIVE_DARK_MODE, &title, sizeof title);
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// Gezeichnet wird in ein 32-Bit-Bild, damit die Rundungen geglättet sind; am Ende kommt es auf einmal auf den Bildschirm
struct Picture {
    int width, height;
    HDC dc;
    HBITMAP bmp;
    HGDIOBJ old = nullptr;
    DWORD* bits = nullptr;
    Picture(int w, int h) : width(w), height(h), dc(CreateCompatibleDC(nullptr)) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;   // erste Zeile oben
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        if (bmp) old = SelectObject(dc, bmp);
        else width = height = 0;
    }
    ~Picture() {
        if (old) SelectObject(dc, old);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    // Abgerundetes Rechteck; stroke > 0: nur der Rand, nach innen
    void shape(const RECT& r, int radius, ui::Ink c, int stroke = 0) {
        GdiFlush();
        double rad = radius;
        for (int y = std::max<int>(0, r.top); y < std::min<int>(height, r.bottom); y++)
            for (int x = std::max<int>(0, r.left); x < std::min<int>(width, r.right); x++) {
                double cx = x + 0.5, cy = y + 0.5;   // Abstand der Pixelmitte zum Rand, innen negativ
                double qx = std::max(r.left + rad - cx, cx - (r.right - rad)), qy = std::max(r.top + rad - cy, cy - (r.bottom - rad));
                double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
                double d = sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - rad;
                double cov = std::min(1.0, std::max(0.0, 0.5 - d));
                if (stroke) cov -= std::min(1.0, std::max(0.0, 0.5 - (d + stroke)));
                blend(x, y, c, cov);
            }
    }
    // Schrift mittig: GDI liefert weiß auf schwarz nur die Deckung; dunkle Schrift wird etwas angehoben (sonst blass, wie im Kern)
    void text(const wchar_t* str, RECT r, ui::Ink c, HFONT font) {
        int w = r.right - r.left, h = r.bottom - r.top;
        Picture m(w, h);
        if (!m.width) return;
        HGDIOBJ prev = SelectObject(m.dc, font);
        SetBkMode(m.dc, TRANSPARENT);
        SetTextColor(m.dc, RGB(255, 255, 255));
        RECT all = { 0, 0, w, h };
        DrawTextW(m.dc, str, -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(m.dc, prev);
        GdiFlush();
        double gamma = c.r + c.g + c.b > 3 * 127 ? 0.95 : 0.85;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (int cov = (m.bits[y * w + x] >> 8) & 255)
                    blend(r.left + x, r.top + y, c, pow(cov / 255.0, gamma));
    }
    void blend(int x, int y, ui::Ink c, double cov) {
        double a = c.a * cov, k = 1 - a;
        if (a <= 0 || x < 0 || y < 0 || x >= width || y >= height) return;
        DWORD& p = bits[y * width + x];
        auto ch = [&](int shift, int src) { return (DWORD)(src * a + ((p >> shift) & 255) * k + 0.5) << shift; };
        p = ch(16, c.r) | ch(8, c.g) | ch(0, c.b);
    }
    void copy_to(HDC target) const { BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY); }
};

// Schrift aus theme.h; fehlt sie (Windows 10), gilt der Ersatz
static HFONT create_font() {
    const ui::FontDef& d = ui::FONTS[ui::TEXT];
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = nullptr;
    for (const wchar_t* face : { d.face, d.fallback }) {
        font = CreateFontW(-px(d.size), 0, 0, 0, d.weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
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

// Größe eines Texts in der Fensterschrift; width > 0: mit Umbruch an dieser Breite
static SIZE measure(const wchar_t* text, int width = 0) {
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ prev = SelectObject(dc, g_font);
    RECT r = { 0, 0, width, 0 };
    DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_NOPREFIX | (width ? DT_WORDBREAK : DT_SINGLELINE));
    SelectObject(dc, prev);
    DeleteDC(dc);
    return { r.right, r.bottom };
}

static void paint(HWND w, HDC dc) {
    RECT rc;
    GetClientRect(w, &rc);
    Picture p(rc.right, rc.bottom);
    int line = px(sz::BORDER), radius = px(sz::RADIUS);
    p.shape(rc, 0, g_t.window);
    p.shape(g_card, px(sz::CARD_RADIUS), g_t.card);
    p.shape(g_card, px(sz::CARD_RADIUS), g_t.line, line);
    p.shape({ g_card.left + line, g_line, g_card.right - line, g_line + line }, 0, g_t.line);
    for (int i = 0; i < 2; i++) {   // Rahmen mit betonter Unterkante, beim Fokus in der Akzentfarbe
        const RECT& f = g_frame[i];
        bool focus = GetFocus() == (i ? g_again : g_pin);
        p.shape(f, radius, g_t.field);
        p.shape(f, radius, g_t.line, line);
        p.shape({ f.left + radius / 2, f.bottom - (focus ? px(sz::FIELD_LINE) : line), f.right - radius / 2, f.bottom }, 0, focus ? g_t.accent : g_t.grey);
    }
    p.shape({ 0, g_view, rc.right, rc.bottom }, 0, g_t.card);
    p.shape({ 0, g_view, rc.right, g_view + line }, 0, g_t.line);
    p.copy_to(dc);
}

static LRESULT draw_button(const NMCUSTOMDRAW& d) {
    if (d.dwDrawStage != CDDS_PREERASE && d.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = d.hdr.hwndFrom;
    RECT rc;
    GetClientRect(h, &rc);
    Picture p(rc.right, rc.bottom);
    p.shape(rc, 0, g_t.card);
    RECT b = rc;   // außen Platz für den Fokusrahmen
    InflateRect(&b, -px(sz::FOCUS_GAP), -px(sz::FOCUS_GAP));
    int radius = px(sz::RADIUS);
    bool primary = GetDlgCtrlID(h) == IDOK, hot = (d.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
    p.shape(b, radius, primary ? g_t.accent : g_t.button);
    if (hot) p.shape(b, radius, d.uItemState & CDIS_SELECTED ? g_t.press : g_t.hover);
    p.shape(b, radius, primary ? g_t.accent : g_t.line, px(sz::BORDER));
    if ((d.uItemState & CDIS_FOCUS) && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))   // nur bei Tastenbedienung
        p.shape(rc, px(sz::RADIUS + sz::FOCUS_GAP), g_t.text, px(sz::FOCUS));
    wchar_t text[32] = L"";
    GetWindowTextW(h, text, 32);
    p.text(text, b, g_t.contrast && hot ? g_t.hover_text : primary ? g_t.on_accent : g_t.text, g_font);
    p.copy_to(d.hdc);
    return CDRF_SKIPDEFAULT;
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) InvalidateRect(w, &g_card, FALSE);
        if (LOWORD(wp) == IDOK) submit(w);
        if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint(w, BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint(w, (HDC)wp); return 0;
    case WM_CTLCOLORSTATIC: {
        bool card = GetWindowLongPtrW((HWND)lp, GWLP_USERDATA) != 0;   // Beschriftung eines Felds
        SetBkColor((HDC)wp, rgb(card ? g_t.card : g_t.window));
        SetTextColor((HDC)wp, rgb((HWND)lp == g_hint ? g_t.error : g_t.text));
        return (LRESULT)(card ? g_b_card : g_b_window);
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, rgb(g_t.text));
        SetBkColor((HDC)wp, rgb(g_t.field));
        return (LRESULT)g_b_field;
    case WM_NOTIFY: {
        const NMCUSTOMDRAW* d = (const NMCUSTOMDRAW*)lp;
        if (d->hdr.code != NM_CUSTOMDRAW) break;
        return draw_button(*d);
    }
    case WM_LBUTTONDOWN: {   // Klick in den Rand eines Eingabefelds gilt dem Feld
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        for (int i = 0; i < 2; i++) if (PtInRect(&g_frame[i], p)) SetFocus(i ? g_again : g_pin);
        break;
    }
    case WM_SETTINGCHANGE:   // hell/dunkel oder hoher Kontrast wurde umgestellt
        if (wp == SPI_SETHIGHCONTRAST || (lp && !wcscmp((const wchar_t*)lp, L"ImmersiveColorSet"))) apply_theme(w);
        break;
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        apply_theme(w);
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int pin_dialog() {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);   // dwmapi.dll wird verzögert geladen (LoadLibraryEx mit Flags 0): nur aus System32, wie im Kern
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    g_dpi = (int)GetDpiForSystem();
    WNDCLASSEXW c = { sizeof c };
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"Poltergeist.Pin";
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // Symbol (unlock.rc) für Titelleiste (klein) und Taskleiste (groß)
    c.hIcon = (HICON)LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = (HICON)LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&c);
    // Maße (96 dpi aus theme.h): Beschreibung, Karte mit zwei Zeilen, Fehlermeldung, Knopfleiste
    g_font = create_font();
    const wchar_t* info = T(L"Mit dieser PIN entsperrt sich der PC auf Befehl. Sie wird verschlüsselt gespeichert und verlässt den PC nicht.", L"The PC uses this PIN to unlock itself on command. It is stored encrypted and never leaves the PC.");
    const int W = px(sz::PIN_W), L = px(sz::MARGIN), cw = W - 2 * L, line = px(sz::BORDER), F = px(sz::FOCUS_GAP), C = px(sz::CONTROL), row = px(sz::ROW_MIN);
    const int info_h = measure(info, cw).cy, card_top = px(sz::ROW_PAD_X) + info_h + px(sz::GAP);
    g_card = { L, card_top, L + cw, card_top + 2 * row + 3 * line };
    g_line = card_top + line + row;
    const int hint_top = g_card.bottom + px(sz::BUTTON_GAP);
    g_view = hint_top + px(sz::LINE_H + sz::BUTTON_GAP);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT r = { 0, 0, W, g_view + line + px(2 * sz::BAR_PAD) + C };
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_TOPMOST, g_dpi);
    int cx = r.right - r.left, cy = r.bottom - r.top;
    HWND w = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, T(L"Windows-PIN hinterlegen", L"Set Windows Hello PIN"), style, (GetSystemMetrics(SM_CXSCREEN) - cx) / 2,
                             (GetSystemMetrics(SM_CYSCREEN) - cy) / 2, cx, cy, nullptr, nullptr, c.hInstance, nullptr);
    if (!w) return 1;
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(w, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner);
    apply_theme(w);
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD s, int x, int y, int dx, int dy, int id) {
        HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | s, x, y, dx, dy, w, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
        return h;
    };
    const DWORD field = WS_TABSTOP | ES_PASSWORD | ES_NUMBER | ES_AUTOHSCROLL;
    add(L"STATIC", info, SS_NOPREFIX, L, px(sz::ROW_PAD_X), cw, info_h, 0);
    // eine Zeile der Karte: Beschriftung links, Feld rechts (echtes EDIT im gezeichneten Rahmen)
    auto pin_row = [&](int i, const wchar_t* label, int id) {
        int top = card_top + line + i * (row + line), x = L + px(sz::ROW_PAD_X), right = L + cw - px(sz::ROW_PAD_X);
        g_frame[i] = { right - px(sz::PIN_FIELD_W), top + (row - C) / 2, right, top + (row - C) / 2 + C };
        HWND text = add(L"STATIC", label, 0, x, top + (row - px(sz::LINE_H)) / 2, g_frame[i].left - px(sz::GAP) - x, px(sz::LINE_H), 0);
        SetWindowLongPtrW(text, GWLP_USERDATA, 1);
        return add(L"EDIT", L"", field, g_frame[i].left + px(sz::FIELD_PAD), top + (row - px(sz::FIELD_TEXT)) / 2,
                   px(sz::PIN_FIELD_W - 2 * sz::FIELD_PAD), px(sz::FIELD_TEXT), id);
    };
    g_pin = pin_row(0, T(L"Windows-PIN:", L"Windows Hello PIN:"), 100);
    g_again = pin_row(1, T(L"Wiederholen:", L"Repeat:"), 101);
    g_hint = add(L"STATIC", L"", 0, L, hint_top, cw, px(sz::LINE_H), 102);
    for (HWND e : { g_pin, g_again }) SendMessageW(e, EM_SETLIMITTEXT, 12, 0);
    // Knopfleiste rechtsbündig (die Fenster lassen außen Platz für den Fokusrahmen)
    const wchar_t *t_ok = T(L"Speichern", L"Save"), *t_cancel = T(L"Abbrechen", L"Cancel");
    auto body_w = [&](const wchar_t* t) { return std::max<int>(px(sz::BUTTON_MIN), measure(t).cx + 2 * px(sz::BUTTON_PAD)); };
    int by = g_view + line + px(sz::BAR_PAD) - F, x_cancel = L + cw - body_w(t_cancel), x_ok = x_cancel - px(sz::BUTTON_GAP) - body_w(t_ok);
    add(L"BUTTON", t_ok, WS_TABSTOP | BS_DEFPUSHBUTTON, x_ok - F, by, body_w(t_ok) + 2 * F, C + 2 * F, IDOK);
    add(L"BUTTON", t_cancel, WS_TABSTOP, x_cancel - F, by, body_w(t_cancel) + 2 * F, C + 2 * F, IDCANCEL);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(g_pin);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return g_result;
}
