// RRTurbo.exe — start Total War: ROME REMASTERED with rtwturbo.dll (portable; no Python).
//
// 1. If the game is already running: load the DLL into it and exit.
// 2. Otherwise start the game through Steam (steam://rungameid/885970, as Steam's Play button) and wait for it. The
//    old start=direct (the game exe started with SteamAppId set, skipping CA's launcher) was taken out 29 Oct 2026
//    (user: "that would be illegal for us to ship"); a start= line in an old ini is ignored.
// 3. As soon as the game process is up, load rtwturbo.dll from this folder into it (the DLL waits by
//    itself until the game has loaded its settings, and refuses to change anything on a different
//    game build).
// 4. crash_reporter=on (default, [launcher] in rtwturbo.ini): before the game starts, the crash reporter built into
//    this exe (crashreport.inc, 8 Dec 2026; it replaced the RIS Crash Reporter exe) is started as a hidden child,
//    "RRTurbo.exe --crash-report", unless one is already running. It waits for the game by itself and reports on
//    exit; its settings and tester name are crash_reporter.ini in the Turbo folder. The window
//    asks once, at the first start, whether diagnostics may be sent (settings_view.inc ask_diagnostics, 3 Nov 2026):
//    the answer sets crash_reporter=on|off and diagnostics_asked=yes in rtwturbo_local.ini, which wins (launcher_key).
// 5. Profiles: the same exe ships twice. "RRTurbo.exe" = everything as in rtwturbo.ini. A copy whose name contains
//    "speed" ("RRTurbo Speed.exe"), or any copy started with --speed, = speed-ups only: before loading the DLL it
//    creates the event Local\RRTurbo.speed.<game pid>, and the DLL then switches every fix and AI/naval change off.
//    A name containing "speedo" ("Speedo.exe", make_zip.py --speedo) is that same mode under the name Speedo
//    (console title and messages).
// 6. Game switches: before starting the game, Feral's "extra command line" setting gets the logging switches the RIS
//    team needs to read a test (see ensure_switches) - or has them taken out with game_logging=off - and -nm (skip
//    the intro movies) is added or taken out as skip_intro_movies=on|off ([launcher] in rtwturbo.ini) says. The
//    tester's other switches stay.
// 7. ai_watch=on (default, [launcher]): AIWatch\AIWatch.exe is started hidden once the game is up (read-only; see
//    start_aiwatch). Output: "AI watch\" next to this exe.
// 8. Settings window (29 Oct 2026, settings_ui.inc): before any of the above, a window lists every setting of
//    rtwturbo_settings.tsv (made by guide/make_settings_list.py) for switching features on and off - the player's own
//    rtwturbo.ini, or a mod's rtwturbo_mod.ini for modders - then PLAY carries on with 1.-7. in a console as before.
//    [launcher] window=off starts the game at once (Shift held: the window anyway); --play never shows it, --settings
//    always; no list next to the exe (a test copy) = no window. The exe is a window program now: the start messages go to
//    the console or pipe it was started from, else to a console window of its own (open_console).
// 9. Session view (29 Oct 2026): PLAY in the window no longer closes it - the start below (launch) runs on a thread and
//    reports its steps to the window, and the RIS Crash Reporter runs hidden (--non-interactive, its output into a file
//    the window reads) instead of in a console of its own; the window shows it watching, then the report sent. The
//    tester's RIS Discord name is entered in the window (the reporter's own crash_reporter.ini). Without the window
//    (--play, window=off) everything prints to the console as before.
// 10. One file (29 Oct 2026, pack.inc): the zip's exe carries every file of the package and unpacks them to
//    %LOCALAPPDATA%\RRTurbo (Speedo: ...\Speedo); that folder is then `dir` for everything below. --uninstall (or
//    Uninstall in the window) removes it and the exe.
// Personal tooling: loading a DLL into a game is what anti-virus watches for; see README.txt.
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include "../shared/l10n.h"   // translations (28 Nov 2026): TR / TRF, lang\<code>\*.txt
#include "../shared/genuine.h"
#include "../shared/crashcause.h"
#include <cctype>
#include <iterator>
#include <cstdarg>
#include <cstdio>
#include <cwctype>
#include <string>
#include <vector>

static const wchar_t* EXE_NAME = L"Total War ROME REMASTERED.exe";

#include <intrin.h>
// (Dec 2026, source-available launcher: the launcher has no anti-debug code; it is meant to be read and stepped
// through. rtwturbo.dll keeps its own guard, turbo/dll/guard.cpp.)

// the game's pid, 0 = not running, DWORD(-1) = the check itself failed (a failed snapshot is not "the game closed")
static DWORD find_game_checked() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return DWORD(-1);
    DWORD pid = 0;
    PROCESSENTRY32W pe{sizeof pe};
    BOOL ok = Process32FirstW(s, &pe);
    if (!ok) { CloseHandle(s); return DWORD(-1); }
    for (; ok; ok = Process32NextW(s, &pe))
        if (_wcsicmp(pe.szExeFile, EXE_NAME) == 0) { pid = pe.th32ProcessID; break; }
    CloseHandle(s);
    return pid;
}
static DWORD find_game() { const DWORD p = find_game_checked(); return p == DWORD(-1) ? 0 : p; }
// the game has closed: 3 checks in a row that worked and did not find it (as the reporter's EXIT_CONFIRMATIONS)
static bool game_gone(int& misses) {
    const DWORD p = find_game_checked();
    if (p == DWORD(-1)) return false;
    misses = p ? 0 : misses + 1;
    return misses >= 3;
}

static bool running(const wchar_t* exe) {
    bool r = false;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe{sizeof pe};
    for (BOOL ok = Process32FirstW(s, &pe); ok; ok = Process32NextW(s, &pe))
        if (_wcsicmp(pe.szExeFile, exe) == 0) { r = true; break; }
    CloseHandle(s);
    return r;
}

static bool module_loaded(DWORD pid, const wchar_t* name) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (s == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{sizeof me};
    bool r = false;
    for (BOOL ok = Module32FirstW(s, &me); ok; ok = Module32NextW(s, &me))
        if (_wcsicmp(me.szModule, name) == 0) { r = true; break; }
    CloseHandle(s);
    return r;
}

// Every module of the game with its full path; the first is the game's exe. Empty when the snapshot fails (toolhelp
// can answer ERROR_BAD_LENGTH while modules load - a few tries).
static std::vector<std::wstring> module_paths(DWORD pid) {
    std::vector<std::wstring> out;
    for (int tries = 0; tries < 5 && out.empty(); ++tries) {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (s == INVALID_HANDLE_VALUE) { Sleep(100); continue; }
        MODULEENTRY32W me{sizeof me};
        for (BOOL ok = Module32FirstW(s, &me); ok; ok = Module32NextW(s, &me)) out.push_back(me.szExePath);
        CloseHandle(s);
    }
    return out;
}

// Any Turbo DLL already in the game: rtwturbo.dll (from any folder) or rtwturbo_live.dll (launch.py --dll, the dev
// start). "" = none. A second one in the same game crashes it at once (29 Oct 2026: PLAY in the window into a game
// started by launch.py loaded rtwturbo.dll beside rtwturbo_live.dll - FeralCrashDump the same second).
static std::wstring turbo_module(DWORD pid) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (s == INVALID_HANDLE_VALUE) return L"";
    MODULEENTRY32W me{sizeof me};
    std::wstring found;
    for (BOOL ok = Module32FirstW(s, &me); ok; ok = Module32NextW(s, &me)) {
        std::wstring n = me.szModule;
        for (auto& c : n) c = towlower(c);
        if (n.compare(0, 8, L"rtwturbo") == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, L".dll") == 0) { found = me.szModule; break; }
    }
    CloseHandle(s);
    return found;
}

// a visible top-level window of that process (Feral's start window, then the game's)
struct WinFind { DWORD pid; bool found; };
static BOOL CALLBACK win_cb(HWND h, LPARAM lp) {
    auto* w = reinterpret_cast<WinFind*>(lp);
    DWORD p = 0;
    GetWindowThreadProcessId(h, &p);
    RECT r;
    if (p == w->pid && IsWindowVisible(h) && GetWindowRect(h, &r) && r.right - r.left > 200 && r.bottom - r.top > 150) {
        w->found = true;
        return FALSE;
    }
    return TRUE;
}
static bool has_window(DWORD pid) {
    WinFind w{pid, false};
    EnumWindows(win_cb, reinterpret_cast<LPARAM>(&w));
    return w.found;
}

static std::wstring steam_path() {
    wchar_t buf[MAX_PATH]; DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS)
        return buf;
    sz = sizeof buf;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS)
        return buf;
    return L"";
}

static std::wstring find_game_exe() {
    std::wstring steam = steam_path();
    std::vector<std::wstring> libs;
    if (!steam.empty()) libs.push_back(steam);
    // every "path" in libraryfolders.vdf
    FILE* f = nullptr;
    std::wstring vdf = steam + L"\\steamapps\\libraryfolders.vdf";
    if (!steam.empty() && _wfopen_s(&f, vdf.c_str(), L"r") == 0 && f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            const char* k = strstr(line, "\"path\"");
            if (!k) continue;
            const char* a = strchr(k + 6, '"');
            const char* b = a ? strchr(a + 1, '"') : nullptr;
            if (!a || !b) continue;
            std::string p(a + 1, b);
            std::string clean;
            for (size_t i = 0; i < p.size(); i++) { if (p[i] == '\\' && i + 1 < p.size() && p[i + 1] == '\\') i++; clean += p[i]; }
            int n = MultiByteToWideChar(CP_UTF8, 0, clean.c_str(), -1, nullptr, 0);
            std::wstring w(n ? n - 1 : 0, L'\0');
            if (n > 1) MultiByteToWideChar(CP_UTF8, 0, clean.c_str(), -1, &w[0], n);
            libs.push_back(w);
        }
        fclose(f);
    }
    for (auto& lib : libs) {
        std::wstring exe = lib + L"\\steamapps\\common\\Total War ROME REMASTERED\\" + EXE_NAME;
        for (auto& c : exe) if (c == L'/') c = L'\\';
        if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) return exe;
    }
    return L"";
}

