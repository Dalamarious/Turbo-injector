// --- settings window (29 Oct 2026) ----------------------------------------------------------------------------------
// User: "a tiny launcher for turbo and speedo, so modders and people can enable and disable features". RRTurbo.exe /
// Speedo.exe open it before the game starts ([launcher] window=off skips it, Shift held shows it anyway, --play never):
// every setting of rtwturbo_settings.tsv (guide/make_settings_list.py, made with MODDING_GUIDE.html from the same
// sources) in its group. Two kinds of target:
//   - my settings: the player's rtwturbo.ini next to this exe ([rtwturbo] and [launcher]). A row an enabled mod sets
//     shows the mod's value while the player's equals the shipped one (modini.cpp: the player wins with a change).
//   - a mod: <mod folder>\rtwturbo_mod.ini, for the mods in Feral's Rome.json or any folder. Only what the mod sets is
//     in the file; the player-only (machine / speed) settings are not shown, as the DLL ignores them there.
// Files are edited line by line (comments, order and line ends stay) and written on Save / PLAY through a temporary
// file. PLAY closes the window and the console start in wmain runs as before. This file: the list, the ini files and
// the command line; settings_view.inc: the window (drawn in Provincia's style). Without the window:
//   --set key=value ... [--unset key ...] [--mod <folder>]   writes the player's ini (or the mod's), checked like a click
//   --shot <png> [--full] [--target N] [--search text] [--select key] [--hover key] [--group id] [--ask]   a picture
#include <commctrl.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <set>
#include <windowsx.h>
#include <algorithm>
#include <cwchar>
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")

