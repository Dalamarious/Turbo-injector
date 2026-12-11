// Install doctor (22 Nov 2026): before the game starts, the launcher looks at the player's mod setup and says in plain
// English what is wrong with it - one card in the window (settings_view.inc doctor_card), the console lines without
// the window. Read-only: it never moves, renames or deletes a file (user rule: scripts never delete).
//
// Why: a player (bloodybaker, 20 Nov 2026) had the RIS hotfix descr_geography.db in the wrong folder and got 200x
// "n < N Failed / checked array access" in every battle load; nothing told him the file was not read.
//
// The checks, over the mods ticked in Feral's Rome.json (settings_ui.inc enabled_mods(): index 0 = top = wins) and the
// game's own data (<game>\Contents\Resources\Data\data, loose files):
//   1. wrong folder: a game data file in a mod's main folder (next to modinfo.json, not in data\); data\data\ or a
//      mod unpacked one folder too deep (<mod>\<x>\data\); a root-level data file (one the game reads from data\,
//      data\text\ or data\world\maps\base\ only) in some other folder of data\ (campaign folders excepted - they may
//      hold their own copies); game data files loose in the My Mods folder itself; a changed file in the game's own
//      data that a ticked mod ships too (the mod's copy wins, so the change does nothing).
//   2. _turbo copies (turbodata.cpp's rule: <name>_turbo.txt next to <name>.txt, or in a mod above the one holding
//      <name>.txt; ui_overrides\menu\*.xml / ui_overrides\*.pos too, menutrim.cpp): a _turbo copy whose plain file is
//      in no ticked mod at or below it nor in the game's data (never read), and a plain file much newer than the
//      _turbo copy the game reads in its place under Turbo (a hotfix dropped in is ignored under Turbo). Skipped in
//      the speed-ups-only modes and with turbo_data=off: no _turbo file is read then.
//   3. RIS version: read from a ticked RIS's modinfo.json "Mod Name" ("[PublicBETA] RIS 0.7.0 v7.26",
//      "RTR: Imperium Surrectum 0.7.0"; else the highest changelog\<x.y.z>.txt). No card for an older or newer RIS on
//      its own (user 23 Nov 2026: playing an old RIS is the player's choice) - only a MIX is a problem: two RIS copies
//      ticked together, named with both versions under check 4. --doctor prints the version.
//   5. RR Turbo's own folder is write-protected (Program Files, needs admin): settings, logs and updates cannot be
//      saved there (Discord 24 Nov 2026: a player's update failed with "cannot write next to the exe"). The probe is
//      a hidden temp file opened delete-on-close, so nothing stays behind. Shown first.
//   4. the same mod ticked twice (local + Workshop): the same folder (symlinks resolved), two RIS main mods, the same
//      name, a local copy's modinfo Workshop ID ticked as a Workshop item, or two mods sharing >= 90 % of the larger
//      one's top-level data entries. Also: a ticked mod whose folder is gone.
// [launcher] install_doctor=on|off (default on). --doctor prints every finding (and the time each check took) without
// the window; --doctor-mods <folder;folder;...> / --doctor-game <data folder> give another mod list (tests).
// C++14: the launcher builds without /std:c++17.
#include <array>
#include <unordered_map>
#include <unordered_set>