static DWORD g_open_err = 0;   // the last OpenProcess error of inject (0 = it opened)

// this process / process h runs elevated (as administrator); -1 = cannot tell
static int elevated(HANDLE proc) {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(proc, TOKEN_QUERY, &tok)) return -1;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    int r = GetTokenInformation(tok, TokenElevation, &e, sizeof e, &n) ? (e.TokenIsElevated ? 1 : 0) : -1;
    CloseHandle(tok);
    return r;
}

// User 20 Nov 2026 (a player's "rtwturbo.dll could not be loaded (anti-virus?)"): "it is not AV in this case, the user
// had games in steam running admin rights so turbo couldnt launch them without being launched in admin mode". A game
// started by an elevated Steam (or set to run as administrator) refuses a non-elevated RR Turbo: OpenProcess answers
// ERROR_ACCESS_DENIED. True when that is the case.
static bool game_elevated_over_us(DWORD pid) {
    if (g_open_err != ERROR_ACCESS_DENIED || elevated(GetCurrentProcess()) == 1) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return true;   // not even that: the game is above us
    int e = elevated(h);
    CloseHandle(h);
    return e != 0;         // elevated, or its token closed to us (an elevated process's is)
}

// 1.1.1 (23 Nov 2026, players: "rtwturbo.dll could not be loaded (anti-virus?)" became common with 1.1): 1.1 loads the
// DLL 0.5 s after Feral's window, while the game is still loading its own modules, and the one module snapshot taken
// after it can fail then (toolhelp answers ERROR_BAD_LENGTH - module_paths below retries for that reason). The load
// thread's own answer (LoadLibraryW's module, nonzero = loaded) is now kept, and the snapshot is retried for 3 s.
static DWORD g_load_exit = 0;
static bool module_loaded_wait(DWORD pid, const wchar_t* name) {
    for (int i = 0; i < 30; ++i) {
        if (module_loaded(pid, name)) return true;
        Sleep(100);
    }
    return false;
}

static bool inject(DWORD pid, const std::wstring& dll) {
    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                           PROCESS_QUERY_INFORMATION, FALSE, pid);
    g_open_err = h ? 0 : GetLastError();
    if (!h) { wprintf(L"  could not open the game process (%lu)\n", g_open_err); return false; }
    size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(h, mem, dll.c_str(), bytes, nullptr);
    auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE t = CreateRemoteThread(h, nullptr, 0, load, mem, 0, nullptr);
    bool ok = t != nullptr;
    g_load_exit = 0;
    if (t) {
        if (WaitForSingleObject(t, 15000) == WAIT_OBJECT_0) GetExitCodeThread(t, &g_load_exit);
        CloseHandle(t);
    }
    VirtualFreeEx(h, mem, 0, MEM_RELEASE);
    CloseHandle(h);
    return ok;
}

// V2 graphics plan, dev only ([rtwturbo] reshade=on): ReShade loaded at the very start of the game by rsload.dll (next
// to rtwturbo.dll), so it is in before Feral's PLAY makes the game's graphics device - instantly, however fast the
// player clicks. rsload.dll is loaded first; then its rs_load runs on a thread of its own (outside the loader lock).
// Returns rs_load's answer: 1 loaded, 0 already in, 2 no ReShade64.dll, 3 no ReShade.ini, 4 ReShade refused; -1 = failed.
static long preload_reshade(DWORD pid, const std::wstring& dir) {
    const std::wstring dll = dir + L"\\rsload.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES || !inject(pid, dll)) return -1;
    HMODULE local = LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);   // its export's offset, nothing run
    if (!local) return -1;
    const uintptr_t rva = reinterpret_cast<uintptr_t>(GetProcAddress(local, "rs_load")) - reinterpret_cast<uintptr_t>(local);
    FreeLibrary(local);
    uintptr_t base = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (s != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{sizeof me};
        for (BOOL ok = Module32FirstW(s, &me); ok; ok = Module32NextW(s, &me))
            if (_wcsicmp(me.szModule, L"rsload.dll") == 0) { base = reinterpret_cast<uintptr_t>(me.modBaseAddr); break; }
        CloseHandle(s);
    }
    if (!base || !rva) return -1;
    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_READ |
                           PROCESS_VM_WRITE, FALSE, pid);
    if (!h) return -1;
    HANDLE t = CreateRemoteThread(h, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(base + rva), nullptr, 0, nullptr);
    DWORD code = DWORD(-1);
    if (t) { WaitForSingleObject(t, 15000); GetExitCodeThread(t, &code); CloseHandle(t); }
    CloseHandle(h);
    return long(code);
}

// the name the console shows: "Speedo" for the speed-ups-only package (an exe name containing "speedo", see wmain)
static const wchar_t* g_brand = L"RR Turbo";

// Where the start's messages go: the console (both null), or the settings window's session view (settings_view.inc):
// g_line gets every line, g_step the state of each step it shows.
enum { STEP_REPORTER, STEP_STEAM, STEP_FERAL, STEP_LOAD, STEP_UPSCALER, STEP_COUNT };   // (shown: upscaler before load)
enum { ST_BUSY, ST_OK, ST_FAIL, ST_INFO };
static void (*g_line)(const std::wstring&) = nullptr;
static void (*g_step)(int step, int state, const std::wstring& text) = nullptr;
static void step(int s, int st, const std::wstring& t) { if (g_step) g_step(s, st, t); }

static void emit_lines(const wchar_t* text) {
    std::wstring t(text);
    size_t i = 0;
    while (i <= t.size()) {
        size_t j = t.find(L'\n', i);
        if (j == std::wstring::npos) j = t.size();
        std::wstring l = t.substr(i, j - i);
        size_t a = l.find_first_not_of(L" ");
        if (a != std::wstring::npos) g_line(l.substr(a));
        i = j + 1;
    }
}

static void say(const wchar_t* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    if (g_line) { wchar_t b[4096]; vswprintf_s(b, fmt, a); va_end(a); emit_lines(b); return; }
    wprintf(L"%s: ", g_brand);
    vwprintf(fmt, a);
    va_end(a);
}
// a line without the brand in front (the console's indented lines)
static void outf(const wchar_t* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    if (g_line) { wchar_t b[4096]; vswprintf_s(b, fmt, a); va_end(a); emit_lines(b); return; }
    vwprintf(fmt, a);
    va_end(a);
}

static const wchar_t* AIWATCH_EXE = L"AIWatch.exe";

// AI watch (ai_watch=on, [launcher]): AIWatch\AIWatch.exe next to this exe, started hidden once the game is up. It only
// READS the game's memory (no input, nothing written) and writes one folder per loaded campaign to "AI watch\" next to
// this exe: what each AI faction planned every round and why. It stops by itself 30 s after the game closes.
static void start_aiwatch(const std::wstring& dir) {
    if (running(AIWATCH_EXE)) { say(L"AI watch is already running\n"); return; }
    std::wstring exe = dir + L"\\AIWatch\\" + AIWATCH_EXE;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) { say(L"AIWatch folder missing - AI watch not started\n"); return; }
    std::wstring wdir = dir + L"\\AIWatch";
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, wdir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        say(L"AI watch started - each AI round is written to %s\\AI watch\n", dir.c_str());
    } else {
        say(L"AI watch could not be started (%lu)\n", GetLastError());
    }
}

// The crash reporter is part of this exe since 8 Dec 2026 (user: "crash reporter goes into RRTurbo.exe, standalone
// dropped"): crashreport.inc, run as a hidden child "RRTurbo.exe --crash-report --dir <Turbo folder>", its output in
// crash_reporter_session.log, which the session view reads line by line (rep_line). The standalone RIS Crash Reporter
// is only looked at for its settings (carried over once, carry_reporter_name) and so two never report one session.
static const wchar_t* STANDALONE_REPORTER = L"RIS-CrashReporter.exe";
static const wchar_t* REPORTER_MUTEX = L"Local\\RRTurbo.CrashReporter";
static std::wstring installed_reporter_dir() {
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return L"";
    return std::wstring(local) + L"\\Programs\\RIS-CrashReporter";
}
// ours running (its mutex), or a standalone reporter in its own window
static bool reporter_running() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, REPORTER_MUTEX);
    if (m) { CloseHandle(m); return true; }
    if (GetLastError() == ERROR_ACCESS_DENIED) return true;   // made by a reporter started "as administrator"
    return running(STANDALONE_REPORTER);
}
static std::wstring self_exe() {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return self;
}
static std::wstring g_version, g_product;   // the packed exe's version and product ("0.1", "speedo"; "" = no updates)