namespace ui {

static std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}
static std::wstring lower(std::wstring s) { for (auto& c : s) c = towlower(c); return s; }
static bool ieq(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
static std::vector<std::wstring> split(const std::wstring& s, wchar_t sep) {
    std::vector<std::wstring> v;
    size_t i = 0;
    for (size_t j; (j = s.find(sep, i)) != std::wstring::npos; i = j + 1) v.push_back(s.substr(i, j - i));
    v.push_back(s.substr(i));
    return v;
}
static bool read_bytes(const std::wstring& path, std::string& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char buf[65536];
    out.clear();
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
    fclose(f);
    return true;
}
static bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---- an ini file edited in place, every other line kept byte for byte. Read as the DLL reads it: the player's
// rtwturbo.ini as GetPrivateProfileString does (section / key without case, value trimmed to the end of the line,
// quotes taken off); a mod's rtwturbo_mod.ini as modini.cpp ini_pairs does (mod = true: "#" lines are comments too,
// "key = on   ; why" is "on", quotes stay) - and a rewritten mod line keeps its "; why" and its spacing.
struct IniText {
    std::wstring path;
    std::vector<std::string> lines;
    std::string nl = "\r\n", bom;
    bool found = false, mod = false;

    bool load(const std::wstring& p, bool mod_file = false) {
        path = p;
        mod = mod_file;
        lines.clear();
        std::string s;
        found = read_bytes(p, s);
        if (!found) return false;
        if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) { bom = s.substr(0, 3); s = s.substr(3); }
        nl = s.find("\r\n") != std::string::npos || s.find('\n') == std::string::npos ? "\r\n" : "\n";
        size_t i = 0;
        for (size_t j; (j = s.find('\n', i)) != std::string::npos; i = j + 1)
            lines.push_back(s.substr(i, j - i - (j > i && s[j - 1] == '\r' ? 1 : 0)));
        if (i < s.size()) lines.push_back(s.substr(i));
        return true;
    }
    static std::wstring section_of(const std::string& l) {   // "" when the line is no [section]
        std::wstring w = trim(wide(l));
        if (w.size() < 2 || w[0] != L'[') return L"";
        size_t e = w.find(L']');
        return e == std::wstring::npos ? L"" : lower(trim(w.substr(1, e - 1)));
    }
    bool key_of(const std::string& l, std::wstring& key, std::wstring& value) const {
        std::wstring w = wide(l);
        std::wstring t = trim(w);
        if (t.empty() || t[0] == L';' || t[0] == L'[' || (mod && t[0] == L'#')) return false;
        size_t eq = w.find(L'=');
        if (eq == std::wstring::npos) return false;
        key = trim(w.substr(0, eq));
        value = w.substr(eq + 1);
        if (mod) value = value.substr(0, value.find(L';'));
        value = trim(value);
        if (!mod && value.size() >= 2 && value.front() == L'"' && value.back() == L'"') value = value.substr(1, value.size() - 2);
        return !key.empty();
    }
    int find(const std::wstring& sec, const std::wstring& key, int* sec_line = nullptr) const {
        bool in = false;
        if (sec_line) *sec_line = -1;
        for (int i = 0; i < int(lines.size()); i++) {
            std::wstring s = section_of(lines[i]);
            if (!s.empty()) { in = s == sec; if (in && sec_line && *sec_line < 0) *sec_line = i; continue; }
            std::wstring k, v;
            if (in && key_of(lines[i], k, v) && ieq(k, key)) return i;
        }
        return -1;
    }
    bool get(const std::wstring& sec, const std::wstring& key, std::wstring& value) const {
        int i = find(sec, key);
        if (i < 0) return false;
        std::wstring k;
        key_of(lines[i], k, value);
        return true;
    }
    std::vector<std::pair<std::wstring, std::wstring>> keys(const std::wstring& sec) const {
        std::vector<std::pair<std::wstring, std::wstring>> out;
        bool in = false;
        for (auto& l : lines) {
            std::wstring s = section_of(l);
            if (!s.empty()) { in = s == sec; continue; }
            std::wstring k, v;
            if (in && key_of(l, k, v)) out.emplace_back(lower(k), v);
        }
        return out;
    }
    void set(const std::wstring& sec, const std::wstring& key, const std::wstring& value) {
        int sl = -1, i = find(sec, key, &sl);
        if (i >= 0) {   // the line as it is written up to "=" and its spacing, the new value, a mod line's "; why"
            std::string& l = lines[i];
            size_t eq = l.find('=');
            std::string after = l.substr(eq + 1), tail;
            std::string lead = after.substr(0, after.find_first_not_of(" \t") == std::string::npos ? 0 : after.find_first_not_of(" \t"));
            size_t c = mod ? after.find(';') : std::string::npos;
            if (c != std::string::npos) {
                size_t cs = after.find_last_not_of(" \t", c ? c - 1 : 0);
                cs = cs == std::string::npos || cs >= c ? c : cs + 1;
                tail = after.substr(cs);
                if (tail.empty() || (tail[0] != ' ' && tail[0] != '\t')) tail = "   " + tail;
            }
            l = l.substr(0, eq + 1) + lead + narrow(value) + tail;
            return;
        }
        std::string line = narrow(key) + "=" + narrow(value);
        if (sl < 0) {
            if (!lines.empty() && !trim(wide(lines.back())).empty()) lines.push_back("");
            lines.push_back("[" + narrow(sec) + "]");
            lines.push_back(line);
            return;
        }
        int end = sl;   // after the section's last non-blank line
        for (int j = sl + 1; j < int(lines.size()) && section_of(lines[j]).empty(); j++)
            if (!trim(wide(lines[j])).empty()) end = j;
        lines.insert(lines.begin() + end + 1, line);
    }
    void remove(const std::wstring& sec, const std::wstring& key) {
        int i = find(sec, key);
        if (i >= 0) lines.erase(lines.begin() + i);
    }
    bool save(DWORD* err) {
        std::string s = bom;
        for (auto& l : lines) s += l + nl;
        std::wstring tmp = path + L".new";
        FILE* f = nullptr;
        *err = 0;
        if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) { *err = GetLastError(); return false; }
        bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
        ok = fclose(f) == 0 && ok;
        if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            *err = GetLastError();
            DeleteFileW(tmp.c_str());
            return false;
        }
        found = true;
        return true;
    }
};

