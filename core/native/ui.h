// Kleine Helfer für die Fenster von Setup und Einstellungen (nur Win32, keine eigene Bibliothek).
#pragma once
#include "app.h"
#include "ui/theme.h"

inline int g_dpi = 96;   // vor dem ersten Fenster setzen: GetDpiForSystem()
inline int px(int v) { return MulDiv(v, g_dpi, 96); }

inline HFONT make_font(int size, int weight) {
    return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

// Steuerelement in Pixeln bei 96 dpi anlegen (wird auf den Bildschirm umgerechnet)
inline HWND add(HWND w, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int cx, int cy, int id, HFONT font) {
    HWND h = CreateWindowExW(wcscmp(cls, L"EDIT") ? 0 : WS_EX_CLIENTEDGE, cls, text, WS_CHILD | WS_VISIBLE | style,
                             px(x), px(y), px(cx), px(cy), w, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}

// Eingabe der HA-Adresse: in Setup und Einstellungen gleich
inline const wchar_t* ip_label() { return T(L"Lokale IP-Adresse von Home Assistant (keine URL):", L"Local IP address of Home Assistant (not a URL):"); }
inline const wchar_t* ip_cue() { return T(L"z. B. 192.168.1.10", L"e.g. 192.168.1.10"); }
inline const wchar_t* ip_error() {
    return T(L"Bitte die lokale IP-Adresse von Home Assistant eingeben, zum Beispiel 192.168.1.10.\n\n"
             L"Keine URL: Nur dieses Gerät im Heimnetz darf danach Befehle an den PC schicken.",
             L"Please enter the local IP address of Home Assistant, for example 192.168.1.10.\n\n"
             L"Not a URL: Only this device on your home network will be allowed to send commands to the PC.");
}

// Symbol eines Add-ons nach seinem Ordnernamen (nur Zierde; unbekannte bekommen ein allgemeines)
inline const wchar_t* addon_icon(const std::string& name) {
    if (name == "unlock") return ui::sym::UNLOCK;
    if (name == "power") return ui::sym::POWER;
    if (name == "powerplan") return ui::sym::ENERGY;
    if (name == "gw2") return ui::sym::GAME;
    return ui::sym::ADDON;
}

// Hell oder dunkel nach der Windows-Einstellung für Apps (POLTERGEIST_THEME erzwingt es, nur mit --data)
inline bool dark_mode() {
    wchar_t v[8] = L"";
    if (data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_THEME", v, 8)) return !wcscmp(v, L"dark");
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    return !light;
}
