// Einstellungsfenster (Adminrechte, vom Tray gestartet): HA-Adresse, Suche nach Updates, je Add-on ein/aus und die Felder aus "settings" im Manifest.
// Gespeichert wird in config.json, und zwar nur, was hier geändert wurde: Der Host und das Einrichten schreiben auch in die Datei.
#include "app.h"
#include "ui.h"
#include <algorithm>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

enum { ID_IP = 100, ID_OPEN = 101, ID_UPD_ON = 102, ID_UPD_EVERY = 103, ID_UPD_LAST = 104, ID_ADDON = 1000 };   // Add-on i: 1000 + 100 * i = Kästchen, +1+j = Feld j, +51+j = "Durchsuchen…"
static const wchar_t PAGE_CLASS[] = APP_NAME L".SettingsPage";
static const wchar_t TAG[] = L"Poltergeist.Data";

struct Field {
    std::string addon, key;   // addon leer = HA-Adresse
    std::wstring label, first;   // first: Wert beim Öffnen ("1"/"0" bei Kästchen)
    Json::Type kind;
    HWND ctl;
    bool decimal, has_min, has_max;
    double lo, hi;
    bool file = false;   // Dateipfad: umgebende Anführungszeichen ("Als Pfad kopieren") fallen weg
};
static std::vector<Field> g_fields;
static HWND g_main, g_page;
static HFONT g_font, g_bold, g_big;
static std::wstring g_cfg_path;
static HWND g_upd_on, g_upd_every;   // Updates: Schalter und Häufigkeit, zusammen der Config-Wert "update_check"
static std::string g_upd_first;      // Wert beim Öffnen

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

