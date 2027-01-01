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
UINT_PTR data_tag();                               // je Datenordner ein Wert (Einzelstart von Fenster und Tray, auch mit --data)
bool data_dir_custom();                           // wurde --data angegeben (Entwicklung/Test)?
bool lang_de();                                   // Sprache der Oberfläche: Windows-Anzeigesprache des Benutzers, Deutsch (jede Region) oder sonst Englisch; mit --data erzwingt POLTERGEIST_LANG=de|en
inline bool quiet() { return data_dir_custom() && GetEnvironmentVariableW(L"POLTERGEIST_QUIET", nullptr, 0); }   // Tests: Übergabe-Fehler ohne Meldung (und ohne Ton)
inline const wchar_t* T(const wchar_t* de, const wchar_t* en) { return lang_de() ? de : en; }
std::wstring mtext(const Json& manifest, const char* key, const std::string& fallback = "");   // Text aus einem Manifest: "<key>_en" auf Englisch (fehlt es, gilt "<key>")
bool read_file(const std::wstring& path, std::string& out);   // höchstens 1 MB; größere Dateien: false (ERROR_FILE_TOO_LARGE), nie abgeschnitten
bool write_file(const std::wstring& path, const std::string& text);   // erst Nebendatei, dann ersetzen
HANDLE lock_config(DWORD wait_ms = 5000);         // config.lock im Datenordner: nur einer ändert config.json (lesen, ändern, schreiben); nullptr = nicht bekommen
void unlock_config(HANDLE h);                     // nie festhalten, während netsh oder das Fenster eines Add-ons läuft
void log_to(const std::wstring& path);
void log(const std::string& msg);

struct Addon { std::string name; std::wstring dir; Json manifest; };
std::wstring addons_dir();                        // <Programmordner>\addons (dort dürfen nur Administratoren schreiben)
std::vector<Addon> scan_addons();

// process.cpp
using Vars = std::vector<std::pair<std::string, std::string>>;   // zusätzliche Umgebungsvariablen
struct Reply { int code = 500; Json body; };
struct Process { std::wstring name; DWORD pid; };
std::vector<Process> processes();                 // Momentaufnahme aller laufenden Programme
Reply run_system(const Addon& a, const std::string& action, const Vars& vars, DWORD timeout_ms);
int run_user(const Addon& a, const std::string& action, const Vars& vars);   // Exit-Code, -1 = nicht gestartet
int run_setup(const Addon& a, const Vars& vars);   // "<exe> setup" mit eigenem Fenster -> Exit-Code, -1 = nicht gestartet
int run_hidden(std::wstring cmd);                 // Windows-Werkzeug ohne Fenster -> Exit-Code, -1 = nicht gestartet
bool unpack_zip(const std::wstring& zip, const std::wstring& target);

// notify.cpp: Meldungen an Home Assistant (Webhook)
Reply notify_subscribe(const std::string& ip, const Json& body);   // POST /subscribe (Token ist geprüft): 200, 400 bei ungültigen Feldern
std::string notify_push(const std::string& ip);   // für /status: erste 16 Hex von sha256(Kennung), "" ohne Anmeldung oder für eine andere Anfrage-IP
bool notify_when_ended(DWORD pid);                // "changed" melden, sobald dieses Programm endet (mehrfach aufrufen schadet nicht); true = bisher nicht beobachtet
void notify_start();                              // Abo laden, Ereignisse von Windows abonnieren, "changed" melden (Host gestartet)
std::string sha256(const std::string& s);         // host.cpp: Hex

// update.cpp: Auto-Updates (Installation nur auf Klick)
int run_update_check();                           // --update-check: Hilfsprozess, fragt die Releases ab (nur er lädt WinHTTP)
int run_update_apply(const std::wstring& dir, DWORD host_pid, unsigned long long host_start);   // --update-apply ORDNER PID STARTZEIT: Hilfsprozess als SYSTEM, tauscht aus, rollt zurück
int run_selftest();                               // --selftest: die neue exe prüft sich selbst (vor dem Austausch), 0 = in Ordnung
void update_start();                              // Host: Ereignisse und Zeitplan
HANDLE make_event(const wchar_t* base, bool strict);   // Ereignis "Global\Poltergeist.<base>", das angemeldete Benutzer nur setzen dürfen; nullptr = nicht nutzbar
Json update_info();                               // {"installed","latest","available","notes_url",...} für /status und /info
Reply update_install(const std::string& ip, bool via_event);   // POST /update/install: 202, 404 no_update, 409 busy, 429
const char* version_marker();
bool actions_running();                           // host.cpp: läuft gerade eine Aktion?
bool update_installing();                         // update.cpp: läuft eine Installation (Download bis Austausch)? Dann starten weder Aktionen noch status_command

// changes.cpp: Ändern mit Adminrechten (Übergabe über die Befehlszeile, alles wird neu geprüft)
void plugins_to_addons(Json& cfg);                  // Config von vor 1.0: "plugins" heißt jetzt "addons" (bei beiden gewinnt "addons", "aus" gilt aus beiden)
enum Apply { APPLY_OK, APPLY_INVALID, APPLY_BROKEN, APPLY_FIREWALL, APPLY_BUSY, APPLY_WRITE };
Apply apply_changes(const Json& changes);          // {"ha_ip", "update_check", "addons": {name: {feld: wert}}}
bool parse_number(const std::wstring& in, bool decimal, const double* lo, const double* hi, std::string& out);
bool needs_setup(const Addon& a, const Json* plug);   // Add-on mit "setup_file", die noch fehlt
void publish_view();                               // public\settings.json: die nicht geheimen Werte für Fenster ohne Adminrechte
int run_elevated(HWND w, const std::wstring& args);   // diese exe mit Adminrechten starten und warten; -1 = abgelehnt
std::string sha256_file(HANDLE h, HANDLE copy = nullptr);
int add_files(const std::vector<std::wstring>& hash_and_path);   // --add-files

// host.cpp, tray.cpp, setup.cpp, settings.cpp
int run_host();
bool read_config(const std::vector<Addon>& addons, Json& out, bool locked = false);   // config.json lesen, Standardwerte ergänzen (und speichern, wenn die Sperre frei ist; locked: Aufrufer hält sie); false = kaputt
int setup_addon(const std::string& name);
int run_tray(bool dev, bool open = false);   // open: aus dem Startmenü, startet bei Bedarf auch den Host
bool host_running();
std::wstring install_dir();
int run_setup_window();
int run_settings(const std::string& setup_info = "");   // setup_info: kleines Fenster "ist eingerichtet" für dieses Add-on
int run_apply(const std::wstring& hex);            // --apply (Adminrechte)
void run_open_config();                            // --open-config (Adminrechte)
bool valid_ip(const std::wstring& s);
bool set_firewall(const std::wstring& port, const std::wstring& ip);   // Regel nur für diese Adresse; bei Fehler bleibt die alte
int install(std::wstring ha_ip);                  // "-": Adresse aus der Config
int uninstall();
int stop_app();                                   // --stop (Adminrechte): Aufgabe, Host, Add-ons und Tray beenden
int start_app();                                  // --start (Adminrechte): Aufgabe starten
int add_addons_dialog();
int copy_secret(const std::string& key);
