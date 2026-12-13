// Gemeinsames für Host, Add-on-Prozesse und Tray.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include "json.h"
#include "version.h"

#define APP_NAME L"Poltergeist"

// util.cpp
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
std::wstring exe_path();
std::wstring exe_dir();
std::wstring data_dir();                          // C:\ProgramData\Poltergeist, beim Testen per --data
void set_data_dir(const std::wstring& dir);
bool read_file(const std::wstring& path, std::string& out);
bool write_file(const std::wstring& path, const std::string& text);   // erst Nebendatei, dann ersetzen
void log_to(const std::wstring& path);
void log(const std::string& msg);

struct Addon { std::string name; std::wstring dir; Json manifest; };
std::wstring addons_dir();                        // <Programmordner>\addons (dort dürfen nur Administratoren schreiben)
std::vector<Addon> scan_addons();

// process.cpp
using Vars = std::vector<std::pair<std::string, std::string>>;   // zusätzliche Umgebungsvariablen
struct Reply { int code = 500; Json body; };
bool process_running(const std::wstring& exe);
Reply run_system(const Addon& a, const std::string& action, const Vars& vars, DWORD timeout_ms);
int run_user(const Addon& a, const std::string& action, const Vars& vars);   // Exit-Code, -1 = nicht gestartet
int run_setup(const Addon& a, const Vars& vars);   // "<exe> setup" mit eigenem Fenster -> Exit-Code, -1 = nicht gestartet
int run_hidden(std::wstring cmd);                 // Windows-Werkzeug ohne Fenster -> Exit-Code, -1 = nicht gestartet
bool unpack_zip(const std::wstring& zip, const std::wstring& target);

// host.cpp, tray.cpp, setup.cpp
int run_host();
int setup_addon(const std::string& name);
int run_tray(bool dev);
bool host_running();
std::wstring install_dir();
int run_setup_window();
int install(const std::wstring& ha_ip);
int uninstall();
int add_addons_dialog();
int copy_secret(const std::string& key);
