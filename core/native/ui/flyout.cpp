#define NOMINMAX
#include "control.h"
#include "flyout.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>

namespace ui {
namespace {

const wchar_t CLASS_NAME[] = L"Poltergeist.Menu";

struct Pane {   // Hauptmenü oder Untermenü
    HWND w = nullptr;
    const std::vector<Item>* items = nullptr;
    const Menu* head = nullptr;   // nur das Hauptmenü hat den Kopf
    std::vector<HWND> rows;       // je Eintrag die Schaltfläche, bei Trennlinien nullptr
    std::vector<int> tops;        // je Eintrag die Oberkante im Inhalt
    int content = 0, scroll = 0;
    bool rounded = false;         // Windows 11: Ecken, Schatten und Rand kommen von DWM
};

struct Session {
    Theme t;
    int dpi = 96, result = 0;
    bool done = false, away = false;   // away: geschlossen, weil woandershin geklickt oder gewechselt wurde
    RECT work = {};
    Pane main, sub;
    HWND sub_row = nullptr, hover = nullptr;
    int s(int v) const { return MulDiv(v, dpi, 96); }
};
Session* g = nullptr;

void finish(int result, bool away = false) {
    if (g->done) return;
    g->done = true;
    g->away = away;
    g->result = result;
    PostMessageW(g->main.w, WM_NULL, 0, 0);   // weckt die Schleife, auch wenn der Anlass keine Nachricht aus der Warteschlange war
}

int index_of(const Pane& p, HWND row) {
    for (size_t i = 0; i < p.rows.size(); i++)
        if (row && p.rows[i] == row) return (int)i;
    return -1;
}

void paint_pane(const Pane& p, HDC dc) {
    RECT rc;
    GetClientRect(p.w, &rc);
    const Theme& t = g->t;
    Canvas cv(rc.right, rc.bottom, g->dpi);
    cv.fill(t.menu);
    if (p.head) {
        int top = g->s(sz::MENU_PAD) - p.scroll, left = g->s(sz::MENU_PAD + sz::PAD), right = rc.right - left, mid = top + g->s(sz::HEAD) / 2;
        int d = g->s(sz::DOT);
        cv.shape({ left, mid - d / 2, left + d, mid - d / 2 + d }, d / 2, p.head->running ? t.dot : t.grey);
        RECT line = { left + d + g->s(sz::DOT_GAP), top, right, top + g->s(sz::HEAD) };
        cv.text(BOLD, t.text, p.head->status.c_str(), line);
        cv.text(SMALL, t.grey, p.head->version.c_str(), line, DT_RIGHT);
    }
    for (size_t i = 0; i < p.items->size(); i++) {
        if (!(*p.items)[i].separator) continue;
        int y = p.tops[i] - p.scroll + g->s(sz::SEPARATOR) / 2;
        cv.shape({ g->s(sz::SEPARATOR_INSET), y, rc.right - g->s(sz::SEPARATOR_INSET), y + g->s(sz::BORDER) }, 0, t.line);
    }
    if (!p.rounded) cv.shape(rc, 0, t.line, g->s(sz::BORDER));
    cv.copy_to(dc);
}

void paint_row(const Pane& p, const NMCUSTOMDRAW& d) {
    int i = index_of(p, d.hdr.hwndFrom);
    if (i < 0) return;
    const Item& item = (*p.items)[i];
    MenuRow row;
    GetClientRect(d.hdr.hwndFrom, &row.r);
    row.icon = item.icon;
    row.text = item.text;
    row.right = item.right;
    row.submenu = !item.sub.empty();
    row.muted = item.muted;
    row.state = native_state(d);
    if (item.muted) row.state &= ~DISABLED;   // Add-on ohne Aktion: grau wie im Entwurf, nicht "aus"
    if (d.hdr.hwndFrom == g->sub_row) row.state |= HOVER;
    Canvas cv(row.r.right, row.r.bottom, g->dpi);
    cv.fill(g->t.menu);
    row.paint(cv, g->t);
    cv.copy_to(d.hdc);
}

void scroll_to(Pane& p, int y) {
    RECT rc;
    GetClientRect(p.w, &rc);
    y = std::max(0, std::min<int>(y, p.content - rc.bottom));
    if (y == p.scroll) return;
    ScrollWindowEx(p.w, 0, p.scroll - y, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN);
    p.scroll = y;
    RedrawWindow(p.w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void focus_row(Pane& p, HWND row) {
    int i = index_of(p, row);
    if (i < 0) return;
    RECT rc;
    GetClientRect(p.w, &rc);
    int top = p.tops[i], bottom = top + g->s(sz::ROW), pad = g->s(sz::MENU_PAD);
    if (top - pad < p.scroll) scroll_to(p, i ? top - pad : 0);
    else if (bottom + pad > p.scroll + rc.bottom) scroll_to(p, bottom + pad - rc.bottom);
    SetFocus(row);
}

void close_sub() {
    if (!g->sub.w) return;
    HWND w = g->sub.w, row = g->sub_row;
    g->sub.w = g->sub_row = nullptr;   // zuerst: die Fokuswechsel beim Zerstören gelten nicht als "daneben geklickt"
    SetActiveWindow(g->main.w);
    DestroyWindow(w);
    g->sub = Pane();
    InvalidateRect(row, nullptr, FALSE);
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp);

// Fenster anlegen (noch unsichtbar), Zeilen erzeugen, Größe bestimmen
SIZE build(Pane& p, HWND owner, POINT at, int min_width) {
    p.w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, CLASS_NAME, p.head ? p.head->status.c_str() : L"", WS_POPUP | WS_CLIPCHILDREN,
                          at.x, at.y, 0, 0, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (p.head) g->dpi = GetDpiForWindow(p.w);   // die Skalierung des Bildschirms, auf dem das Fenster liegt
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    p.rounded = SUCCEEDED(DwmSetWindowAttribute(p.w, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner));
    COLORREF border = RGB(g->t.line.r, g->t.line.g, g->t.line.b);
    DwmSetWindowAttribute(p.w, DWMWA_BORDER_COLOR, &border, sizeof border);

    int width = g->s(min_width);
    {
        Canvas cv(1, 1, g->dpi);
        for (const Item& item : *p.items) {
            if (item.separator) continue;
            int need = g->s(2 * sz::MENU_PAD + 2 * sz::PAD + sz::ICON + sz::GAP) + cv.text_width(TEXT, item.text.c_str());
            if (!item.right.empty()) need += g->s(sz::GAP) + cv.text_width(SMALL, item.right.c_str());
            if (!item.sub.empty()) need += g->s(sz::GAP + sz::CHEVRON);
            width = std::max(width, need);
        }
    }
    int y = g->s(sz::MENU_PAD) + (p.head ? g->s(sz::HEAD) : 0), inset = g->s(sz::MENU_PAD - sz::FOCUS_GAP);
    for (const Item& item : *p.items) {
        p.tops.push_back(y);
        if (item.separator) {
            p.rows.push_back(nullptr);
            y += g->s(sz::SEPARATOR);
            continue;
        }
        std::wstring name = item.right.empty() ? item.text : item.text + L": " + item.right;   // das liest die Vorlesefunktion
        DWORD style = WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | (item.enabled ? WS_TABSTOP : WS_DISABLED);
        p.rows.push_back(CreateWindowExW(0, L"BUTTON", name.c_str(), style, inset, y, width - 2 * inset, g->s(sz::ROW),
                                         p.w, (HMENU)(INT_PTR)item.id, nullptr, nullptr));
        y += g->s(sz::ROW);
    }
    p.content = y + g->s(sz::MENU_PAD);
    SetWindowLongPtrW(p.w, GWLP_USERDATA, (LONG_PTR)&p);
    SendMessageW(p.w, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);   // Rahmen erst bei Tastenbedienung
    return { width, std::min<LONG>(p.content, g->work.bottom - g->work.top) };
}

// Neben dem Ankerpunkt: rechts davon, sonst links (other_x); immer innerhalb des Arbeitsbereichs
void show(Pane& p, SIZE size, int x, int other_x, int y, int other_y, UINT how) {
    if (x + size.cx > g->work.right) x = other_x - size.cx;
    if (y + size.cy > g->work.bottom) y = other_y - size.cy;
    x = std::max<int>(g->work.left, std::min<int>(x, g->work.right - size.cx));
    y = std::max<int>(g->work.top, std::min<int>(y, g->work.bottom - size.cy));
    SetWindowPos(p.w, HWND_TOPMOST, x, y, size.cx, size.cy, how | SWP_SHOWWINDOW);
}

void open_sub(HWND row, bool keyboard) {
    int i = index_of(g->main, row);
    if (i < 0 || (*g->main.items)[i].sub.empty()) return;
    if (g->sub_row != row) {
        close_sub();
        g->sub.items = &(*g->main.items)[i].sub;
        g->sub_row = row;
        RECT m, r;
        GetWindowRect(g->main.w, &m);
        GetWindowRect(row, &r);
        SIZE size = build(g->sub, g->main.w, { m.left, m.top }, sz::SUB_W);
        int y = r.top - g->s(sz::MENU_PAD);
        show(g->sub, size, m.right, m.left, y, g->work.bottom, SWP_NOACTIVATE);
        InvalidateRect(row, nullptr, FALSE);
    }
    if (keyboard) {
        SetActiveWindow(g->sub.w);
        SendMessageW(g->sub.w, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        focus_row(g->sub, GetNextDlgTabItem(g->sub.w, nullptr, FALSE));
    }
}

void choose(Pane& p, HWND row, bool keyboard) {
    int i = index_of(p, row);
    if (i < 0) return;
    const Item& item = (*p.items)[i];
    if (!item.sub.empty()) open_sub(row, keyboard);
    else if (item.enabled) finish(item.id);
}

void key(Pane& p, WPARAM vk, bool repeat) {
    HWND focus = GetFocus(), row = index_of(p, focus) >= 0 ? focus : nullptr;
    auto back = [] { HWND parent = g->sub_row; close_sub(); focus_row(g->main, parent); };
    SendMessageW(p.w, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
    bool up = vk == VK_UP || (vk == VK_TAB && GetKeyState(VK_SHIFT) < 0);
    switch (vk) {
    case VK_UP:
    case VK_DOWN:
    case VK_TAB:
    case VK_HOME:
    case VK_END: {
        if (&p == &g->main) close_sub();
        bool ends = vk == VK_HOME || vk == VK_END;
        HWND next = nullptr;
        if (row && !ends) next = GetNextDlgTabItem(p.w, row, up);
        else   // noch nichts gewählt: erster bzw. letzter Eintrag
            for (HWND h : p.rows)
                if (h && IsWindowEnabled(h)) {
                    next = h;
                    if (!up && vk != VK_END) break;
                }
        focus_row(p, next);
        break;
    }
    case VK_RETURN:
    case VK_SPACE:
        if (!repeat && row) choose(p, row, true);   // eine gehaltene Taste (Öffnen per Tastatur) wählt nichts
        break;
    case VK_RIGHT:
        if (row && &p == &g->main) open_sub(row, true);
        break;
    case VK_LEFT:
        if (&p == &g->sub) back();
        break;
    case VK_ESCAPE:
        if (g->sub.w) back();
        else finish(0);
        break;
    case VK_MENU:
    case VK_F10:
        finish(0);
        break;
    }
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    Pane* p = (Pane*)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (!p || !g) return DefWindowProcW(w, m, wp, lp);
    bool ours = w == g->main.w || w == g->sub.w;
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        paint_pane(*p, BeginPaint(w, &ps));
        EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_pane(*p, (HDC)wp); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NOTIFY: {
        auto h = (NMHDR*)lp;
        if (h->code == NM_CUSTOMDRAW) {
            auto d = (NMCUSTOMDRAW*)lp;
            // Schaltflächen melden zuerst "vor dem Löschen": dort gleich alles zeichnen (SKIPDEFAULT unterdrückt das Weitere)
            if (d->dwDrawStage == CDDS_PREERASE || d->dwDrawStage == CDDS_PREPAINT) paint_row(*p, *d);
            return CDRF_SKIPDEFAULT;
        }
        if (h->code == BCN_HOTITEMCHANGE && (((NMBCHOTITEM*)lp)->dwFlags & HICF_ENTERING)) {   // Maus auf einer Zeile
            if (p == &g->sub) KillTimer(g->main.w, 1);
            else {
                g->hover = h->hwndFrom;
                UINT delay = 400;
                SystemParametersInfoW(SPI_GETMENUSHOWDELAY, 0, &delay, 0);
                SetTimer(w, 1, delay, nullptr);
            }
        }
        return 0;
    }
    case WM_TIMER:   // Maus ruht: Untermenü öffnen bzw. schließen
        KillTimer(w, wp);
        if (g->hover == g->sub_row) return 0;
        close_sub();
        open_sub(g->hover, false);
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED && lp) choose(*p, (HWND)lp, false);
        return 0;
    case WM_MOUSEWHEEL:
        if (p == &g->main) close_sub();   // im Untermenü nicht: das würde genau dieses Fenster zerstören und *p leeren
        scroll_to(*p, p->scroll - GET_WHEEL_DELTA_WPARAM(wp) * g->s(sz::ROW) / WHEEL_DELTA);
        return 0;
    case WM_ACTIVATE: {   // Fokus geht woandershin (Klick daneben, Alt+Tab, Windows-Taste)
        HWND other = (HWND)lp;
        if (ours && LOWORD(wp) == WA_INACTIVE && (!other || (other != g->main.w && other != g->sub.w))) finish(0, true);
        break;
    }
    case WM_ACTIVATEAPP:
        if (ours && !wp) finish(0, true);
        break;
    case WM_DISPLAYCHANGE:
    case WM_CLOSE:
        finish(0);
        return 0;
    case WM_DESTROY:   // auch wenn das Tray selbst endet
        if (w == g->main.w) finish(0);
        break;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}   // namespace

bool flyout_open(bool close) {
    if (!g) return false;
    if (close) finish(0);
    else SetForegroundWindow(g->sub.w ? g->sub.w : g->main.w);
    return true;
}

int flyout(HWND owner, const Menu& menu, bool dark, bool& away, const POINT* at, const RECT* work) {
    // nur dieses Fenster rechnet je Bildschirm, der übrige Prozess bleibt bei der System-Skalierung
    DPI_AWARENESS_CONTEXT before = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = CLASS_NAME;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&c);

    Session session;
    session.t = theme(dark);
    POINT p;
    if (at) p = *at;
    else GetCursorPos(&p);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    session.work = work ? *work : mi.rcWork;
    session.main.items = &menu.items;
    session.main.head = &menu;
    g = &session;

    // Das Fenster zuerst im Arbeitsbereich anlegen, damit es die Skalierung dieses Bildschirms bekommt
    POINT inside = { std::max(session.work.left, std::min(p.x, session.work.right - 1)), std::max(session.work.top, std::min(p.y, session.work.bottom - 1)) };
    SIZE size = build(session.main, owner, inside, sz::MENU_W);
    show(session.main, size, p.x, p.x, p.y, p.y, 0);
    SetForegroundWindow(session.main.w);
    SetFocus(session.main.w);

    MSG m;
    while (!session.done) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) {
            PostQuitMessage((int)m.wParam);   // gehört der äußeren Schleife
            break;
        }
        Pane* pane = nullptr;
        if (session.sub.w && (m.hwnd == session.sub.w || IsChild(session.sub.w, m.hwnd))) pane = &session.sub;
        else if (m.hwnd == session.main.w || IsChild(session.main.w, m.hwnd)) pane = &session.main;
        if (pane && (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN)) key(*pane, m.wParam, (m.lParam & (1 << 30)) != 0);
        else {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    away = session.away;
    close_sub();
    DestroyWindow(session.main.w);
    g = nullptr;
    UnregisterClassW(CLASS_NAME, c.hInstance);
    release_fonts();
    SetThreadDpiAwarenessContext(before);
    return session.result;
}

}   // namespace ui