namespace doctor {

static const wchar_t* RIS_WORKSHOP_ID = L"3535851864";   // RIS 0.7 public beta: RIS main even without "RIS" in the name
// a plain file this much newer than its _turbo copy = the _turbo copy is out of date (git checkouts and Workshop
// downloads move both by minutes, never by days)
static const double STALE_DAYS = 2.0;

struct Mod {
    std::wstring root, name, label;   // label: what the card calls it ("RIS 0.7.0 (Workshop)")
    std::wstring wsid;                // the Workshop item id when ticked from the Workshop
    bool workshop = false;
};
struct Finding {
    int check;              // 1-5 as above
    std::wstring text;      // the sentence a player reads
};
struct Report {
    std::vector<Finding> found;
    std::vector<std::wstring> notes;   // --doctor's own lines (counts, times, what was skipped)
};

using Index = std::unordered_map<std::wstring, unsigned long long>;   // lower-case data\... path -> last write

static unsigned long long ft64(const FILETIME& t) { return (unsigned long long)t.dwHighDateTime << 32 | t.dwLowDateTime; }
static double days(unsigned long long a, unsigned long long b) { return (double(a) - double(b)) / 864e9; }
static bool ends(const std::wstring& s, const wchar_t* e) {
    size_t n = wcslen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}
static bool is_dir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool is_file(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
// one folder's entries: name, is folder, last write
struct Entry { std::wstring name; bool dir; unsigned long long t; };
static std::vector<Entry> list(const std::wstring& dir) {
    std::vector<Entry> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        v.push_back({fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, ft64(fd.ftLastWriteTime)});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}
// every file under root\rel (rel = "data"), keys lower case relative to root
static void walk(const std::wstring& root, const std::wstring& rel, Index& out, int depth = 0) {
    if (depth > 24) return;
    for (const Entry& e : list(root + L"\\" + rel)) {
        std::wstring r = rel + L"\\" + ui::lower(e.name);
        if (e.dir) walk(root, r, out, depth + 1);
        else out[r] = e.t;
    }
}
static std::wstring dir_of(const std::wstring& rel) { size_t k = rel.rfind(L'\\'); return k == std::wstring::npos ? L"" : rel.substr(0, k); }
static std::wstring name_of(const std::wstring& rel) { size_t k = rel.rfind(L'\\'); return k == std::wstring::npos ? rel : rel.substr(k + 1); }
// a folder the game reads its root-level data files from (one place only)
static bool fixed_dir(const std::wstring& d) { return d == L"data" || d == L"data\\text" || d == L"data\\world\\maps\\base"; }
// the plain file a _turbo copy stands in for ("" = not a _turbo copy): turbodata.cpp (.txt anywhere) and
// menutrim.cpp (ui_overrides\menu\*.xml, ui_overrides\*.pos)
static std::wstring plain_of(const std::wstring& rel) {
    if (ends(rel, L"_turbo.txt")) return rel.substr(0, rel.size() - 10) + L".txt";
    const std::wstring d = dir_of(rel);
    if (ends(rel, L"_turbo.xml") && ends(d, L"\\ui_overrides\\menu")) return rel.substr(0, rel.size() - 10) + L".xml";
    if (ends(rel, L"_turbo.pos") && ends(d, L"\\ui_overrides")) return rel.substr(0, rel.size() - 10) + L".pos";
    return L"";
}
// the folder with symlinks / junctions resolved (My Mods entries point into C:\RIS on a team PC), lower case
static std::wstring real_path(const std::wstring& p) {
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return ui::lower(p);
    wchar_t buf[1024];
    DWORD n = GetFinalPathNameByHandleW(h, buf, 1024, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (!n || n >= 1024) return ui::lower(p);
    std::wstring r = buf;
    if (r.compare(0, 4, L"\\\\?\\") == 0) r = r.substr(4);
    while (!r.empty() && r.back() == L'\\') r.pop_back();
    return ui::lower(r);
}
// a modinfo.json field ("" = none)
static std::wstring modinfo(const std::wstring& root, const char* key) {
    std::string js;
    if (!ui::read_bytes(root + L"\\modinfo.json", js)) return L"";
    ui::JsonParser p{js};
    ui::Json j = p.value();
    if (p.bad || j.t != ui::Json::OBJ) return L"";
    const ui::Json* v = j.get(key);
    return v && (v->t == ui::Json::STR || v->t == ui::Json::LIT) ? ui::wide(v->s) : L"";
}
// the first x.y[.z] in s -> {x, y, z}; false = none
static bool version_in(const std::wstring& s, int v[3]) {
    for (size_t i = 0; i < s.size(); i++) {
        if (!iswdigit(s[i]) || (i && (iswalnum(s[i - 1]) || s[i - 1] == L'.'))) continue;
        int a = 0, b = 0, c = 0, n = 0;
        if (swscanf_s(s.c_str() + i, L"%d.%d.%d%n", &a, &b, &c, &n) == 3 || swscanf_s(s.c_str() + i, L"%d.%d%n", &a, &b, &n) == 2) {
            if (n > 0 && wcschr(s.c_str() + i, L'.') && wcschr(s.c_str() + i, L'.') < s.c_str() + i + n) {
                v[0] = a; v[1] = b; v[2] = c;
                return true;
            }
        }
    }
    return false;
}
static std::wstring vtext(const int v[3]) {
    wchar_t b[48];
    swprintf_s(b, L"%d.%d.%d", v[0], v[1], v[2]);
    return b;
}
// RIS main (not a submod): its name says RIS / Imperium Surrectum and it carries its own changelog or a version
static bool ris_main(const Mod& m, int v[3]) {
    const std::wstring n = ui::lower(m.name);
    bool ris = n.find(L"imperium surrectum") != std::wstring::npos || m.wsid == RIS_WORKSHOP_ID;
    if (!ris) {   // "RIS" as a word
        for (size_t k = n.find(L"ris"); k != std::wstring::npos && !ris; k = n.find(L"ris", k + 1))
            ris = (k == 0 || !iswalpha(n[k - 1])) && (k + 3 >= n.size() || !iswalpha(n[k + 3]));
    }
    if (!ris) return false;
    // a RIS submod (Four Romans, Light, Classic, ...) is never RIS main, even with a version in its name
    for (const wchar_t* sub : {L"four romans", L"light", L"classic", L"vanilla", L"native", L"music", L"grass"})
        if (n.find(sub) != std::wstring::npos) return false;
    v[0] = v[1] = v[2] = -1;
    if (version_in(m.name, v)) return true;
    int best[3] = {-1, -1, -1};
    for (const Entry& e : list(m.root + L"\\changelog")) {
        int t[3] = {0, 0, 0};
        if (e.dir || !version_in(e.name, t)) continue;
        if (std::lexicographical_compare(best, best + 3, t, t + 3)) std::copy(t, t + 3, best);
    }
    if (best[0] < 0) return n.find(L"four romans") == std::wstring::npos && n.find(L"light") == std::wstring::npos &&
                            n.find(L"classic") == std::wstring::npos && is_dir(m.root + L"\\changelog");
    std::copy(best, best + 3, v);
    return true;
}
// a name for "same mod?": lower case letters and digits only, without [tags], versions and "rtr"
static std::wstring same_key(const std::wstring& name) {
    std::wstring s, out;
    int depth = 0;
    for (wchar_t c : ui::lower(name)) {
        if (c == L'[' || c == L'(') depth++;
        else if ((c == L']' || c == L')') && depth) depth--;
        else if (!depth) s += c;
    }
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'v' && i + 1 < s.size() && iswdigit(s[i + 1]) && (i == 0 || !iswalpha(s[i - 1]))) continue;
        if (iswdigit(s[i]) || s[i] == L'.') continue;
        if (iswalpha(s[i])) out += s[i];
    }
    if (out.compare(0, 3, L"rtr") == 0) out = out.substr(3);
    return out;
}
// files that belong in a mod's main folder (Feral's own, Turbo's, RIS's settings file, readmes)
static bool root_ok(const std::wstring& n) {
    static const wchar_t* ok[] = {L"modinfo.json", L"filelist.json", L"rtwturbo_mod.ini", L"settings_ris_mod.txt",
                                  L"readme.txt", L"credits.txt", L"license.txt", L"changelog.txt"};
    for (const wchar_t* o : ok) if (n == o) return true;
    return n.compare(0, 12, L"previewimage") == 0 || n.compare(0, 6, L"readme") == 0 || ends(n, L".md") ||
           ends(n, L".png") || ends(n, L".jpg") || ends(n, L".sh") || ends(n, L".bat") || ends(n, L".url");
}
static bool data_ext(const std::wstring& n) {
    return ends(n, L".txt") || ends(n, L".db") || ends(n, L".xml") || ends(n, L".pos") || ends(n, L".tga") ||
           ends(n, L".dds") || ends(n, L".cas") || ends(n, L".rwm") || ends(n, L".pack") || ends(n, L".idx") ||
           ends(n, L".dat") || ends(n, L".csv");
}

static Report run(const std::vector<Mod>& mods, const std::wstring& game_data, bool turbo_files, const std::wstring& my_mods) {
    Report rep;
    auto add = [&](int check, const std::wstring& t) { rep.found.push_back({check, t}); };
    auto note = [&](const std::wstring& t) { rep.notes.push_back(t); };
    wchar_t b[256];
    ULONGLONG t0 = GetTickCount64();

    // the game's data and every ticked mod's data\, indexed (one walk each)
    Index vanilla;
    if (!game_data.empty() && is_dir(game_data)) {
        const std::wstring base = game_data.substr(0, game_data.size() - 5);   // ...\Data (the "data" folder below)
        walk(base, L"data", vanilla);
    }
    std::vector<Index> idx(mods.size());
    std::vector<bool> gone(mods.size(), false);
    for (size_t i = 0; i < mods.size(); i++) {
        if (!is_dir(mods[i].root)) { gone[i] = true; continue; }
        walk(mods[i].root, L"data", idx[i]);
    }
    size_t nfiles = vanilla.size();
    for (auto& x : idx) nfiles += x.size();
    swprintf_s(b, L"indexed %zu files (game data %zu) in %llu ms", nfiles, vanilla.size(), GetTickCount64() - t0);
    note(b);
    for (size_t i = 0; i < mods.size(); i++) {
        swprintf_s(b, L"  mod %zu: %s  [%s]  %zu files", i, mods[i].label.c_str(), mods[i].root.c_str(), idx[i].size());
        note(b);
        if (gone[i]) add(4, TRF(L"\"{1}\" is ticked in the mod list, but its folder is gone ({2}). Untick it in the game's "
                                L"launcher, or put the mod back.", mods[i].label, mods[i].root));
    }

    // ---- 1. files in the wrong folder
    ULONGLONG t1 = GetTickCount64();
    // where each root-level data file name lives (the game's own data, then every mod): name -> data\... paths
    std::unordered_map<std::wstring, std::vector<std::wstring>> fixed;
    auto learn = [&](const Index& x) {
        for (auto& kv : x)
            if (fixed_dir(dir_of(kv.first))) {
                auto& v = fixed[name_of(kv.first)];
                if (std::find(v.begin(), v.end(), kv.first) == v.end()) v.push_back(kv.first);
            }
    };
    learn(vanilla);
    for (auto& x : idx) learn(x);
    // "data\x" if the name has exactly one fixed home (not counting the file asked about)
    auto where = [&](const std::wstring& name, const std::wstring& except) -> std::wstring {
        auto f = fixed.find(name);
        if (f == fixed.end()) return L"";
        std::wstring home;
        for (auto& h : f->second) {
            if (h == except) continue;
            if (!home.empty()) return L"";
            home = h;
        }
        return home;
    };
    for (size_t i = 0; i < mods.size(); i++) {
        if (gone[i]) continue;
        const Mod& m = mods[i];
        const std::wstring q = L"\"" + m.label + L"\"";
        bool has_data = is_dir(m.root + L"\\data");
        for (const Entry& e : list(m.root)) {
            const std::wstring n = ui::lower(e.name);
            if (!e.dir) {
                if (root_ok(n) || !data_ext(n)) continue;
                const std::wstring home = where(n, L"");
                if (!home.empty())
                    add(1, TRF(L"{1} is in the main folder of {2}, where the game never reads it. It belongs in "
                               L"that mod's {3}.", n, q, home));
                else if (n.compare(0, 6, L"descr_") == 0 || n.compare(0, 7, L"export_") == 0)
                    add(1, TRF(L"{1} is in the main folder of {2}, where the game never reads it. Game files go in the "
                               L"mod's data folder.", n, q));
                continue;
            }
            if (n == L"data" || n == L"truesky" || n == L"changelog" || n == L"_doc" || n == L"docs") continue;
            if (is_dir(m.root + L"\\" + e.name + L"\\data"))
                add(1, has_data ? TRF(L"{1} has a data folder one level too deep ({2}\\data). The game reads only the mod's "
                                      L"own data folder, so the files in there are never used.", q, e.name)
                                : TRF(L"{1} has a data folder one level too deep ({2}\\data). The game reads only the mod's "
                                      L"own data folder: move what is in {2} up one level.", q, e.name));
        }
        if (is_dir(m.root + L"\\data\\data"))
            add(1, TRF(L"{1} has a data folder inside its data folder (data\\data). The game never reads the files in "
                       L"there; they belong one level up.", q));
        // a root-level data file somewhere else in data\ (not in a campaign folder, which may hold its own copies)
        for (auto& kv : idx[i]) {
            const std::wstring d = dir_of(kv.first), n = name_of(kv.first);
            if (d.find(L"\\world\\maps\\campaign") != std::wstring::npos) continue;
            if (!(ends(n, L".txt") || ends(n, L".db"))) continue;
            const std::wstring home = where(n, kv.first);
            if (home.empty() || home == kv.first) continue;
            if (vanilla.count(kv.first)) continue;   // the game itself has a file of that name there too
            bool elsewhere = false;   // another ticked mod has it at the same place: their layout, not a mistake
            for (size_t j = 0; j < mods.size() && !elsewhere; j++) elsewhere = j != i && idx[j].count(kv.first);
            if (elsewhere) continue;
            add(1, TRF(L"{1} in {2} is in the wrong folder: the game reads {3} only from {4}, so where it is now it is "
                       L"never used.", kv.first, q, n, home));
        }
    }
    if (!my_mods.empty())   // game files loose in My Mods itself, in no mod's folder
        for (const Entry& e : list(my_mods)) {
            const std::wstring n = ui::lower(e.name);
            if (e.dir || !data_ext(n) || root_ok(n)) continue;
            const std::wstring home = where(n, L"");
            add(1, home.empty() ? TRF(L"{1} is loose in the My Mods folder, outside every mod, so the game never reads it. "
                                      L"It belongs in a mod's data folder.", n)
                                : TRF(L"{1} is loose in the My Mods folder, outside every mod, so the game never reads it. "
                                      L"It belongs in {2} inside the mod it came for.", n, home));
        }
    // the game's own files changed by hand AFTER the ticked mod's own copy (a fix dropped into the game's folder instead
    // of the mod's): the mod's copy wins, so the change is never read. Older changes (a modder's own edits before the
    // mod's copy, this PC: descr_sm_resources.txt 26 Jun vs RIS 17 Nov) stay quiet.
    if (!vanilla.empty()) {
        std::unordered_map<unsigned long long, unsigned> per_day;
        for (auto& kv : vanilla) per_day[kv.second / 864000000000ull]++;
        unsigned long long common = 0;
        unsigned most = 0;
        for (auto& kv : per_day) if (kv.second > most) { most = kv.second; common = kv.first; }
        const unsigned long long install = (common + 1) * 864000000000ull;
        for (auto& kv : vanilla) {
            if (days(kv.second, install) < 7 || !fixed_dir(dir_of(kv.first))) continue;
            for (size_t i = 0; i < mods.size(); i++)
                if (idx[i].count(kv.first)) {   // the first (top) mod with the file is the copy the game reads
                    if (days(kv.second, idx[i].at(kv.first)) >= 1)
                        add(1, TRF(L"The game's own {1} was changed after \"{2}\" was installed, but that mod has its own "
                                   L"copy, which the game reads instead. A fix for the mod goes into the mod's own {1}.",
                                   kv.first, mods[i].label));
                    break;
                }
        }
    }
    swprintf_s(b, L"1 wrong folder: %llu ms", GetTickCount64() - t1);
    note(b);

    // ---- 2. _turbo copies
    ULONGLONG t2 = GetTickCount64();
    if (!turbo_files) note(L"2 _turbo copies: skipped (no _turbo file is read in this mode / with turbo_data=off)");
    else {
        unsigned copies = 0;
        for (size_t i = 0; i < mods.size(); i++)
            for (auto& kv : idx[i]) {
                const std::wstring plain = plain_of(kv.first);
                if (plain.empty()) continue;
                copies++;
                // the plain file the game opens: this mod's, else the first ticked mod below it, else the game's own
                size_t at = mods.size();
                for (size_t j = i; j < mods.size() && at == mods.size(); j++) if (idx[j].count(plain)) at = j;
                const std::wstring q = L"\"" + mods[i].label + L"\"";
                if (at == mods.size() && !vanilla.count(plain)) {
                    bool above = false;   // a mod above has the plain file: the game reads that one, this copy is unused
                    for (size_t j = 0; j < i && !above; j++) above = idx[j].count(plain) > 0;
                    if (!above)
                        add(2, TRF(L"{1} in {2} replaces {3} under RR Turbo, but neither a "
                                   L"ticked mod below it nor the game has that file, so it is never read. A mod it needs may be "
                                   L"missing from the list.", kv.first, q, name_of(plain)));
                    continue;
                }
                if (at == mods.size()) continue;   // over the game's own file: nothing to compare with
                const double d = days(idx[at].at(plain), kv.second);
                if (d < STALE_DAYS) continue;
                swprintf_s(b, L"%.0f", d);
                add(2, at == i ? TRF(L"{1} in {2} is {3} days newer than its Turbo copy {4}. With RR Turbo the game reads the "
                                     L"older Turbo copy, so the newer {5} is not used. A hotfix may need its _turbo file too.",
                                     plain, q, b, name_of(kv.first), name_of(plain))
                               : TRF(L"{1} (in \"{2}\") is {3} days newer than its Turbo copy {4} in {6}. With RR Turbo the game "
                                     L"reads the older Turbo copy, so the newer {5} is not used. A hotfix may need its _turbo file too.",
                                     plain, mods[at].label, b, name_of(kv.first), name_of(plain), q));
            }
        swprintf_s(b, L"2 _turbo copies: %u checked, %llu ms", copies, GetTickCount64() - t2);
        note(b);
    }

    // ---- 3. the RIS version
    std::vector<size_t> mains;
    std::vector<std::array<int, 3>> mver;
    for (size_t i = 0; i < mods.size(); i++) {
        int v[3];
        if (gone[i] || !ris_main(mods[i], v)) continue;
        mains.push_back(i);
        mver.push_back({{v[0], v[1], v[2]}});
        swprintf_s(b, L"3 RIS main: %s, version %s", mods[i].label.c_str(), v[0] < 0 ? L"not known" : vtext(v).c_str());
        note(b);
    }
    if (mains.empty()) note(L"3 RIS main: none ticked");

    // ---- 4. the same mod twice
    std::vector<std::wstring> real(mods.size()), key(mods.size()), ws_of(mods.size());
    for (size_t i = 0; i < mods.size(); i++) {
        real[i] = gone[i] ? L"" : real_path(mods[i].root);
        key[i] = same_key(mods[i].name);
        ws_of[i] = modinfo(mods[i].root, "Workshop ID");
    }
    std::vector<std::wstring> said;
    auto twice = [&](size_t a, size_t c, const std::wstring& why) {
        const std::wstring k = std::to_wstring(a) + L"|" + std::to_wstring(c);
        if (std::find(said.begin(), said.end(), k) != said.end()) return;
        said.push_back(k);
        add(4, TRF(L"\"{1}\" and \"{2}\" are both ticked {3}. Only the one "
                   L"higher in the mod list is used where they overlap, which mixes two versions. Untick one in the game's "
                   L"launcher.", mods[a].label, mods[c].label, why));
    };
    for (size_t a = 0; a < mods.size(); a++)
        for (size_t c = a + 1; c < mods.size(); c++) {
            if (gone[a] || gone[c]) continue;
            if (real[a] == real[c]) { twice(a, c, TR(L"and are the same folder")); continue; }
            const bool ma = std::find(mains.begin(), mains.end(), a) != mains.end(), mc = std::find(mains.begin(), mains.end(), c) != mains.end();
            if (ma && mc) {   // two copies of RIS itself: name both versions when they differ (the mix that breaks)
                const auto& va = mver[std::find(mains.begin(), mains.end(), a) - mains.begin()];
                const auto& vc = mver[std::find(mains.begin(), mains.end(), c) - mains.begin()];
                const bool known = va[0] >= 0 && vc[0] >= 0;
                twice(a, c, known && va != vc ? TRF(L"and both are RIS itself, in two versions ({1} and {2})", vtext(va.data()), vtext(vc.data()))
                                              : std::wstring(TR(L"and both are RIS itself (local + Workshop?)")));
                continue;
            }
            if (!key[a].empty() && key[a] == key[c]) { twice(a, c, TR(L"and have the same name")); continue; }
            if ((mods[c].workshop && !ws_of[a].empty() && ws_of[a] == mods[c].wsid) ||
                (mods[a].workshop && !ws_of[c].empty() && ws_of[c] == mods[a].wsid)) { twice(a, c, TR(L"(a local copy of the Workshop item)")); continue; }
            // top-level data entries (files and folders) shared, against the larger mod
            std::unordered_set<std::wstring> ta, tc;
            for (const Entry& e : list(mods[a].root + L"\\data")) ta.insert(ui::lower(e.name));
            for (const Entry& e : list(mods[c].root + L"\\data")) tc.insert(ui::lower(e.name));
            size_t shared = 0;
            for (auto& n : ta) shared += tc.count(n);
            const size_t big = (std::max)(ta.size(), tc.size());
            if (big >= 10 && shared * 10 >= big * 9) twice(a, c, TR(L"and hold the same files"));
        }
    swprintf_s(b, L"total %llu ms", GetTickCount64() - t0);
    note(b);
    // the card shows the first few: a mod ticked twice or the wrong RIS first (they explain the rest), then files
    std::stable_sort(rep.found.begin(), rep.found.end(), [](const Finding& x, const Finding& y) {
        static const int rank[6] = {9, 2, 3, 1, 0, -1};   // check 5, 4, 3, 1, 2
        return rank[x.check] < rank[y.check];
    });
    return rep;
}

// the mods Feral's launcher has ticked, as the doctor takes them (index 0 = top of the list)
static std::vector<Mod> ticked() {
    std::vector<Mod> out;
    for (const ui::Target& t : ui::enabled_mods()) {
        Mod m;
        m.root = t.root;
        m.workshop = t.name.compare(0, 9, L"workshop ") == 0;
        if (m.workshop) m.wsid = t.name.substr(9);
        m.name = modinfo(t.root, "Mod Name");
        if (m.name.empty()) m.name = m.workshop ? t.name : t.name;
        m.label = m.name + (m.workshop ? TR(L" (Workshop)") : L"");
        out.push_back(m);
    }
    return out;
}
static std::wstring game_data_dir() {
    std::wstring exe = find_game_exe();
    size_t k = exe.find_last_of(L'\\');
    return k == std::wstring::npos ? L"" : exe.substr(0, k) + L"\\Contents\\Resources\\Data\\data";
}
static std::wstring my_mods_dir() { return ui::feral_dir().empty() ? L"" : ui::feral_dir() + L"\\Mods\\My Mods"; }

// [launcher] install_doctor (default on) and whether _turbo files are read in this start (full mode, turbo_data on)
static bool enabled(const std::wstring& dir) { return !ui::ieq(launcher_key(dir, L"install_doctor", L"on"), L"off"); }
static bool turbo_files_read(const std::wstring& dir, bool speed) {
    if (speed) return false;
    wchar_t v[16] = {};
    GetPrivateProfileStringW(L"rtwturbo", L"turbo_data", L"on", v, 16, (dir + L"\\rtwturbo.ini").c_str());
    return _wcsicmp(v, L"off") != 0;
}
// check 5: can this folder take a new file? (a hidden temp file, deleted when closed)
static bool folder_writable(const std::wstring& dir) {
    HANDLE f = CreateFileW((dir + L"\\.rrturbo_write_test").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;   // only a refusal counts
    CloseHandle(f);
    return true;
}
// the mod list and game data a test gives (--doctor-mods a;b;c, --doctor-game <data folder>), else this PC's
static Report check(const std::wstring& dir, bool speed) {
    std::vector<Mod> mods;
    std::wstring game = game_data_dir(), my = my_mods_dir();
    bool test = false;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i + 1 < argc; i++) {
        if (_wcsicmp(argv[i], L"--doctor-game") == 0) game = argv[i + 1];
        if (_wcsicmp(argv[i], L"--doctor-mods") == 0) {
            test = true;
            for (auto& r : ui::split(argv[i + 1], L';')) {
                if (r.empty()) continue;
                Mod m;
                m.root = r;
                while (!m.root.empty() && (m.root.back() == L'\\' || m.root.back() == L'/')) m.root.pop_back();
                m.name = modinfo(m.root, "Mod Name");
                if (m.name.empty()) m.name = name_of(m.root);
                m.label = m.name;
                mods.push_back(m);
            }
            my = mods.empty() ? L"" : mods[0].root.substr(0, mods[0].root.find_last_of(L'\\'));
        }
    }
    if (argv) LocalFree(argv);
    if (!test) mods = ticked();
    Report r = run(mods, game, turbo_files_read(dir, speed), my);
    if (!folder_writable(dir)) r.found.insert(r.found.begin(), {5, TRF(L"RR Turbo cannot save anything in its own folder ({1})."
        L" Windows blocks writing there (Program Files needs admin), so settings, logs and updates are lost. "
        L"Move the whole RR Turbo folder somewhere else, e.g. C:\\Games, and start it from there.", dir)});
    return r;
}
// a short fingerprint of the findings ("Don't show these again" keeps it in rtwturbo_local.ini)
static std::wstring fingerprint(const Report& r) {
    unsigned long long h = 1469598103934665603ull;
    for (auto& f : r.found)
        for (wchar_t c : f.text) { h ^= c; h *= 1099511628211ull; }
    wchar_t b[24];
    swprintf_s(b, L"%016llx", h);
    return b;
}

}  // namespace doctor
