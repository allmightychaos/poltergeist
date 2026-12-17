// unlock.exe setup: Fenster zum Hinterlegen der PIN, gestartet vom Kern mit Adminrechten (Tray -> "PIN hinterlegen…").
// Die PIN landet nur DPAPI-verschlüsselt in SET_PIN_FILE, lesbar für SYSTEM und Administratoren.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dpapi.h>
#include <sddl.h>
#include <cstring>
#include <string>
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static HWND g_pin, g_again, g_hint;
static int g_dpi = 96, g_result = 1;
static int px(int v) { return MulDiv(v, g_dpi, 96); }

// Sprache: Windows-Anzeigesprache des Benutzers (Deutsch, jede Region; sonst Englisch). Zum Testen erzwingt POLTERGEIST_LANG=de|en die Sprache,
// aber nur, wenn die PIN-Datei nicht im echten Datenordner (ProgramData\Poltergeist) liegt.
static const wchar_t* T(const wchar_t* de, const wchar_t* en) {
    static int german = -1;
    if (german < 0) {
        wchar_t lang[8] = L"", file[512] = L"", data[512] = L"";
        bool test = GetEnvironmentVariableW(L"POLTERGEIST_LANG", lang, 8) && (!wcscmp(lang, L"de") || !wcscmp(lang, L"en"));
        DWORD n = GetEnvironmentVariableW(L"SET_PIN_FILE", file, 512), d = GetEnvironmentVariableW(L"ProgramData", data, 512);
        if (test && d && d < 480 && n && n < 512 && wcslen(file) > wcslen(data) + 12 && !_wcsnicmp(file, data, wcslen(data)) && !_wcsnicmp(file + wcslen(data), L"\\Poltergeist\\", 13)) test = false;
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

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) submit(w);
        if (LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        if ((HWND)lp == g_hint) SetTextColor((HDC)wp, RGB(196, 43, 28));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int pin_dialog() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    g_dpi = (int)GetDpiForSystem();
    WNDCLASSW c = {};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"Poltergeist.Pin";
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&c);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT r = { 0, 0, px(408), px(244) };
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_TOPMOST, g_dpi);
    int cx = r.right - r.left, cy = r.bottom - r.top;
    HWND w = CreateWindowExW(WS_EX_TOPMOST, c.lpszClassName, T(L"Windows-PIN hinterlegen", L"Set Windows Hello PIN"), style, (GetSystemMetrics(SM_CXSCREEN) - cx) / 2,
                             (GetSystemMetrics(SM_CYSCREEN) - cy) / 2, cx, cy, nullptr, nullptr, c.hInstance, nullptr);
    if (!w) return 1;
    HFONT font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD s, int x, int y, int dx, int dy, int id) {
        HWND h = CreateWindowExW(wcscmp(cls, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, cls, text, WS_CHILD | WS_VISIBLE | s,
                                 px(x), px(y), px(dx), px(dy), w, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
        return h;
    };
    const DWORD field = WS_TABSTOP | ES_PASSWORD | ES_NUMBER | ES_AUTOHSCROLL;
    add(L"STATIC", T(L"Mit dieser PIN entsperrt sich der PC auf Befehl. Sie wird verschlüsselt gespeichert und verlässt den PC nicht.", L"The PC uses this PIN to unlock itself on command. It is stored encrypted and never leaves the PC."), 0, 24, 16, 360, 44, 0);
    add(L"STATIC", T(L"Windows-PIN:", L"Windows Hello PIN:"), 0, 24, 74, 120, 22, 0);
    g_pin = add(L"EDIT", L"", field, 150, 70, 160, 28, 100);
    add(L"STATIC", T(L"Wiederholen:", L"Repeat:"), 0, 24, 110, 120, 22, 0);
    g_again = add(L"EDIT", L"", field, 150, 106, 160, 28, 101);
    g_hint = add(L"STATIC", L"", 0, 24, 148, 360, 22, 102);
    for (HWND e : { g_pin, g_again }) SendMessageW(e, EM_SETLIMITTEXT, 12, 0);
    add(L"BUTTON", T(L"Speichern", L"Save"), WS_TABSTOP | BS_DEFPUSHBUTTON, 144, 192, 120, 32, IDOK);
    add(L"BUTTON", T(L"Abbrechen", L"Cancel"), WS_TABSTOP, 272, 192, 112, 32, IDCANCEL);
    ShowWindow(w, SW_SHOWNORMAL);
    SetForegroundWindow(w);
    SetFocus(g_pin);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return g_result;
}