// The hidden reporter of the session view: stdin empty, stdout + stderr into g_rep_log, which the window reads.
static HANDLE g_rep_proc = nullptr;
static std::wstring g_rep_log;
static bool start_reporter_hidden(const std::wstring& dir) {
    const std::wstring exe = self_exe();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = INVALID_HANDLE_VALUE;
    for (int k = 0; k < 2 && out == INVALID_HANDLE_VALUE; k++) {   // in the Turbo folder, else %TEMP%
        wchar_t tmp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp);
        g_rep_log = (k == 0 ? dir + L"\\" : std::wstring(tmp)) + L"crash_reporter_session.log";
        out = CreateFileW(g_rep_log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa,
                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (out == INVALID_HANDLE_VALUE) return false;
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    std::wstring cmd = L"\"" + exe + L"\" --crash-report --dir \"" + dir + L"\" --turbo-version \"" +
                       (g_version.empty() ? std::wstring(L"dev") : g_version) + L"\"";
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in;
    si.hStdOutput = out;
    si.hStdError = out;
    PROCESS_INFORMATION pi{};
    bool ok = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi) != 0;
    CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (!ok) return false;
    CloseHandle(pi.hThread);
    g_rep_proc = pi.hProcess;
    return true;
}

// Feral's options window switched off in Feral's own prefs (GameOptionsDialogShouldShow = 0): read-only check
static bool feral_window_off() {
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return false;
    std::wstring path = std::wstring(local) + L"\\Feral Interactive\\Total War ROME REMASTERED\\Preferences Data";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    std::string s;
    char buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
    fclose(f);
    return s.find("<value name=\"GameOptionsDialogShouldShow\" type=\"integer\">0</value>") != std::string::npos;
}

// Game switches: Feral's own "extra command line" setting - the one the game reads at every start, however it is started (Steam, CA's launcher, us).
// It lives in %LOCALAPPDATA%\Feral Interactive\Total War ROME REMASTERED\Preferences Data, an XML copy of a registry
// tree: HKEY_CURRENT_USER\Software\MacDoze\Config, values ExtraCommandLine (string) and ExtraCommandLineEnabled
// (integer). The logging switches (always) and -nm (when the tester wants it) are appended where missing, -nm is taken
// out when they don't want it; every other switch of theirs stays, and the line is switched on. Only before the game
// starts: a running game writes the file back when it closes.
static const char* const LOG_SWITCHES[] = {"show_err", "enable_logging", "verbose_script_logging"};   // needed for tests
static const char* const NO_MOVIES = "-nm";

static std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> v;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isspace(static_cast<unsigned char>(s[i]))) i++;
        size_t j = i;
        while (j < s.size() && !isspace(static_cast<unsigned char>(s[j]))) j++;
        if (j > i) v.push_back(s.substr(i, j - i));
        i = j;
    }
    return v;
}

// one of the logging switches, written with or without a leading '-'
static bool log_switch(const std::string& h) {
    const char* p = h.c_str();
    while (*p == '-') p++;
    for (const char* s : LOG_SWITCHES) if (_stricmp(p, s) == 0) return true;
    return false;
}

// game_logging=off ([launcher], user 20 Nov 2026: "You can not turn off the logging variables ... should be a toggle
// to force or not force the arguments"): the logging switches are taken out of Feral's line instead of added, so a
// start without Turbo has them off too
static void ensure_switches(bool skip_intro, bool logging = true) {
    std::vector<std::string> want;
    if (logging) want.assign(std::begin(LOG_SWITCHES), std::end(LOG_SWITCHES));
    if (skip_intro) want.push_back(NO_MOVIES);
    std::string want_line;
    for (auto& w : want) want_line += (want_line.empty() ? "" : " ") + w;
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
    std::wstring path = std::wstring(local) + L"\\Feral Interactive\\Total War ROME REMASTERED\\Preferences Data";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) {
        say(L"game switches not set - no Feral settings file yet (start the game once without %s)\n", g_brand);
        return;
    }
    std::string s;
    char buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
    fclose(f);
    const std::string nl = s.find("\r\n") != std::string::npos ? "\r\n" : "\n";

    const std::string tag_line = "<value name=\"ExtraCommandLine\" type=\"string\">";
    const std::string tag_on = "<value name=\"ExtraCommandLineEnabled\" type=\"integer\">";
    std::string out = s;
    std::vector<std::string> added;
    size_t a = out.find(tag_line);
    if (a != std::string::npos) {
        size_t v = a + tag_line.size(), e = out.find("</value>", v);
        if (e == std::string::npos) { say(L"game switches not set - Feral settings file not as expected\n"); return; }
        std::vector<std::string> before = words(out.substr(v, e - v)), have;
        for (auto& h : before) {
            if (!skip_intro && _stricmp(h.c_str(), NO_MOVIES) == 0) { added.push_back("(took out " + h + ")"); continue; }
            if (!logging && log_switch(h)) { added.push_back("(took out " + h + ")"); continue; }
            have.push_back(h);
        }
        for (auto& w : want) {
            bool found = false;
            for (auto& h : have) if (_stricmp(h.c_str(), w.c_str()) == 0) found = true;
            if (!found) { have.push_back(w); added.push_back(w); }
        }
        if (have != before) {   // the tester's spacing stays when nothing changes
            std::string line;
            for (auto& h : have) line += (line.empty() ? "" : " ") + h;
            out.replace(v, e - v, line);
        }
        size_t b = out.find(tag_on);
        if (b != std::string::npos) {
            size_t bv = b + tag_on.size(), be = out.find("</value>", bv);
            if (be != std::string::npos && out.substr(bv, be - bv) != "1") { out.replace(bv, be - bv, "1"); added.push_back("(switched on)"); }
        } else {   // the on/off value next to the line, same indent
            size_t ls = out.rfind('\n', a);
            std::string indent = out.substr(ls == std::string::npos ? 0 : ls + 1, a - (ls == std::string::npos ? 0 : ls + 1));
            size_t le = out.find('\n', a);
            out.insert(le == std::string::npos ? out.size() : le + 1, indent + tag_on + "1</value>" + nl);
            added.push_back("(switched on)");
        }
    } else {
        // no line yet: HKEY_CURRENT_USER\Software\MacDoze\Config, created where missing (nothing to add: left alone)
        if (want.empty()) { say(L"game switches: none wanted, none set\n"); return; }
        const std::string vals_line = tag_line + want_line + "</value>", vals_on = tag_on + "1</value>";
        size_t md = out.find("<key name=\"MacDoze\">");
        size_t cfg = md == std::string::npos ? std::string::npos : out.find("<key name=\"Config\">", md);
        size_t md_end = md == std::string::npos ? std::string::npos : out.find("</key>", md);
        if (cfg != std::string::npos && cfg < md_end) {   // MacDoze\Config exists: before its closing tag
            size_t close = out.find("</key>", cfg);
            size_t ls = out.rfind('\n', close);
            std::string indent = out.substr(ls + 1, close - ls - 1) + "    ";
            out.insert(ls + 1, indent + vals_line + nl + indent + vals_on + nl);
        } else if (md == std::string::npos) {
            size_t sw = out.find("<key name=\"Software\">", out.find("<key name=\"HKEY_CURRENT_USER\">"));
            if (sw == std::string::npos) { say(L"game switches not set - Feral settings file not as expected\n"); return; }
            size_t ls = out.rfind('\n', sw);
            std::string in0 = out.substr(ls + 1, sw - ls - 1) + "    ", in1 = in0 + "    ", in2 = in1 + "    ";
            size_t le = out.find('\n', sw);
            out.insert(le + 1, in0 + "<key name=\"MacDoze\">" + nl + in1 + "<key name=\"Config\">" + nl + in2 + vals_line + nl +
                                   in2 + vals_on + nl + in1 + "</key>" + nl + in0 + "</key>" + nl);
        } else {
            say(L"game switches not set - Feral settings file not as expected\n");
            return;
        }
        added = want;
    }
    if (out == s) { say(L"game switches already set (%hs)\n", want_line.c_str()); return; }
    std::wstring tmp = path + L".rrturbo";
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) { say(L"game switches not set - could not write the Feral settings\n"); return; }
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        say(L"game switches not set - could not write the Feral settings\n");
        return;
    }
    std::string list;
    for (auto& w : added) list += " " + w;
    say(L"game switches set (%hs):%hs\n", want_line.c_str(), list.c_str());
}

// A window program has no console: a terminal / script that started this exe gets the messages (its pipe or file as
// it is, its console by attaching), a double-click opens a console window for them when the game start begins.
static bool g_console = false;
static void reopen_std() {
    FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
}
static void attach_console() {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD t = h && h != INVALID_HANDLE_VALUE ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    if (t == FILE_TYPE_PIPE || t == FILE_TYPE_DISK) {   // the C runtime already writes there; unbuffered = live
        setvbuf(stdout, nullptr, _IONBF, 0);
        g_console = true;
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) { reopen_std(); g_console = true; }
}
static bool g_own_console = false;   // a console window of our own (not the terminal that started us)
static void open_console() {
    if (g_console) return;
    if (AllocConsole()) { reopen_std(); g_own_console = true; }
    g_console = true;
}