// ---- Feral's enabled-mods list (Rome.json), read as modini.cpp reads it: "local" by location, "steam" by workshop id
struct Json {
    enum T { NUL, LIT, STR, ARR, OBJ } t = NUL;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;
    const Json* get(const char* k) const { for (auto& p : o) if (p.first == k) return &p.second; return nullptr; }
};
struct JsonParser {
    const std::string& x;
    size_t i = 0;
    bool bad = false;
    void ws() { while (i < x.size() && isspace(static_cast<unsigned char>(x[i]))) i++; }
    bool eat(char c) { ws(); if (i < x.size() && x[i] == c) { i++; return true; } return false; }
    Json value(int depth = 0) {
        Json j;
        ws();
        if (i >= x.size() || depth > 32) { bad = true; return j; }
        if (eat('{')) {
            j.t = Json::OBJ;
            if (eat('}')) return j;
            do {
                Json k = value(depth + 1);
                if (k.t != Json::STR || !eat(':')) { bad = true; return j; }
                j.o.emplace_back(k.s, value(depth + 1));
            } while (!bad && eat(','));
            if (!eat('}')) bad = true;
        } else if (eat('[')) {
            j.t = Json::ARR;
            if (eat(']')) return j;
            do j.a.push_back(value(depth + 1)); while (!bad && eat(','));
            if (!eat(']')) bad = true;
        } else if (x[i] == '"') {
            j.t = Json::STR;
            for (i++; i < x.size() && x[i] != '"'; i++) {
                if (x[i] != '\\' || i + 1 >= x.size()) { j.s += x[i]; continue; }
                char e = x[++i];
                if (e == 'u' && i + 4 < x.size()) {   // \uXXXX as UTF-8 (paths are plain UTF-8 in Feral's file)
                    unsigned c = strtoul(x.substr(i + 1, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (c < 0x80) j.s += char(c);
                    else if (c < 0x800) { j.s += char(0xC0 | c >> 6); j.s += char(0x80 | (c & 63)); }
                    else { j.s += char(0xE0 | c >> 12); j.s += char(0x80 | (c >> 6 & 63)); j.s += char(0x80 | (c & 63)); }
                } else {
                    j.s += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
                }
            }
            if (i >= x.size()) bad = true;
            i++;
        } else {
            size_t b = i;
            while (i < x.size() && !strchr(",}] \t\r\n", x[i])) i++;
            j.t = Json::LIT;
            j.s = x.substr(b, i - b);
            if (b == i) bad = true;
        }
        return j;
    }
};

struct Target { std::wstring label, name, root; bool mod = false, enabled = false; };   // enabled = in Rome.json

static std::wstring feral_dir() {
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return L"";
    return std::wstring(local) + L"\\Feral Interactive\\Total War ROME REMASTERED";
}

static std::vector<Target> enabled_mods() {
    std::vector<std::pair<int, Target>> mods;
    std::string js;
    if (!read_bytes(feral_dir() + L"\\Mods\\Metadata\\Enabled Mods\\Rome.json", js)) return {};
    JsonParser p{js};
    Json root = p.value();
    if (p.bad || root.t != Json::OBJ) return {};
    auto order_of = [](const Json& e) { const Json* o = e.get("order"); return o && o->t == Json::LIT ? atoi(o->s.c_str()) : 1000; };
    if (const Json* loc = root.get("local"))
        for (const Json& e : loc->a) {
            const Json* l = e.get("location");
            if (!l || l->t != Json::STR) continue;
            std::wstring r = wide(l->s);
            while (!r.empty() && (r.back() == L'\\' || r.back() == L'/')) r.pop_back();
            size_t s = r.find_last_of(L"\\/");
            Target t;
            t.name = s == std::wstring::npos ? r : r.substr(s + 1);
            t.root = r;
            t.mod = t.enabled = true;
            mods.push_back({order_of(e), t});
        }
    if (const Json* st = root.get("steam")) {
        std::wstring exe = find_game_exe(), apps;
        size_t k = lower(exe).rfind(L"\\steamapps\\");
        if (k != std::wstring::npos) apps = exe.substr(0, k + 10);
        for (const Json& e : st->a) {
            const Json* id = e.get("workshopid");
            if (!id || id->s.empty() || apps.empty()) continue;
            Target t;
            t.name = L"workshop " + wide(id->s);
            t.root = apps + L"\\workshop\\content\\885970\\" + wide(id->s);
            t.mod = t.enabled = true;
            mods.push_back({order_of(e), t});
        }
    }
    std::stable_sort(mods.begin(), mods.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<Target> out;
    for (auto& m : mods) out.push_back(m.second);
    return out;
}

// ---- the list
struct Group { std::wstring id, title, intro; bool collapsed = true; };
struct Setting {
    std::wstring section, key, group, kind, shipped, speed, values, what, note;
    std::vector<std::wstring> choices;   // bool: [checked, unchecked]
    std::vector<std::wstring> labels;    // what a choice's pill shows, when not the value itself (language)
    bool player_only = false, speed_forced = false;
    bool in_file = false;                // the target file's own line
    std::wstring file;
    bool pending = false, pend_remove = false;   // an edit not saved yet
    std::wstring pend;
    std::wstring mod_val, mod_name;      // my settings: what an enabled mod sets
    std::wstring local_val;              // rtwturbo_local.ini on this PC
};

static std::vector<Group> g_groups;
static std::vector<Setting> g_set;
// "P key value" lines: Speedo's value for each [rtwturbo] key the speed-ups-only mode leaves on but Speedo's package
// sets otherwise (make_zip.speedo_preset). Switch to Speedo (settings_view.inc speedo_switch) writes them.
static std::vector<std::pair<std::wstring, std::wstring>> g_speedo_preset;

// The language row (28 Nov 2026, l10n.h): auto, en and every lang\<code> folder next to the exe, by its own name.
// A translation's pill shows its share done ("Deutsch 64 %"); en and auto show none (translate.inc).
static Setting* by_key(const std::wstring& key);
#include "translate.inc"
static void language_choices(Setting& t, const std::wstring& dir) {
    t.kind = L"choice";
    t.choices = {L"auto", L"en"};
    t.labels = {TRN(L"Windows"), L"English"};
    l10n::Table* en = l10n::read_folder(tr_root(dir), L"en");
    for (auto& l : l10n::list(dir)) {
        std::wstring label = l.second;
        TrStats st = tr_stats(en, dir, l.first);
        if (st.ok && st.total) label += L" " + std::to_wstring(st.percent()) + L" %";
        t.choices.push_back(l.first);
        t.labels.push_back(label);
    }
    delete en;
}
static std::wstring choice_label(const Setting& s, size_t k) {
    return TR(k < s.labels.size() ? s.labels[k] : s.choices[k]);
}

static bool load_list(const std::wstring& path) {
    std::string s;
    if (!read_bytes(path, s)) return false;
    for (auto& raw : split(wide(s), L'\n')) {
        std::wstring l = raw;
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        auto f = split(l, L'\t');
        if (f[0] == L"G" && f.size() >= 4) g_groups.push_back({f[1], f[2], f[3]});
        if (f[0] == L"P" && f.size() >= 3) g_speedo_preset.push_back({f[1], f[2]});
        if (f[0] != L"S" || f.size() < 12) continue;
        Setting t;
        t.section = f[1]; t.key = f[2]; t.group = f[3]; t.kind = f[4];
        if (!f[5].empty()) t.choices = split(f[5], L'|');
        t.shipped = f[6];
        t.player_only = f[7].find(L'p') != std::wstring::npos;
        t.speed_forced = f[7].find(L's') != std::wstring::npos;
        t.speed = f[8]; t.values = f[9]; t.what = f[10]; t.note = f[11];
        if (t.kind != L"text" && t.choices.size() < 2) t.kind = L"text";
        if (ieq(t.key, L"language")) language_choices(t, path.substr(0, path.find_last_of(L'\\')));
        g_set.push_back(t);
    }
    if (!g_set.empty() && !by_key(L"language")) {   // a list made before the setting (1.1.2): the row all the same
        Setting t;
        t.section = L"launcher"; t.key = L"language"; t.group = L"launcher"; t.shipped = L"auto"; t.player_only = true;
        t.values = TRN(L"auto, en or a language folder");
        t.what = TRN(L"The language of this window and of the panels Turbo adds to the game: auto = Windows' language when "
                     L"there is a translation for it. Applies here at once, in the game at its next start.");
        language_choices(t, path.substr(0, path.find_last_of(L'\\')));
        g_set.push_back(t);
    }
    return !g_set.empty();
}

static Setting* by_key(const std::wstring& key) {
    for (auto& s : g_set) if (ieq(s.key, key)) return &s;
    return nullptr;
}

// A typed value against the setting's "values" text: numbers where it names numbers, the range where it gives one
// (unless it says what happens outside: "else", "below"). Other texts are taken as typed.
static bool valid(const Setting& s, const std::wstring& v, std::wstring& why, bool mod_file) {
    if (mod_file && v.find(L';') != std::wstring::npos) { why = s.key + TR(L": no ; in a mod's file (it starts a comment there)"); return false; }
    if (s.kind != L"text") {
        for (auto& c : s.choices) if (ieq(c, v)) return true;
        why = s.key + TRF(L": one of {1}", TR(s.values));
        return false;
    }
    if (v.find_first_of(L"\t\r\n") != std::wstring::npos) { why = TR(L"one line only"); return false; }
    std::wstring h = s.values;
    bool off_ok = h.compare(0, 7, L"off or ") == 0;
    if (off_ok) h = h.substr(7);
    bool whole = h.compare(0, 12, L"whole number") == 0;
    double lo = 0, hi = 0;
    wchar_t dots[4] = {};
    int got = swscanf_s(h.c_str(), L"%lf %3[.] %lf", &lo, dots, unsigned(std::size(dots)), &hi);
    bool range = got == 3 && wcscmp(dots, L"..") == 0;
    size_t sp = h.find(L' ');
    std::wstring rest = sp == std::wstring::npos ? L"" : h.substr(sp);
    bool more = !range && got >= 1 && (rest == L" or more" || rest.compare(0, 10, L" or more (") == 0);   // "N or more"
    bool named = !range && !more && got >= 1 && rest.compare(0, 3, L" = ") == 0;                     // "0 = off", "100 = ..."
    if (!whole && !range && !more && !named) return true;
    if (off_ok && ieq(v, L"off")) return true;
    wchar_t* end = nullptr;
    double x = wcstod(v.c_str(), &end);
    if (v.empty() || *end) { why = s.key + TRF(L": a number ({1})", TR(s.values)); return false; }
    if (whole && x != double(long long(x))) { why = s.key + TR(L": a whole number"); return false; }
    if (h.find(L"else") != std::wstring::npos || h.find(L"below") != std::wstring::npos) return true;
    if ((range && (x < lo || x > hi)) || (more && x < lo)) { why = s.key + L": " + TR(s.values); return false; }
    return true;
}

}  // namespace ui

// The list next to this exe: no list (an older folder, a test copy) = no window, the game starts as before.
static bool settings_list_here(const std::wstring& dir) { return ui::exists(dir + L"\\rtwturbo_settings.tsv"); }

// --set key=value ... [--unset key ...] [--mod <folder>]: the player's rtwturbo.ini (or <folder>\rtwturbo_mod.ini),
// each value checked as the window checks it
static int settings_cli(const std::wstring& dir, int argc, wchar_t** argv) {
    if (!ui::load_list(dir + L"\\rtwturbo_settings.tsv")) { wprintf(L"no rtwturbo_settings.tsv next to the exe\n"); return 1; }
    std::wstring mod;
    for (int i = 1; i + 1 < argc; i++) if (_wcsicmp(argv[i], L"--mod") == 0) mod = argv[i + 1];
    while (!mod.empty() && (mod.back() == L'\\' || mod.back() == L'/')) mod.pop_back();
    {   // the package's lock (Speedo: [launcher] modder_settings=off)
        ui::IniText own;
        std::wstring v;
        own.load(dir + L"\\rtwturbo.ini");
        if (own.get(L"launcher", L"modder_settings", v) && ui::ieq(v, L"off")) {
            wprintf(L"the settings of this package are locked ([launcher] modder_settings=off) - nothing written\n");
            return 1;
        }
    }
    std::wstring path = mod.empty() ? dir + L"\\rtwturbo.ini" : mod + L"\\rtwturbo_mod.ini";
    ui::IniText f;
    bool had = f.load(path, !mod.empty());
    if (!had && !mod.empty()) f.lines = {"[rtwturbo]"};
    int bad = 0, done = 0;
    for (int i = 1; i + 1 < argc; i++) {
        bool set = _wcsicmp(argv[i], L"--set") == 0, unset = _wcsicmp(argv[i], L"--unset") == 0;
        if (!set && !unset) continue;
        std::wstring a = argv[++i], key = a, val;
        size_t eq = a.find(L'=');
        if (set) {
            if (eq == std::wstring::npos) { wprintf(L"  %s: key=value expected\n", a.c_str()); bad++; continue; }
            key = ui::trim(a.substr(0, eq));
            val = ui::trim(a.substr(eq + 1));
        }
        ui::Setting* s = ui::by_key(key);
        std::wstring why;
        if (!s) { wprintf(L"  %s: no such setting\n", key.c_str()); bad++; continue; }
        if (!mod.empty() && s->player_only) { wprintf(L"  %s: only a player's own rtwturbo.ini sets this\n", key.c_str()); bad++; continue; }
        if (set && !ui::valid(*s, val, why, !mod.empty())) { wprintf(L"  %s\n", why.c_str()); bad++; continue; }
        if (set) f.set(s->section, s->key, val);
        else f.remove(s->section, s->key);
        wprintf(set ? L"  %s=%s\n" : L"  %s taken out%s\n", s->key.c_str(), val.c_str());
        done++;
    }
    if (bad) { wprintf(L"nothing written (%d error%s)\n", bad, bad == 1 ? L"" : L"s"); return 1; }
    DWORD e = 0;
    if (done && !f.save(&e)) { wprintf(L"could not write %s (error %lu)\n", path.c_str(), e); return 1; }
    wprintf(L"%s: %d setting%s written\n", path.c_str(), done, done == 1 ? L"" : L"s");
    return 0;
}

#include "update.inc"
#include "reshade.inc"   // the ReShade card (settings_view.inc)
#include "risaddon.inc"  // Swagger's RIS graphics add-on beside it (the same card)
#include "doctor.inc"    // the install doctor: the mod setup checked before PLAY (its card: settings_view.inc)
#include "settings_view.inc"