// Zahl prüfen und als JSON-Text liefern. Ganze Zahlen, außer der Standardwert ist eine Dezimalzahl.
static bool parse_num(const Field& f, const std::wstring& in, std::string& out) {
    std::string s = narrow(in);
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    while (!s.empty() && isspace((unsigned char)s.front())) s.erase(0, 1);
    if (f.decimal) for (char& c : s) if (c == ',') c = '.';
    size_t i = !s.empty() && s[0] == '-', d = i;
    while (i < s.size() && isdigit((unsigned char)s[i])) i++;
    if (i == d || s.size() > 15) return false;
    bool dot = f.decimal && i < s.size() && s[i] == '.';
    if (dot) {
        size_t e = ++i;
        while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        if (i == e) return false;
    }
    double v = strtod(s.c_str(), nullptr);
    if (i != s.size() || (f.has_min && v < f.lo) || (f.has_max && v > f.hi)) return false;
    char b[32];
    if (dot) sprintf_s(b, "%.15g", v); else sprintf_s(b, "%lld", (long long)v);
    out = b;
    return true;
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
    if (!read_file(data_dir() + L"\\update-check.json", text) || !Json::parse(text, j)) return never;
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
// Das Kästchen als Schalter im Stil von Windows 11: Text links, Schalter rechts. Bedienung und Zustand bleiben die eines Kästchens.
static void draw_switch(const NMCUSTOMDRAW& d) {
    HWND c = d.hdr.hwndFrom;
    HDC dc = d.hdc;
    bool on = SendMessageW(c, BM_GETCHECK, 0, 0) == BST_CHECKED;
    RECT r;
    GetClientRect(c, &r);
    FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
    int w = px(40), h = px(20);
    RECT tr = { 0, 0, r.right - w - px(12), r.bottom };
    std::wstring label = text_of(c);
    HGDIOBJ old_font = SelectObject(dc, (HGDIOBJ)SendMessageW(c, WM_GETFONT, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    DrawTextW(dc, label.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, old_font);

    const int s = 4;   // GDI glättet nicht: vierfach zeichnen und verkleinern
    HDC m = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w * s, h * s);
    HGDIOBJ old_bmp = SelectObject(m, bmp);
    RECT all = { 0, 0, w * s, h * s };
    FillRect(m, &all, GetSysColorBrush(COLOR_WINDOW));
    COLORREF accent = RGB(0x6b, 0x46, 0xc1), gray = GetSysColor(COLOR_GRAYTEXT);   // Lila wie das Icon
    HBRUSH track = CreateSolidBrush(on ? accent : GetSysColor(COLOR_WINDOW)), knob = CreateSolidBrush(on ? RGB(255, 255, 255) : gray);
    HPEN pen = CreatePen(PS_INSIDEFRAME, px(1) * s, on ? accent : gray);
    HGDIOBJ old_brush = SelectObject(m, track), old_pen = SelectObject(m, pen);
    RoundRect(m, 0, 0, w * s, h * s, h * s, h * s);
    int size = px(12) * s, gap = (h * s - size) / 2, x = on ? w * s - gap - size : gap;
    SelectObject(m, knob);
    SelectObject(m, GetStockObject(NULL_PEN));
    Ellipse(m, x, gap, x + size + 1, gap + size + 1);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, r.right - w, (r.bottom - h) / 2, w, h, m, 0, 0, w * s, h * s, SRCCOPY);
    SelectObject(m, old_brush);
    SelectObject(m, old_pen);
    SelectObject(m, old_bmp);
    DeleteObject(track);
    DeleteObject(knob);
    DeleteObject(pen);
    DeleteObject(bmp);
    DeleteDC(m);
    if (GetFocus() == c && !(SendMessageW(c, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) DrawFocusRect(dc, &r);
}

// ---------------------------------------------------------------- Inhalt
static bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

static int build(const std::vector<Addon>& addons, const Json& cfg) {
    int y = 20;
    add(g_page, L"STATIC", T(L"Einstellungen", L"Settings"), SS_NOPREFIX, 24, y, 472, 32, 0, g_big);
    y += 48;
    add(g_page, L"STATIC", L"Home Assistant", SS_NOPREFIX, 24, y, 472, 22, 0, g_bold);
    y += 28;
    add(g_page, L"STATIC", ip_label(), SS_NOPREFIX, 24, y, 472, 22, 0, g_font);
    y += 24;
    std::wstring ip = widen(cfg.str("ha_ip"));
    HWND e = add(g_page, L"EDIT", ip.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 24, y, 200, 28, ID_IP, g_font);
    SendMessageW(e, EM_SETCUEBANNER, TRUE, (LPARAM)ip_cue());
    g_fields.push_back({ "", "ha_ip", ip_label(), ip, Json::Str, e, false, false, false, 0, 0 });
    y += 52;
    add(g_page, L"STATIC", L"Updates", SS_NOPREFIX, 24, y, 472, 22, 0, g_bold);
    y += 28;
    std::string mode = cfg.str("update_check");
    g_upd_first = mode == "off" || mode == "weekly" ? mode : "daily";
    g_upd_on = add(g_page, L"BUTTON", T(L"Automatisch nach Updates suchen", L"Check for updates automatically"), WS_TABSTOP | BS_AUTOCHECKBOX, 24, y, 472, 24, ID_UPD_ON, g_font);
    SendMessageW(g_upd_on, BM_SETCHECK, g_upd_first != "off" ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 32;
    g_upd_every = add(g_page, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 24, y, 130, 120, ID_UPD_EVERY, g_font);
    SendMessageW(g_upd_every, CB_ADDSTRING, 0, (LPARAM)T(L"Täglich", L"Daily"));
    SendMessageW(g_upd_every, CB_ADDSTRING, 0, (LPARAM)T(L"Wöchentlich", L"Weekly"));
    SendMessageW(g_upd_every, CB_SETCURSEL, g_upd_first == "weekly" ? 1 : 0, 0);
    EnableWindow(g_upd_every, g_upd_first != "off");
    add(g_page, L"STATIC", last_checked().c_str(), SS_NOPREFIX, 166, y + 4, 330, 22, ID_UPD_LAST, g_font);
    y += 48;
    add(g_page, L"STATIC", L"Add-ons", SS_NOPREFIX, 24, y, 472, 22, 0, g_bold);
    y += 28;
    if (addons.empty()) {
        add(g_page, L"STATIC", T(L"Keine Add-ons installiert. Über das Tray-Symbol („Add-on hinzufügen…“) kommen welche dazu.", L"No add-ons installed. Add some from the tray icon (\u201cAdd add-on\u2026\u201d)."), SS_NOPREFIX, 24, y, 472, 44, 0, g_font);
        y += 44;
    }
    for (size_t i = 0; i < addons.size(); i++) {
        const Addon& a = addons[i];
        const Json* plug = cfg.find("plugins") ? cfg.find("plugins")->find(a.name) : nullptr;
        static const Json none = Json::object();
        const Json* def = a.manifest.find("defaults");   // ohne "defaults" gibt es nur das Kästchen
        if (!def) def = &none;
        if (!plug) continue;
        int base = ID_ADDON + 100 * (int)i;
        std::wstring title = mtext(a.manifest, "title", a.name);
        std::string sf = a.manifest.str("setup_file");   // eingerichtet? Dann gibt es diese Datei (Pfad aus der Config, sonst Standard)
        bool todo = !a.manifest.str("setup").empty() && !sf.empty() && !exists(widen(plug->str(sf, def->str(sf))));
        if (todo) title += T(L" (erst über das Tray einrichten)", L" (set up from the tray icon first)");
        bool on = plug->flag("enabled", false);
        HWND c = add(g_page, L"BUTTON", title.c_str(), WS_TABSTOP | BS_AUTOCHECKBOX, 24, y, 472, 24, base, g_font);
        SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
        if (todo) EnableWindow(c, FALSE);
        g_fields.push_back({ a.name, "enabled", title, on ? L"1" : L"0", Json::Bool, c, false, false, false, 0, 0 });
        y += 32;
        auto list = a.manifest.find("settings");
        int j = 0;
        for (size_t k = 0; list && list->type == Json::Arr && k < list->a.size() && j < 40; k++) {
            const Json& s = list->a[k];
            std::string key = s.str("key");
            const Json* dv = def->find(key);
            if (!dv || dv->type == Json::Null || dv->type == Json::Arr || dv->type == Json::Obj) continue;
            const Json* cur = plug->find(key);
            if (!cur || cur->type != dv->type) cur = dv;
            std::wstring label = mtext(s, "label", key), first = cur->type == Json::Bool ? (cur->b ? L"1" : L"0") : widen(cur->s);
            int id = base + 1 + j++;
            Field f = { a.name, key, label, first, dv->type, nullptr, false, false, false, 0, 0 };
            if (dv->type == Json::Bool) {
                f.ctl = add(g_page, L"BUTTON", label.c_str(), WS_TABSTOP | BS_AUTOCHECKBOX, 48, y, 448, 24, id, g_font);
                SendMessageW(f.ctl, BM_SETCHECK, cur->b ? BST_CHECKED : BST_UNCHECKED, 0);
                y += 32;
            } else if (dv->type == Json::Num) {
                f.decimal = dv->s.find_first_of(".eE") != std::string::npos;
                auto lim = [&](const char* n, bool& has, double& v) { auto m = s.find(n); has = m && m->type == Json::Num; if (has) v = atof(m->s.c_str()); };
                lim("min", f.has_min, f.lo);
                lim("max", f.has_max, f.hi);
                add(g_page, L"STATIC", label.c_str(), SS_NOPREFIX, 48, y + 4, 340, 22, 0, g_font);
                f.ctl = add(g_page, L"EDIT", first.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 396, y, 80, 28, id, g_font);
                y += 36;
            } else {
                bool file = f.file = s.str("type") == "file";
                add(g_page, L"STATIC", label.c_str(), SS_NOPREFIX, 48, y, 448, 22, 0, g_font);
                y += 22;
                f.ctl = add(g_page, L"EDIT", first.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 48, y, file ? 328 : 448, 28, id, g_font);
                if (file) add(g_page, L"BUTTON", T(L"Durchsuchen…", L"Browse…"), WS_TABSTOP, 384, y, 112, 28, id + 50, g_font);
                y += 36;
            }
            g_fields.push_back(f);
        }
        y += 12;
    }
    return y + 4;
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
    if (r.top < px(28)) scroll_to(scroll_pos() + r.top - px(28));
    else if (r.bottom > v.bottom - px(8)) scroll_to(scroll_pos() + r.bottom - v.bottom + px(8));
}

static LRESULT CALLBACK page_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND: return SendMessageW(g_main, m, wp, lp);
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        if (GetDlgCtrlID((HWND)lp) == ID_UPD_LAST) SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_NOTIFY: {
        const NMCUSTOMDRAW* d = (const NMCUSTOMDRAW*)lp;
        if (d->hdr.idFrom != ID_UPD_ON || d->hdr.code != NM_CUSTOMDRAW || d->dwDrawStage != CDDS_PREPAINT) break;
        draw_switch(*d);
        return CDRF_SKIPDEFAULT;
    }
    case WM_MOUSEWHEEL:
        scroll_to(scroll_pos() - GET_WHEEL_DELTA_WPARAM(wp) * px(48) / WHEEL_DELTA);
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO si = { sizeof si, SIF_ALL };
        GetScrollInfo(w, SB_VERT, &si);
        int y = si.nPos;
        switch (LOWORD(wp)) {
        case SB_LINEUP: y -= px(24); break;
        case SB_LINEDOWN: y += px(24); break;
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

// Der Ablauf, damit nichts verloren geht: prüfen (nur was geändert wurde), Firewall (ohne Sperre, netsh dauert), dann unter der Sperre
// config.json frisch lesen, nur die geänderten Werte eintragen, schreiben. Scheitert das, kommt die Firewall-Regel auf die alte Adresse zurück.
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
        if (f.kind == Json::Num && !parse_num(f, v, nums[i])) return bad_input(w, T(L"„", L"\u201c") + f.label + T(L"“: Bitte ", L"\u201d: Please enter ") + num_hint(f) + T(L" eingeben.", L"."), f.ctl);
    }
    std::string mode = upd_mode();
    bool mode_changed = mode != g_upd_first;
    any = any || mode_changed;
    auto addons = scan_addons();
    Json c;   // frisch lesen: Host und Einrichten haben seit dem Öffnen evtl. selbst geschrieben
    if (!read_config(addons, c)) return broken(w);
    if (!any) { DestroyWindow(w); return; }
    std::string old_ip = c.str("ha_ip");
    std::wstring port = std::to_wstring(c.num("port", 8766));
    bool fw = false;
    for (size_t i = 0; i < g_fields.size(); i++) {
        if (!changed[i] || !g_fields[i].addon.empty() || data_dir_custom()) continue;
        if (!set_firewall(port, value(g_fields[i]))) {   // nur bei Erfolg die neue Adresse speichern
            MessageBoxW(w, T(L"Die Firewall-Regel konnte nicht auf die neue Adresse geändert werden. Es wurde nichts gespeichert.", L"The firewall rule couldn\u2019t be changed to the new address. Nothing was saved."), APP_NAME, MB_ICONERROR);
            return;
        }
        fw = true;
    }
    int err = 0;   // 1 = Sperre nicht bekommen, 2 = Datei kaputt, 3 = Schreiben fehlgeschlagen
    if (HANDLE lk = lock_config()) {
        if (!read_config(addons, c, true)) err = 2;
        else {
            for (size_t i = 0; i < g_fields.size(); i++) {
                const Field& f = g_fields[i];
                std::wstring v = value(f);
                if (!changed[i]) continue;
                if (f.addon.empty()) { c["ha_ip"] = narrow(v); continue; }
                if (!c["plugins"].find(f.addon)) continue;
                Json& s = c["plugins"][f.addon];
                if (f.kind == Json::Bool) s[f.key] = Json(v == L"1");
                else if (f.kind == Json::Num) { Json n; n.type = Json::Num; n.s = nums[i]; s[f.key] = n; }
                else s[f.key] = Json(narrow(v));
            }
            if (mode_changed) c["update_check"] = mode;
            if (!write_file(g_cfg_path, c.dump(2))) err = 3;
        }
        unlock_config(lk);
    } else err = 1;
    if (!err) { DestroyWindow(w); return; }
    if (fw && valid_ip(widen(old_ip))) set_firewall(port, widen(old_ip));   // die Datei hat die neue Adresse nicht, die Regel auch nicht
    if (err == 2) return broken(w);
    MessageBoxW(w, err == 1 ? T(L"Die Einstellungsdatei wird gerade von einem anderen Programm geändert. Es wurde nichts gespeichert. Bitte noch einmal versuchen.",
                                      L"Another program is changing the settings file right now. Nothing was saved. Please try again.")
                            : T(L"Die Einstellungen konnten nicht gespeichert werden.", L"The settings couldn\u2019t be saved."), APP_NAME, MB_ICONERROR);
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
        if (id == IDOK) save(w);
        else if (id == IDCANCEL) DestroyWindow(w);
        else if (id == ID_OPEN) open_config();
        else if (id == ID_UPD_ON && HIWORD(wp) == BN_CLICKED) EnableWindow(g_upd_every, upd_mode() != "off");
        else if (id >= ID_ADDON && (id - ID_ADDON) % 100 >= 50 && HIWORD(wp) == BN_CLICKED) browse(id - 50);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int run_settings() {
    HANDLE once = CreateMutexW(nullptr, FALSE, (L"Local\\" APP_NAME L".Settings." + std::to_wstring(data_tag())).c_str());
    if (!once) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {   // schon offen: das vorhandene Fenster nach vorn
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, APP_NAME L".Settings", nullptr));)
            if (GetPropW(h, TAG) == (HANDLE)data_tag()) {
                if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
                SetForegroundWindow(h);
            }
        return 0;
    }
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    g_dpi = (int)GetDpiForSystem();
    g_cfg_path = data_dir() + L"\\config.json";
    auto addons = scan_addons();
    Json cfg;
    if (!read_config(addons, cfg)) { broken(nullptr); return 1; }
    g_font = make_font(14, FW_NORMAL);
    g_bold = make_font(14, FW_SEMIBOLD);
    g_big = make_font(22, FW_SEMIBOLD);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.lpszClassName = APP_NAME L".Settings";
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    WNDCLASSW pc = c;
    pc.lpfnWndProc = page_proc;
    pc.lpszClassName = PAGE_CLASS;
    pc.hIcon = nullptr;
    RegisterClassW(&pc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    g_main = CreateWindowW(c.lpszClassName, T(APP_NAME L" Einstellungen", APP_NAME L" Settings"), style, 0, 0, px(520), px(400), nullptr, nullptr, inst, nullptr);
    SetPropW(g_main, TAG, (HANDLE)data_tag());
    g_page = CreateWindowExW(WS_EX_CONTROLPARENT, PAGE_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN, 0, 0, px(520), px(300),
                             g_main, nullptr, inst, nullptr);
    int content = px(build(addons, cfg));

    // Knopfleiste unten, immer sichtbar
    const int bar = 64;
    HWND line = add(g_main, L"STATIC", L"", SS_ETCHEDHORZ, 0, 0, 0, 0, 0, g_font);   // Trennlinie, Größe unten
    HWND open = add(g_main, L"BUTTON", T(L"Datei öffnen", L"Open file"), WS_TABSTOP, 24, 0, 130, 32, ID_OPEN, g_font);
    HWND ok = add(g_main, L"BUTTON", T(L"Speichern", L"Save"), WS_TABSTOP | BS_DEFPUSHBUTTON, 256, 0, 120, 32, IDOK, g_font);
    HWND cancel = add(g_main, L"BUTTON", T(L"Abbrechen", L"Cancel"), WS_TABSTOP, 384, 0, 112, 32, IDCANCEL, g_font);

    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT r = { 0, 0, px(520), content + px(bar) };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, g_dpi);
    int nc_h = r.bottom - r.top - content - px(bar), nc_w = r.right - r.left - px(520);
    int view = std::min<int>(content, work.bottom - work.top - nc_h - px(bar));
    bool scrolls = view < content;
    int cw = px(520) + (scrolls ? GetSystemMetricsForDpi(SM_CXVSCROLL, g_dpi) : 0), ch = view + px(bar);
    int fw = cw + nc_w, fh = ch + nc_h;
    SetWindowPos(g_main, nullptr, work.left + (work.right - work.left - fw) / 2, work.top + (work.bottom - work.top - fh) / 2, fw, fh, SWP_NOZORDER);
    SetWindowPos(g_page, nullptr, 0, 0, cw, view, SWP_NOZORDER);
    SetWindowPos(line, nullptr, 0, view, cw, 2, SWP_NOZORDER);
    for (HWND b : { open, ok, cancel }) {
        RECT br;
        GetWindowRect(b, &br);
        MapWindowPoints(nullptr, g_main, (POINT*)&br, 2);
        SetWindowPos(b, nullptr, br.left, view + px(16), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    SCROLLINFO si = { sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS, 0, content - 1, (UINT)view, 0 };
    SetScrollInfo(g_page, SB_VERT, &si, TRUE);

    ShowWindow(g_main, SW_SHOWNORMAL);
    SetForegroundWindow(g_main);
    SetFocus(g_fields[0].ctl);
    HWND last = nullptr;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        bool key = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
        if (!IsDialogMessage(g_main, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
        HWND f = GetFocus();
        if (f != last) { last = f; if (key) reveal(f); }
    }
    CloseHandle(once);
    return 0;
}