// After the start the launcher stays up until the game has closed (user 8 Dec 2026: "the launcher should be up so it
// can find crashes as well") and the crash reporter has sent its report. Its own console window is minimised meanwhile.
// Nothing here touches the game: closing this window early leaves the game and the reporter (a process of its own)
// running.
// A reporter still finishing the last game's report when this game started (a quick relaunch) left this one unwatched:
// every 10 s, once no reporter runs any more, a new one starts and watches this game. After the game, the window waits
// for the report (not for the reporter's later AI watch / battle uploads, which it finishes on its own).
static bool rep_log_text(std::string& out);
static void stay_for_the_game(const std::wstring& dir, bool rep_on) {
    if (!find_game()) return;
    say(L"\nwatching the game - this window stays until the game has closed (closing it does not affect the game)\n");
    fflush(stdout);
    if (g_own_console) ShowWindow(GetConsoleWindow(), SW_SHOWMINNOACTIVE);
    int misses = 0;
    for (int tick = 1; !game_gone(misses); tick++) {
        Sleep(2000);
        if (rep_on && tick % 5 == 0 && !reporter_running() && start_reporter_hidden(dir))
            say(L"crash reporter started again (the last one had finished; its output: %s)\n", g_rep_log.c_str());
    }
    if (g_own_console) ShowWindow(GetConsoleWindow(), SW_SHOWNOACTIVATE);
    if (!g_rep_proc || WaitForSingleObject(g_rep_proc, 0) != WAIT_TIMEOUT) return;
    say(L"the game has closed - the crash reporter is sending its report\n");
    fflush(stdout);
    for (ULONGLONG t0 = GetTickCount64(); GetTickCount64() - t0 < 15ull * 60 * 1000;) {
        if (WaitForSingleObject(g_rep_proc, 500) == WAIT_OBJECT_0) return;
        std::string s;
        if (!rep_log_text(s)) continue;
        if (s.find("\nUpload OK") != std::string::npos || s.find("always_report=false") != std::string::npos) {
            say(L"report sent\n");
            return;
        }
        const size_t e = s.rfind("\n[error]");
        if (e != std::string::npos && s.find('\n', e + 1) != std::string::npos) {
            const std::string why = s.substr(e + 8, s.find('\n', e + 1) - e - 8);
            std::wstring w(why.size() + 1, L'\0');
            w.resize(MultiByteToWideChar(CP_UTF8, 0, why.data(), int(why.size()), &w[0], int(w.size())));
            say(L"the report could not be sent:%s\n", w.c_str());
            return;
        }
    }
}
static void finish(int code) {
    wprintf(L"\n(this window closes by itself)\n");
    fflush(stdout);   // ExitProcess does not flush: a pipe or file would lose the buffered lines
    Sleep(code ? 15000 : 3000);
    ExitProcess(code);
}

// dev and test-build additions (closed, not part of this source): only when the file exists; release builds and
// builds from the public source have none, so they stay byte-identical
#if __has_include("../devlaunch/devlaunch.inc")
#include "../devlaunch/devlaunch.inc"
#define RRT_DEV_EXTRAS 1
#else
static bool dev_named(const std::wstring&) { return false; }
#endif
static int launch(const std::wstring& dir, bool speed);
static bool reporter_named(const std::wstring& dir);
static std::wstring reporter_name(const std::wstring& dir, bool* confirmed = nullptr);
static bool set_reporter_name(const std::wstring& dir, const std::wstring& name);
static bool g_packed = false;          // this start runs from the unpacked folder (pack.inc; uninstall is offered)
// The version players see (user 4 Nov 2026: "a 1.0 with a silent 1.0.0.1 in it but it just displays 1.0"): a 4th part
// is a silent build number the updater compares but nobody is shown, then trailing ".0" parts go down to two
// ("1.0.0.1" -> "1.0", "1.2.0" -> "1.2", "0.1.3" stays).
static std::wstring shown_version(const std::wstring& v) {
    std::vector<std::wstring> p;
    size_t a = 0;
    for (size_t b; (b = v.find(L'.', a)) != std::wstring::npos; a = b + 1) p.push_back(v.substr(a, b - a));
    p.push_back(v.substr(a));
    if (p.size() > 3) p.resize(3);
    while (p.size() > 2 && p.back() == L"0") p.pop_back();
    std::wstring s;
    for (size_t i = 0; i < p.size(); i++) s += (i ? L"." : L"") + p[i];
    return s;
}
static std::wstring g_unpack_note;     // an unpack problem the window shows
static bool uninstall(const std::wstring& data_dir, std::wstring& err);
// a [launcher] key: this PC's rtwturbo_local.ini first (never packed; the window's diagnostics answer goes there), then
// rtwturbo.ini
static std::wstring launcher_key(const std::wstring& dir, const wchar_t* key, const wchar_t* def) {
    wchar_t v[64] = {};
    for (const wchar_t* file : {L"\\rtwturbo_local.ini", L"\\rtwturbo.ini"})
        if (GetPrivateProfileStringW(L"launcher", key, L"\x01", v, 64, (dir + file).c_str()) && v[0] != 1) return v;
    return def;
}
#include "dlss5.inc"   // before the window: its DLSS 5 card uses it
#include "settings_ui.inc"
#include "pack.inc"
#include <ctime>
#include "upscaler.inc"
// the crash reporter (RRTurbo.exe --crash-report): Win32 + WinHTTP, miniz (deflate) and an own LZMA encoder
#include <memory>
#include <set>
#include "cr_tables.inc"
#include "cr_core.inc"
#include "cr_net.inc"
#include "lzma_enc.inc"
#include "cr_ailog.inc"
#include "cr_dump.inc"
#include "cr_env.inc"
#include "cr_vp.inc"
#include "crashreport.inc"
#include "cr_selftest.inc"   // --crash-report-selftest

// The reporter's settings: crash_reporter.ini [reporter] in the Turbo folder (crashreport.inc). The tester name is
// taken as the reporter takes it (resolve_tester_name): confirmed, or set and not blank / "anonymous" / the Windows
// account name. Without one, reports are tagged "unnamed (set it in RR Turbo)".
static std::wstring reporter_ini(const std::wstring& dir) { return dir + L"\\crash_reporter.ini"; }
static std::wstring reporter_name(const std::wstring& dir, bool* confirmed) {
    std::wstring name, conf;
    if (confirmed) *confirmed = false;
    ui::IniText f;
    f.load(reporter_ini(dir));
    f.get(L"reporter", L"tester_name", name);
    f.get(L"reporter", L"name_confirmed", conf);
    bool c = ui::ieq(conf, L"true") || conf == L"1" || ui::ieq(conf, L"yes") || ui::ieq(conf, L"on");
    if (confirmed) *confirmed = c;
    return name;
}
static bool reporter_named(const std::wstring& dir) {
    bool c = false;
    std::wstring n = reporter_name(dir, &c);
    if (n.empty()) return false;
    if (c) return true;
    wchar_t user[256] = {};
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    return !ui::ieq(n, L"anonymous") && !ui::ieq(n, user);
}
// the name typed in the window
static bool set_reporter_name(const std::wstring& dir, const std::wstring& name) {
    ui::IniText f;
    f.load(reporter_ini(dir));
    if (!f.found) f.lines = {"[reporter]"};
    f.set(L"reporter", L"tester_name", name);
    f.set(L"reporter", L"name_confirmed", L"true");
    DWORD e;
    return f.save(&e);
}
// Once: the settings of the reporter testers had before (the CrashReporter\ copy older Turbo packages carried, else
// the standalone install) become the Turbo folder's crash_reporter.ini - log_dir, upload switches from the first old
// ini found, the name from the first that has a real one (a nameless bundled ini must not hide the standalone's name).
// A name typed for Turbo is never replaced. The updater's and the game start's keys are dropped (gone with the
// standalone exe). webhook_url only when it switches uploads off or is a custom URL: the built-in one (which Python
// wrote into the ini when it healed a retired one) or a retired one stays out - blank means the built-in, which this
// exe keeps hidden.
static bool real_reporter_name(const std::wstring& name) {
    wchar_t user[256] = {};
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    return !name.empty() && !ui::ieq(name, L"anonymous") && !ui::ieq(name, user);
}
static bool carry_webhook(const std::wstring& v, const std::wstring& dir) {
    const std::string u = crr::lower(crr::strip(cr::u8(v)));
    for (auto d : crr::WEBHOOK_DISABLED_VALUES) if (u == d) return true;
    if (crr::is_retired_webhook(u)) return false;
    std::string def = crr::default_webhook(dir);
    const bool same = crr::strip(cr::u8(v)) == def;
    if (!def.empty()) SecureZeroMemory(&def[0], def.size());
    return !same;
}
static void carry_reporter_name(const std::wstring& dir) {
    if (GetFileAttributesW(reporter_ini(dir).c_str()) != INVALID_FILE_ATTRIBUTES) return;
    ui::IniText n;
    n.lines = {"[reporter]"};
    bool have_settings = false, have_name = false;
    for (const std::wstring& old : {dir + L"\\CrashReporter\\crash_reporter.ini", installed_reporter_dir() + L"\\crash_reporter.ini"}) {
        ui::IniText f;
        if (!f.load(old)) continue;
        if (!have_settings) {
            for (auto& kv : f.keys(L"reporter")) {
                if (kv.second.empty() || kv.first == L"auto_update" || kv.first == L"launch_game" || kv.first == L"tester_name" ||
                    kv.first == L"name_confirmed") continue;
                if (kv.first == L"webhook_url" && !carry_webhook(kv.second, dir)) continue;
                n.set(L"reporter", kv.first, kv.second);
            }
            have_settings = true;
        }
        std::wstring name;
        f.get(L"reporter", L"tester_name", name);
        if (!have_name && real_reporter_name(name)) {
            n.set(L"reporter", L"tester_name", name);
            n.set(L"reporter", L"name_confirmed", L"true");
            have_name = true;
        }
    }
    if (!have_settings) return;
    DWORD e;
    n.path = reporter_ini(dir);
    n.save(&e);
}

// Old crash reporters go once Turbo has its own (user 8 Dec 2026: "we want old crashreporters gone when you get a new
// one"): the CrashReporter\ folder older packages unpacked here, and the standalone RIS Crash Reporter (its Inno Setup
// uninstaller, silently: files, shortcuts and its Apps entry). Read first, then removed: carry_reporter_name has taken
// their settings; the battle-log ledger and the unsent spool are taken over here, so no battle is sent twice or lost.
// Nothing happens while one of them is running; the next start tries again.
static void delete_tree(const std::wstring& path) {
    if (path.size() < 8 || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    std::wstring from = path + std::wstring(2, L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}
static void take_battle_ledger(const std::wstring& dir, const std::wstring& old) {
    std::string mine, theirs;
    ui::read_bytes(old + L"\\battle_logs_sent.txt", theirs);
    if (!theirs.empty()) {
        ui::read_bytes(dir + L"\\battle_logs_sent.txt", mine);
        std::string add;
        size_t i = 0;
        while (i < theirs.size()) {
            size_t j = theirs.find('\n', i);
            if (j == std::string::npos) j = theirs.size();
            std::string l = theirs.substr(i, j - i);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            if (!l.empty() && mine.find(l) == std::string::npos) add += l + "\r\n";
            i = j + 1;
        }
        if (!add.empty()) {
            if (!mine.empty() && mine.back() != '\n') add = "\r\n" + add;
            FILE* f = nullptr;
            if (_wfopen_s(&f, (dir + L"\\battle_logs_sent.txt").c_str(), L"ab") == 0 && f) { fwrite(add.data(), 1, add.size(), f); fclose(f); }
        }
    }
    const std::wstring spool = old + L"\\battle_logs_unsent", to = dir + L"\\battle_logs_unsent";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((spool + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    CreateDirectoryW(to.c_str(), nullptr);
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        MoveFileExW((spool + L"\\" + fd.cFileName).c_str(), (to + L"\\" + fd.cFileName).c_str(), MOVEFILE_COPY_ALLOWED);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
// What could not be removed is said (user 8 Dec 2026: "if we can't uninstall the old crashreporters ourself, then alert the
// user that they need to do it"): in the window's note line and the console.
// Without a console yet (a start without arguments) the console text waits for open_console (g_reporter_notes).
static std::wstring g_reporter_notes;
static void old_reporter_note(const std::wstring& text) {
    if (g_console) say(L"%s\n", text.c_str());
    else g_reporter_notes += text + L"\n";
    g_unpack_note += (g_unpack_note.empty() ? L"" : L"  ") + text;
}
static bool exists_path(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void retire_old_reporters(const std::wstring& dir) {
    const std::wstring bundled = dir + L"\\CrashReporter", inst = installed_reporter_dir();
    const bool have_bundled = exists_path(bundled), have_inst = !inst.empty() && exists_path(inst + L"\\RIS-CrashReporter.exe");
    if (!have_bundled && !have_inst && !(!inst.empty() && exists_path(inst))) return;
    if (running(STANDALONE_REPORTER)) {
        old_reporter_note(TR(L"The old RIS Crash Reporter is still running (it ends after the game closes). RR Turbo has its own now and removes the old one at its next start."));
        return;
    }
    if (have_bundled) {
        take_battle_ledger(dir, bundled);
        delete_tree(bundled);
        if (exists_path(bundled))
            old_reporter_note(TRF(L"The old crash reporter folder could not be removed - please delete it yourself: {1}", bundled));
    }
    if (inst.empty() || !exists_path(inst)) return;
    take_battle_ledger(dir, inst);
    const std::wstring unins = inst + L"\\unins000.exe";
    if (!exists_path(unins)) {   // uninstalled already: what it left behind (settings, logs)
        delete_tree(inst);
        if (exists_path(inst + L"\\RIS-CrashReporter.exe"))
            old_reporter_note(TRF(L"The old RIS Crash Reporter could not be removed - please delete this folder yourself: {1}", inst));
        return;
    }
    std::wstring cmd = L"\"" + unins + L"\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    bool started = CreateProcessW(unins.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, inst.c_str(), &si, &pi) != 0;
    if (started) {
        WaitForSingleObject(pi.hProcess, 60000);   // it hands over to a copy of itself in %TEMP%, which removes the files
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        for (int i = 0; i < 40 && exists_path(inst + L"\\RIS-CrashReporter.exe"); i++) Sleep(250);
    }
    if (!started || exists_path(inst + L"\\RIS-CrashReporter.exe"))
        old_reporter_note(TR(L"The old RIS Crash Reporter could not be uninstalled - please uninstall it yourself (Windows Settings > Apps > RIS Crash Reporter). RR Turbo has its own now."));
    // the folder's leftovers (its ini and logs): removed at the next start
}

int wmain(int argc, wchar_t** argv) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir(self);
    std::wstring name = dir.substr(dir.find_last_of(L'\\') + 1);
    dir = dir.substr(0, dir.find_last_of(L'\\'));
    for (auto& c : name) c = towlower(c);
    bool speed = name.find(L"speed") != std::wstring::npos;
    bool play_now = false, settings = false, cli = false, shot = false, offscreen = false;
    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--speed") == 0) speed = true;
        if (_wcsicmp(argv[i], L"--full") == 0) speed = false;
        if (_wcsicmp(argv[i], L"--play") == 0) play_now = true;
        if (_wcsicmp(argv[i], L"--settings") == 0) settings = true;
        if (_wcsicmp(argv[i], L"--set") == 0 || _wcsicmp(argv[i], L"--unset") == 0) cli = true;
        if (_wcsicmp(argv[i], L"--shot") == 0) shot = true;
        if (_wcsicmp(argv[i], L"--offscreen") == 0) offscreen = true;
    }
    for (int i = 1; i < argc; i++)   // the crash reporter child (start_reporter_hidden): no window, no unpack
        if (_wcsicmp(argv[i], L"--crash-report") == 0) {
            std::wstring rdir = dir, ver = L"dev";
            for (int k = 1; k + 1 < argc; k++) {
                if (_wcsicmp(argv[k], L"--dir") == 0) rdir = argv[k + 1];
                if (_wcsicmp(argv[k], L"--turbo-version") == 0) ver = argv[k + 1];
            }
            bool replay = false;   // --log-dir: an offline replay (tests), never in the way of the live reporter
            for (int k = 1; k < argc; k++) if (_wcsicmp(argv[k], L"--log-dir") == 0) replay = true;
            HANDLE m = replay ? nullptr : CreateMutexW(nullptr, TRUE, REPORTER_MUTEX);
            const DWORD me = GetLastError();   // access denied: one started "as administrator" holds it
            if (!replay && ((m && me == ERROR_ALREADY_EXISTS) || (!m && me == ERROR_ACCESS_DENIED))) { printf("the crash reporter is already running\n"); return 0; }
            crr::g_switches = [] {   // the game switches with RR Turbo's own ini values (game_logging off is kept off)
                const std::wstring d = crr::g_dir;
                ensure_switches(!ui::ieq(launcher_key(d, L"skip_intro_movies", L"on"), L"off"),
                                !ui::ieq(launcher_key(d, L"game_logging", L"on"), L"off"));
            };
            return crr::entry(argc, argv, rdir, cr::u8(ver));
        }
    if (argc > 1) attach_console();
    for (int i = 1; i < argc; i++)   // --crash-report-selftest: headless, prints "selftest: N passed, M failed"
        if (_wcsicmp(argv[i], L"--crash-report-selftest") == 0) return crr::selftest();
    for (int i = 1; i < argc; i++)   // --check-pack [exe]: headless self-test of the package reading (this exe, or the one named): "pack ok" / "pack fail", exit 0 / 1
        if (_wcsicmp(argv[i], L"--check-pack") == 0) {
            const std::wstring exe = i + 1 < argc ? std::wstring(argv[i + 1]) : std::wstring(self);
            std::vector<PackEntry> files;
            unsigned long long base = 0;
            const bool listed = read_pack(exe, files, base);
            const integ::Pack p = integ::read(exe);
            std::string why;
            const bool ok = listed && p.found && integ::check_exe(exe, p, why);
            if (!listed || !p.found) why = "no pack found";
            if (ok) wprintf(L"pack ok (%u files)\n", unsigned(files.size()));
            else wprintf(L"pack fail: %S\n", why.c_str());
            fflush(stdout);
            return ok ? 0 : 1;
        }
    for (int i = 1; i + 4 < argc; i++)   // --update-test <product> <build> <asset> <target exe>: headless test of the updater
        if (_wcsicmp(argv[i], L"--update-test") == 0) {   // against RRTURBO_UPDATE_URL; installs into <target exe> (never this exe)
            UpdateInfo u;
            std::wstring err;
            if (!check_update(argv[i + 1], argv[i + 2], argv[i + 3], u, err)) {
                wprintf(L"update none: %s\n", err.c_str());
                fflush(stdout);
                return 2;
            }
            const bool ok = install_update(u, argv[i + 4], nullptr, err);
            if (ok) wprintf(L"update installed %s\n", u.tag.c_str());
            else wprintf(L"update refused: %s\n", err.c_str());
            fflush(stdout);
            return ok ? 0 : 1;
        }
    if (!package_intact_exe(self)) return refuse_modified();   // pack.inc / integrity.inc: nothing is unpacked or written first
    for (int i = 1; i < argc; i++)   // --set-switches [off]: only write the game switches (off = no -nm), start nothing
        if (_wcsicmp(argv[i], L"--set-switches") == 0) {
            ensure_switches(!(i + 1 < argc && _wcsicmp(argv[i + 1], L"off") == 0));
            return 0;
        }
    if (name.find(L"speedo") != std::wstring::npos) g_brand = L"Speedo";   // Speedo.exe: the speed-ups-only package
    bool speedo = wcscmp(g_brand, L"Speedo") == 0;
    dir = unpack(dir, speedo ? L"Speedo" : L"RRTurbo");   // the packed exe: its files, up to date, in %LOCALAPPDATA%
    if (!package_intact_folder(dir)) return refuse_modified();   // its pinned files are the ones the exe carries
    carry_reporter_name(dir);   // a standalone reporter's name into Turbo's copy, once
    l10n::load_from_ini(dir);   // the language ([launcher] language: auto / en / a lang\ folder) - l10n.h
    ui::tr_startup(dir);        // translations (translate.inc): the English lines a translation lacks are added as a TODO block
    retire_old_reporters(dir);   // and then the old reporters go (after the language: its notes are translated)
    for (int i = 1; i < argc; i++) {   // --fetch-upscaler: only make this PC's upscaler runtime present and current
        if (_wcsicmp(argv[i], L"--fetch-upscaler") == 0) { upscaler_runtimes(dir); return 0; }
        if (_wcsicmp(argv[i], L"--fetch-dlss5") == 0) { dlss5_dll(dir); return 0; }   // the DLSS 5 DLL step alone (dlss5=on)
    }
    for (int i = 1; i < argc; i++)
        if (_wcsicmp(argv[i], L"--uninstall") == 0) {
            std::wstring err;
            if (!uninstall(dir, err)) { wprintf(L"not uninstalled: %s\n", err.c_str()); return 1; }
            wprintf(L"%s is uninstalled (%s removed; this exe goes in a moment)\n", g_brand, dir.c_str());
            return 0;
        }
    for (int i = 1; i < argc; i++)   // --translation list|make|add|share|status|update: the language row's tools without the window (translate.inc)
        if (_wcsicmp(argv[i], L"--translation") == 0) return ui::tr_cli(dir, argc, argv);
    for (int i = 1; i < argc; i++)   // --reshade on|off|upgrade|status [version]: the Modder settings' ReShade card without the window (reshade.inc)
        if (_wcsicmp(argv[i], L"--reshade") == 0) {
            const std::wstring game = rs_game_dir(), what = i + 1 < argc ? argv[i + 1] : L"status", ver = i + 2 < argc ? argv[i + 2] : L"";
            const bool on = _wcsicmp(what.c_str(), L"on") == 0, off = _wcsicmp(what.c_str(), L"off") == 0,
                       up = _wcsicmp(what.c_str(), L"upgrade") == 0, st = _wcsicmp(what.c_str(), L"status") == 0;
            if (!on && !off && !up && !st) { wprintf(L"--reshade on|off|upgrade|status [version]\n"); return 1; }
            if (!st && find_game()) { wprintf(L"close the game first: its files are in use\n"); return 1; }
            std::wstring e, latest = rs_latest(e);
            if (latest.empty()) wprintf(L"newest on reshade.me: unknown (%s)\n", e.c_str());
            else wprintf(L"newest on reshade.me: %s\n", latest.c_str());
            std::wstring m;
            if (on) m = reshade_on(game, nullptr, ver);
            if (off) m = reshade_off(game);
            if (up) {
                const std::wstring target = ver.empty() ? latest : ver, have = rs_info(game).version;
                m = rs_state(game) != RS_ON ? L"ReShade from here is not on - nothing to upgrade."
                    : target.empty() ? L"The newest version on reshade.me is not known - give one: --reshade upgrade <version>"
                    : !ver_newer(target, have) ? L"ReShade " + have + L" is already that new - nothing to upgrade."
                    : rs_install(game, target, nullptr);
            }
            if (!m.empty()) wprintf(L"%s\n", m.c_str());
            wprintf(L"%s\n", reshade_status(game, latest).c_str());
            return m.empty() ? 0 : 1;
        }
    for (int i = 1; i < argc; i++)   // --ris on|off|update|status: the ReShade card's RIS graphics without the window (risaddon.inc)
        if (_wcsicmp(argv[i], L"--ris") == 0) {
            std::wstring game = rs_game_dir();
            const std::wstring what = i + 1 < argc ? argv[i + 1] : L"status";
            for (int j = 1; j + 1 < argc; j++) if (_wcsicmp(argv[j], L"--game") == 0) game = argv[j + 1];   // another folder (tests)
            if (speedo || !ris_shown(dir)) { wprintf(L"this build has no RIS graphics (RR Turbo after 1.0 only)\n"); return 1; }
            const bool on = _wcsicmp(what.c_str(), L"on") == 0, off = _wcsicmp(what.c_str(), L"off") == 0,
                       up = _wcsicmp(what.c_str(), L"update") == 0, st = _wcsicmp(what.c_str(), L"status") == 0,
                       use = _wcsicmp(what.c_str(), L"use-github") == 0;   // the card's "Use GitHub's RIS graphics"
            if (!on && !off && !up && !st && !use) { wprintf(L"--ris on|off|update|use-github|status\n"); return 1; }
            // a running game holds the real game folder's files; another folder (--game, tests) is not in use
            if (!st && find_game() && _wcsicmp(game.c_str(), rs_game_dir().c_str()) == 0) { wprintf(L"close the game first: its files are in use\n"); return 1; }
            std::vector<std::wstring> kept;
            std::wstring m;
            int shown_pct = -1;
            auto prog = [&shown_pct](unsigned long long got, unsigned long long total) {   // the download from GitHub, in steps of 5 %
                const int pct = total ? int(got * 100 / total) : 0;
                if (pct / 5 != shown_pct / 5) { shown_pct = pct; wprintf(L"downloading %d %% of %llu MB\n", pct, total >> 20); fflush(stdout); }
            };
            const RisState s0 = ris_info(game).st;
            if (on) m = s0 == RIS_OFF_STATE || s0 == RIS_ON ? ris_on(game) : ris_install(game, &kept, prog);
            if (off) m = ris_off(game);
            if (use) { m = ris_info(game).st == RIS_FOREIGN && !ris_reshade_ready(game) ? L"Turn ReShade on first." : ris_set_aside(game); if (m.empty()) m = ris_install(game, &kept, prog); }
            std::wstring e;
            const RisLatest latest = ris_latest(e);   // GitHub's newest commit (also for the status line)
            if (up) m = latest.commit.empty() ? L"GitHub could not be read (" + e + L")."
                      : ris_update_ready(ris_info(game), latest) ? ris_install(game, &kept, prog) : L"Nothing to update.";
            if (!m.empty()) wprintf(L"%s\n", m.c_str());
            for (const auto& k : kept) wprintf(L"left as it is (changed since it was added): %s\n", k.c_str());
            wprintf(L"%s\n", ris_status(game, latest).c_str());
            return m.empty() ? 0 : 1;
        }
    for (int i = 1; i < argc; i++)   // --doctor: the install doctor's findings and timings, nothing started (doctor.inc)
        if (_wcsicmp(argv[i], L"--doctor") == 0) {
            const doctor::Report r = doctor::check(dir, speed || speedo);
            for (auto& l : r.notes) wprintf(L"%s\n", l.c_str());
            wprintf(L"%zu finding%s\n", r.found.size(), r.found.size() == 1 ? L"" : L"s");
            for (auto& f : r.found) wprintf(L"[%d] %s\n", f.check, f.text.c_str());
            return 0;
        }
    if (shot) return settings_shot(dir, speed, speedo, argc, argv);
    if (cli) return settings_cli(dir, argc, argv);
    // Speedo mode (the window's "Speedo" card, settings_view.inc speedo_switch; the window reads it itself): the
    // speed-ups-only start, also without the window
    bool speedo_mode = !speedo && _wcsicmp(launcher_key(dir, L"mode", L"").c_str(), L"speedo") == 0, shown = false;
    if (!play_now && !dev_named(name) && settings_list_here(dir)) {
        wchar_t ini[MAX_PATH], win[16] = {};
        swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
        GetPrivateProfileStringW(L"launcher", L"window", L"on", win, 16, ini);
        shown = settings || offscreen || _wcsicmp(win, L"off") != 0 || (GetAsyncKeyState(VK_SHIFT) & 0x8000);
        if (shown && !settings_window(dir, speed, speedo, offscreen)) return 0;   // closed without PLAY
        if (offscreen) return 0;   // a test: PLAY pressed, no game
    }
    speed = shown ? ui::g.speed_arg : speed || speedo_mode;   // the window may have switched Speedo mode
    open_console();
    if (!shown && !g_reporter_notes.empty()) say(L"%s", g_reporter_notes.c_str());   // the window showed them as its note
    SetConsoleTitleW(speedo ? L"Speedo" : speed ? L"RR Turbo - speed-ups only" : L"RR Turbo");
    say(speedo ? L"faster AI turns, loading and saves - no fixes, no UI or AI changes\n"
        : speed ? L"SPEED-UPS ONLY - no fixes, no UI changes, no AI/naval changes\n"
                : L"all features (as in rtwturbo.ini)\n");
    if (!shown && doctor::enabled(dir)) {   // no window: the install doctor's findings in the console (read-only)
        const doctor::Report r = doctor::check(dir, speed || speedo);
        if (!r.found.empty()) say(L"problems in your mod setup (nothing was changed):\n");
        for (auto& f : r.found) say(L"  - %s\n", f.text.c_str());
    }
#ifdef RRT_DEV_EXTRAS
    dev_named_start(dir, name);
#endif
    const int code = launch(dir, speed);
    if (code == 0) stay_for_the_game(dir, _wcsicmp(launcher_key(dir, L"crash_reporter", L"on").c_str(), L"off") != 0);
    finish(code);
}

// the hidden reporter's output so far: shared read (it holds the file open for writing)
static bool rep_log_text(std::string& out) {
    HANDLE f = CreateFileW(g_rep_log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char buf[16384];
    DWORD n = 0;
    while (out.size() < (1u << 20) && ReadFile(f, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
    CloseHandle(f);
    return true;
}
// the hidden reporter, checked in its first seconds: true = it runs (or finished on purpose)
static bool reporter_alive(DWORD ms) {
    for (DWORD t = 0; t < ms; t += 250) {
        if (WaitForSingleObject(g_rep_proc, 250) == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(g_rep_proc, &code);
            return code == 0;
        }
        std::string s;
        if (rep_log_text(s) && s.find("Waiting for RTW") != std::string::npos) return true;
    }
    return true;   // still running and quiet: given the benefit of the doubt
}
static bool start_reporter_checked(const std::wstring& dir) {
    return start_reporter_hidden(dir) && reporter_alive(12000);
}

// The start: crash reporter, game switches, the game through Steam, then the DLLs. Returns the exit code. Runs in the
// console (wmain) or on the session view's thread (settings_view.inc), which then gets its steps and lines.
// 1.1.1 (23 Nov 2026, user: "can you have it wait if the PC is slow?"): after Feral's window has been up feral_wait_ms,
// the DLL waits until the game has settled - its module list unchanged for 3 checks 100 ms apart (and readable: toolhelp
// fails while modules load) and its window answering messages - at most [launcher] settle_max_ms (default 8000). A fast
// PC passes in ~0.3 s; a slow one no longer gets the DLL in the middle of the game's own start-up.
struct WinHwnd { DWORD pid; HWND h; };
static BOOL CALLBACK hwnd_cb(HWND h, LPARAM lp) {
    auto* w = reinterpret_cast<WinHwnd*>(lp);
    DWORD p = 0;
    GetWindowThreadProcessId(h, &p);
    if (p == w->pid && IsWindowVisible(h)) { w->h = h; return FALSE; }
    return TRUE;
}
static int settle(DWORD pid, int cap_ms) {
    ULONGLONG t0 = GetTickCount64();
    size_t last = 0;
    int same = 0;
    while (int(GetTickCount64() - t0) < cap_ms && find_game() == pid) {
        size_t n = module_paths(pid).size();
        WinHwnd w{pid, nullptr};
        EnumWindows(hwnd_cb, reinterpret_cast<LPARAM>(&w));
        DWORD_PTR res = 0;
        bool answers = w.h && SendMessageTimeoutW(w.h, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 150, &res) != 0;
        if (n > 0 && n == last && answers) { if (++same >= 3) break; } else same = 0;
        last = n;
        Sleep(100);
    }
    return int(GetTickCount64() - t0);
}

static int launch(const std::wstring& dir, bool speed) {
    std::wstring dll = dir + L"\\rtwturbo.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        say(L"rtwturbo.dll is missing next to this exe\n");
        step(STEP_LOAD, ST_FAIL, TR(L"rtwturbo.dll is missing next to this exe"));
        return 1;
    }
    // The reporter: started before the game, and checked again once the game is up (reporter_again below)
    const bool rep_on = _wcsicmp(launcher_key(dir, L"crash_reporter", L"on").c_str(), L"off") != 0;
    // Without the window (window=off) the name is asked here, as the old reporter's own console did - only in a console of
    // our own (a terminal that started us has its shell reading the same input); never with a pipe or file
    if (rep_on && !g_step && !reporter_named(dir)) {
        HANDLE in = g_own_console ? CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                                OPEN_EXISTING, 0, nullptr) : INVALID_HANDLE_VALUE;
        if (in != INVALID_HANDLE_VALUE) {
            say(L"Your name on the RIS Discord server (crash reports are tagged with it; Enter = skip, 30 s): ");
            fflush(stdout);
            struct Ask { HANDLE in; wchar_t buf[128]; DWORD n; BOOL ok; };
            static Ask ask;   // static: a read that outlives the wait never writes into a gone stack frame
            ask = Ask{in, {}, 0, FALSE};
            HANDLE t = CreateThread(nullptr, 0, [](LPVOID p) -> DWORD {
                auto* a = static_cast<Ask*>(p);
                a->ok = ReadConsoleW(a->in, a->buf, 127, &a->n, nullptr);
                return 0;
            }, &ask, 0, nullptr);
            if (t && WaitForSingleObject(t, 30000) == WAIT_TIMEOUT) {   // nobody there: the game is not held up
                CancelSynchronousIo(t);
                WaitForSingleObject(t, 2000);
                ask.ok = FALSE;
                say(L"\n");
            }
            if (t) CloseHandle(t);
            if (t && ask.ok) {
                std::wstring name(ask.buf, ask.n);
                while (!name.empty() && iswspace(name.back())) name.pop_back();
                while (!name.empty() && iswspace(name.front())) name.erase(0, 1);
                if (!name.empty() && set_reporter_name(dir, name)) say(L"saved - reports are tagged \"%s\"\n", name.c_str());
            }
            CloseHandle(in);
        }
        if (!reporter_named(dir)) say(L"crash reports are tagged \"unnamed\" - enter your RIS Discord name in the RR Turbo window\n");
    }
    auto reporter_start = [&](bool again) {
        const wchar_t* why = again ? TR(L" again (the first one stopped waiting for the game)") : L"";
        if (reporter_running()) {
            if (!again) {
                if (g_step) step(STEP_REPORTER, ST_INFO, TR(L"Crash reporter already running in its own window"));
                else say(L"the crash reporter is already running\n");
            }
        } else if (start_reporter_checked(dir)) {
            if (g_step) step(STEP_REPORTER, ST_OK, std::wstring(TR(L"Crash reporter started")) + why);
            else say(L"crash reporter started (hidden; its output: %s)\n", g_rep_log.c_str());
        } else {
            if (g_step) step(STEP_REPORTER, ST_FAIL, TR(L"Crash reporter could not be started"));
            else say(L"the crash reporter could not be started (%lu)\n", GetLastError());
        }
    };
    // Once the game runs: the reporter gives up after 10 minutes without a game, so a start that sat long in CA's or
    // Feral's launcher had none (9 Nov 2026: "No RTW process seen in 10 minutes", the game ran unwatched). Started
    // again if it is gone.
    auto reporter_again = [&] { if (rep_on && !reporter_running()) reporter_start(true); };
    if (!rep_on) step(STEP_REPORTER, ST_INFO, TR(L"Crash reporter off"));
    else reporter_start(false);
    DWORD pid = find_game();
    bool started = false;
    if (pid) {
        say(L"the game is already running (game switches: next start)\n");
        step(STEP_STEAM, ST_OK, TR(L"The game is already running"));
    } else {
        {
            wchar_t ini[MAX_PATH], nm[16] = {}, gl[16] = {};
            swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
            GetPrivateProfileStringW(L"launcher", L"skip_intro_movies", L"on", nm, 16, ini);
            GetPrivateProfileStringW(L"launcher", L"game_logging", L"on", gl, 16, ini);
            ensure_switches(_wcsicmp(nm, L"off") != 0, _wcsicmp(gl, L"off") != 0);
        }
        // always through Steam, exactly like Steam's Play button (start=direct taken out 29 Oct 2026, see 2. above)
        if (running(L"FeralCefSubprocess.exe"))
            say(L"note - a FeralCefSubprocess.exe from an earlier game start is still running; if Feral's\n"
                    L"  window stays black, end it in Task Manager and start again\n");
        say(L"starting ROME REMASTERED through Steam\n");
        step(STEP_STEAM, ST_BUSY, TR(L"Starting the game through Steam (press Play if CA's launcher opens)"));
        ShellExecuteW(nullptr, L"open", L"steam://rungameid/885970", nullptr, nullptr, SW_SHOWNORMAL);
        started = true;
        outf(L"  (if CA's launcher opens, press Play there)\n");
        for (int i = 0; i < 1200 && !(pid = find_game()); i++) Sleep(500);
        if (!pid) {
            outf(L"  the game did not start within 10 minutes\n");
            step(STEP_STEAM, ST_FAIL, TR(L"The game did not start within 10 minutes"));
            return 1;
        }
        step(STEP_STEAM, ST_OK, TR(L"Game started through Steam"));
    }
    reporter_again();
    {
        wchar_t ini[MAX_PATH], aw[16] = {};
        swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
        GetPrivateProfileStringW(L"launcher", L"ai_watch", L"on", aw, 16, ini);
        if (_wcsicmp(aw, L"off") != 0) start_aiwatch(dir);
    }
    // wait until the process has its system modules mapped, then load the DLL
    for (int i = 0; i < 120 && !module_loaded(pid, L"kernel32.dll"); i++) Sleep(250);
    if (started && !speed) {   // reshade=on (dev): ReShade now, before Feral's window can be clicked
        wchar_t ini[MAX_PATH], rs[16] = {};
        swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
        GetPrivateProfileStringW(L"rtwturbo", L"reshade", L"off", rs, 16, ini);
        if (_wcsicmp(rs, L"on") == 0) {
            const long r = preload_reshade(pid, dir);
            outf(r == 1 ? L"  ReShade loaded at the game's start (reshade folder)\n"
                 : r == 0 ? L"  ReShade was already in the game\n"
                 : L"  ReShade could NOT be loaded at the game's start (rsload %ld) - Turbo tries again when it loads\n", r);
        }
    }
    bool early = false;   // loaded at once (Feral's window off): retried below if the first try does not take
    if (started && feral_window_off()) {
        early = true;
        // Feral's options window switched off in Feral's own prefs (GameOptionsDialogShouldShow 0; user 24 Nov 2026, this
        // PC: "heck both" launchers): no window to wait for, and the game goes straight on to make its D3D11 device -
        // the DLL has to be in before that, so it is loaded as soon as the process has settled a moment.
        outf(L"  Feral's options window is off - loading at once\n");
        step(STEP_FERAL, ST_OK, TR(L"Feral's window is off"));
        // 24 Nov 2026 night test: a load 0.3 s after the process appeared did not always take (no rtwturbo.dll in the
        // game, nothing logged) - wait until the process has its system DLLs (its loader is running), at most 5 s
        for (int i = 0; i < 50 && find_game() == pid && !(module_loaded(pid, L"kernel32.dll") && module_loaded(pid, L"user32.dll")); i++)
            Sleep(100);
        Sleep(200);
        if (find_game() != pid) { outf(L"  the game closed\n"); step(STEP_FERAL, ST_FAIL, TR(L"The game closed")); return 1; }
        reporter_again();
    } else if (started) {
        // Load it only once Feral's window is up and has had a few seconds to draw: loading it into the
        // process at the very start left Feral's window black on a tester's PC, while loading it into
        // an already-running game (Steam start + RRTurbo) works there (2026-10-05). The DLL waits for
        // the campaign data anyway, so nothing is lost but a few seconds of the file prefetch.
        outf(L"  waiting for Feral's window...\n");
        step(STEP_FERAL, ST_BUSY, TR(L"Waiting for Feral's window"));
        // 20 Nov 2026 (start-up profile): the wait was 3 s of Feral's window (6 polls of 0.5 s) - a player who clicks PLAY
        // within ~3.5 s started the game before Turbo was in, so its start-up fixes (doc_files, boot_fs, parallel reads)
        // missed PLAY -> game window (15.8 s measured). [launcher] feral_wait_ms (default 500): how long Feral's window
        // must have been up before the DLL is loaded, polled every 100 ms; 3000 = the old wait.
        wchar_t fini[MAX_PATH];
        swprintf_s(fini, L"%s\\rtwturbo.ini", dir.c_str());
        int need = int(GetPrivateProfileIntW(L"launcher", L"feral_wait_ms", 500, fini)) / 100;
        if (need < 1) need = 1;
        if (need > 100) need = 100;
        int shown = 0;
        for (int i = 0; i < 1200 && shown < need && find_game() == pid; i++) {
            if (has_window(pid)) shown++;
            Sleep(100);
        }
        if (find_game() != pid) { outf(L"  the game closed\n"); step(STEP_FERAL, ST_FAIL, TR(L"The game closed")); return 1; }
        step(STEP_FERAL, ST_OK, TR(L"Feral's window is up"));
        {
            int cap = int(GetPrivateProfileIntW(L"launcher", L"settle_max_ms", 8000, fini));
            if (cap > 0) outf(L"  game settled after %d ms\n", settle(pid, cap > 30000 ? 30000 : cap));
        }
        reporter_again();   // one that was just giving up as the game appeared
    }
    if (g_packed) upscaler_runtimes(dir);    // NVIDIA's or AMD's runtime for this PC, newest (upscaler.inc)
    dlss5_dll(dir);                           // dlss5=on: NVIDIA's nvngx_dlssnr.dll from the player's own games (dlss5.inc)
    std::wstring have = turbo_module(pid);   // nothing more is loaded into a game that has a Turbo DLL already
    if (!have.empty()) {
        outf(L"  %s is already loaded in this game - nothing else loaded (a second Turbo DLL would crash it; close\n"
             L"  the game to start it with this one)\n", have.c_str());
        step(STEP_LOAD, ST_INFO, TRF(L"{1} is already in this game - nothing else loaded", have));
        return 0;
    }
    step(STEP_LOAD, ST_BUSY, TRF(L"Loading {1}", g_brand));
    Sleep(500);
    {   // USER 20 Nov 2026: only a genuine Steam copy of the game, no cheat tools (../shared/genuine.h; the DLL checks too
        // and keeps watching, so a failed snapshot here just leaves the verdict to it)
        // retried for up to 15 s (25 Nov 2026: most starts in a row were refused although the same check passed seconds
        // later on the running game - Steam's DLLs were not loaded yet when the game "settled"); a cheat tool or a
        // non-Steam copy still fails, only after the retries
        std::vector<std::wstring> mods = module_paths(pid);
        genuine::Result r = mods.empty() ? genuine::Result() : genuine::check(mods.front(), mods);
        for (int tries = 0; !mods.empty() && !r.ok && tries < 30 && find_game() == pid; tries++) {
            Sleep(500);
            mods = module_paths(pid);
            if (!mods.empty()) r = genuine::check(mods.front(), mods);
        }
        if (!mods.empty()) {
            if (!r.ok) {
                outf(L"  %s not loaded: %s\n", g_brand, r.why.c_str());
                step(STEP_LOAD, ST_FAIL, genuine::message(r, g_brand));
                return 1;
            }
        }
    }
    // The DLLs verify they came from a package signed with Tarnholm's key (payload-side, not in this launcher's
    // source). They need to know which packed exe this run came from, so the launcher publishes its own path in a
    // shared mapping named after the game's process id; a DLL reads it when it loads. The handle stays open until
    // LoadLibrary has returned in the game. Nothing secret: it is only this exe's own path.
    HANDLE host_map = nullptr;
    {
        wchar_t me[2 * MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, me, DWORD(sizeof me / sizeof *me));
        if (n && n < sizeof me / sizeof *me) {
            wchar_t nm[64];
            swprintf_s(nm, L"Local\\RRTurbo.host.%lu", pid);
            const DWORD bytes = DWORD((n + 1) * sizeof(wchar_t));
            host_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, bytes, nm);
            if (host_map) {
                if (void* v = MapViewOfFile(host_map, FILE_MAP_WRITE, 0, 0, 0)) {
                    memcpy(v, me, bytes);
                    UnmapViewOfFile(v);
                }
            }
        }
    }
    // speed-ups only: the DLL looks for this event (named after the game's process id) when it loads; the handle
    // stays open until LoadLibrary has returned in the game
    HANDLE speed_ev = nullptr;
    if (speed) {
        wchar_t ev[64];
        swprintf_s(ev, L"Local\\RRTurbo.speed.%lu", pid);
        speed_ev = CreateEventW(nullptr, TRUE, FALSE, ev);
        if (!speed_ev) {
            outf(L"  could not set up the speed-ups-only mode (%lu) - not loading\n", GetLastError());
            step(STEP_LOAD, ST_FAIL, TR(L"Could not set up the speed-ups-only mode"));
            return 1;
        }
    }
#ifdef RRT_DEV_EXTRAS
    dev_before_turbo(pid, dir, speed);
#endif
    g_open_err = 0;
    bool ok = inject(pid, dll) && (g_load_exit != 0 || module_loaded_wait(pid, L"rtwturbo.dll"));
    for (int attempt = 1; early && !ok && attempt <= 3 && find_game() == pid; attempt++) {   // the early load: try again
        Sleep(500);
        g_open_err = 0;
        outf(L"  rtwturbo.dll not in the game yet - trying again (%d)\n", attempt);
        ok = module_loaded(pid, L"rtwturbo.dll") ||
             (inject(pid, dll) && (g_load_exit != 0 || module_loaded_wait(pid, L"rtwturbo.dll")));
    }
    if (speed_ev) CloseHandle(speed_ev);
    if (host_map) CloseHandle(host_map);
    if (!ok && game_elevated_over_us(pid)) {
        outf(L"  rtwturbo.dll could NOT be loaded: the game runs as administrator and %s does not.\n"
             L"  Steam (or the game) is set to run as administrator - turn that off, or start %s as administrator too.\n",
             g_brand, g_brand);
        step(STEP_LOAD, ST_FAIL, TRF(L"The game runs as administrator - start {1} as administrator too, or run Steam normally", g_brand));
        return 1;
    }
    if (ok) {
        outf(speed ? L"  rtwturbo.dll loaded, speed-ups only - see rtwturbo_dll.log next to it\n"
                   : L"  rtwturbo.dll loaded - see rtwturbo_dll.log next to it\n");
        step(STEP_LOAD, ST_OK, speed && wcscmp(g_brand, L"Speedo") != 0 ? TRF(L"{1} loaded (speed-ups only)", g_brand) : TRF(L"{1} loaded", g_brand));
        return 0;
    }
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {   // the file itself is gone: quarantined
        outf(L"  rtwturbo.dll could NOT be loaded: the file was removed (anti-virus) - see README.txt\n");
        step(STEP_LOAD, ST_FAIL, TR(L"rtwturbo.dll was removed by an anti-virus - see README.txt"));
        return 1;
    }
    outf(L"  rtwturbo.dll could NOT be loaded (anti-virus? see README.txt)\n");
    step(STEP_LOAD, ST_FAIL, TR(L"rtwturbo.dll could not be loaded (anti-virus? see README.txt)"));
    return 1;
}
