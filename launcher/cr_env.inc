// The native crash reporter, part 3: the machine / mod / Turbo environment readers (namespace crenv).
// Ported from the RIS Crash Reporter (crash_reporter.py v0.1.75); the names follow it so the two
// can be read side by side. Same answers, same text, same ordering. Needs cr_core.inc (cr::) and cr_net.inc (cr::http_get,
// for workshop_page_title / latest_reporter_version) and cr_tables.inc (crt::ENGINE_FAILURE_LABEL) included before it.
//
// Python's None: a bool return plus an out parameter, or an empty string where the real value can never be empty;
// each function says which. Paths are std::wstring and come back the way str(Path(...)) prints them (backslashes, no
// doubled/trailing separators, "." parts dropped), so the outputs diff against Python's. Text is UTF-8 in std::string.
//
// Intentional differences from the Python (all tiny, listed again in the porting report):
//  - find_rtw_process: when the Toolhelp snapshot fails Python fell back to `tasklist`; here that is (not found, check_ok=false)
//  - sample_game_memory / sample_game_modules: no PowerShell; Get-Process wildcard names (`*`, `?`) are matched literally
//  - the mod_loading regex takes ASCII digits for the load order (Python's \d also takes other scripts' digits)
//  - str.lower() on non-ASCII text is LCMapStringEx(LOWERCASE) (Python: full Unicode lowercase); ASCII is identical
#include <tlhelp32.h>
#include <psapi.h>
#include <set>
#include <string>
#include <vector>
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <time.h>
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "advapi32.lib")

namespace crenv {

typedef std::string S;
typedef std::wstring W;
static const size_t NPOS = std::string::npos;

// ================================================================ small helpers
static size_t skip_ws(const S& s, size_t i) {   // \s*: Python's Unicode whitespace
    while (i < s.size()) { int l = cr::space_at(s, i); if (!l) break; i += l; }
    return i;
}
static unsigned cp_at(const S& s, size_t i, int& len) {   // the code point at i (s is valid UTF-8: fix_utf8 / wd output)
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { len = 1; return c; }
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (n == 1 || i + n > s.size()) { len = 1; return 0xFFFD; }
    unsigned cp = n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k < n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
    len = n;
    return cp;
}
// Python's \w for one code point (str.isalnum() or "_")
static bool pyword_cp(unsigned cp) {
    if (cp < 0x80) return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') || cp == '_';
    if (cp >= 0x10000) return !(cp >= 0x1F000 && cp <= 0x1FFFF);   // astral: letters yes, emoji/symbol planes no
    WORD t = 0;
    wchar_t w = wchar_t(cp);
    if (!GetStringTypeW(CT_CTYPE1, &w, 1, &t)) return false;
    return (t & (C1_ALPHA | C1_DIGIT)) != 0;
}
static bool word_at_i(const S& s, size_t i) {   // the character starting at i is \w
    if (i >= s.size()) return false;
    int l = 1;
    return pyword_cp(cp_at(s, i, l));
}
static bool word_before_i(const S& s, size_t i) {   // the character ending at i is \w
    if (i == 0) return false;
    size_t j = i - 1;
    while (j > 0 && ((unsigned char)s[j] & 0xC0) == 0x80) j--;
    return word_at_i(s, j);
}
static bool asc_word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
// Python indexes the ORIGINAL string with a position found in str.lower(); U+0130 lowers to TWO code points, which shifts that
// position. orig[(position in lower) + add:] given the byte position in the (length-preserving) ASCII-lowered copy.
static S slice_from_lower_pos(const S& orig, size_t byte_pos, size_t add = 0) {
    size_t j = add;
    for (size_t i = 0; i < byte_pos && i < orig.size();) { int l = 1; unsigned cp = cp_at(orig, i, l); j += cp == 0x130 ? 2 : 1; i += l; }
    size_t i = 0, n = 0;
    while (i < orig.size() && n < j) { int l = 1; cp_at(orig, i, l); i += l; n++; }
    return orig.substr(i);
}
static bool is_sep(char c) { return c == '/' || c == '\\'; }
static bool lit_at(const S& s, size_t p, const char* lit) { size_t n = strlen(lit); return s.size() >= p + n && s.compare(p, n, lit) == 0; }
static bool ilit_at(const S& s, size_t p, const char* lit) {
    size_t n = strlen(lit);
    if (s.size() < p + n) return false;
    for (size_t k = 0; k < n; k++) if (cr::lc(s[p + k]) != cr::lc(lit[k])) return false;
    return true;
}
static std::vector<S> split_str(const S& s, const S& sep) {   // str.split(sep)
    std::vector<S> v;
    size_t a = 0, b;
    while ((b = s.find(sep, a)) != NPOS) { v.push_back(s.substr(a, b - a)); a = b + sep.size(); }
    v.push_back(s.substr(a));
    return v;
}
static S rstrip_chars(S s, const char* chars) { while (!s.empty() && strchr(chars, s.back())) s.pop_back(); return s; }
static S lstrip_chars(const S& s, const char* chars) { size_t a = 0; while (a < s.size() && strchr(chars, s[a])) a++; return s.substr(a); }
static S strip_chars(const S& s, const char* chars) { return rstrip_chars(lstrip_chars(s, chars), chars); }
// str.upper(): ASCII fast path, else LCMapStringEx uppercase (Python also expands e.g. U+00DF to "SS"; Windows leaves it)
static S pyupper(const S& s) {
    bool ascii = true;
    for (unsigned char c : s) if (c >= 0x80) { ascii = false; break; }
    if (ascii) { S o = s; for (auto& c : o) if (c >= 'a' && c <= 'z') c = char(c - 32); return o; }
    W w = cr::wd(s);
    if (w.empty()) return s;
    W o(w.size() + 8, L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, w.c_str(), int(w.size()), &o[0], int(o.size()), nullptr, nullptr, 0);
    if (n <= 0) return s;
    o.resize(n);
    return cr::u8(o);
}
// str.lower(): ASCII fast path, else LCMapStringEx lowercase
static S pylower(const S& s) {
    bool ascii = true;
    for (unsigned char c : s) if (c >= 0x80) { ascii = false; break; }
    if (ascii) return cr::lower(s);
    W w = cr::wd(s);
    if (w.empty()) return s;
    W o(w.size() + 8, L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.c_str(), int(w.size()), &o[0], int(o.size()), nullptr, nullptr, 0);
    if (n <= 0) return s;
    o.resize(n);
    return cr::u8(o);
}
static W wlower(const W& s) {
    if (s.empty()) return s;
    W o(s.size() + 8, L'\0');
    int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, s.c_str(), int(s.size()), &o[0], int(o.size()), nullptr, nullptr, 0);
    if (n <= 0) return s;
    o.resize(n);
    return o;
}
static bool starts_ci(const S& s, const char* t) { return ilit_at(s, 0, t); }
static W jp(const W& d, const W& n) {   // plain join for file access
    if (d.empty()) return n;
    wchar_t c = d.back();
    return (c == L'\\' || c == L'/') ? d + n : d + L"\\" + n;
}
static bool read_utf8(const W& p, S& out) {   // Path.read_text(encoding="utf-8", errors="replace"); false = OSError
    bool ok = false;
    out = cr::read_text(p, &ok);
    return ok;
}
static unsigned long long to_ull(const S& digits) {   // int(digits), saturating
    unsigned long long v = 0;
    for (char c : digits) {
        if (v > (~0ull - 9) / 10) return ~0ull;
        v = v * 10 + (unsigned)(c - '0');
    }
    return v;
}

// ================================================================ pathlib.PureWindowsPath, as far as these functions need
struct PP { W drive; bool root = false; std::vector<W> parts; };
static PP pp_parse(W s) {
    for (auto& c : s) if (c == L'/') c = L'\\';
    PP p;
    W rest;
    size_t n = s.size();
    if (n >= 1 && s[0] == L'\\') {
        if (n >= 2 && s[1] == L'\\') {   // UNC / device drives (ntpath.splitroot)
            size_t start = 2;
            if (n >= 8 && wlower(s.substr(0, 8)) == L"\\\\?\\unc\\") start = 8;
            size_t idx = s.find(L'\\', start);
            size_t idx2 = idx == NPOS ? NPOS : s.find(L'\\', idx + 1);
            if (idx2 == NPOS) {
                p.drive = s;   // the whole string is the drive
                if (!s.empty() && s.back() != L'\\') {   // pathlib: \\server\share and \\?\UNC\server\share are rooted
                    size_t seps = 0;
                    for (wchar_t c : s) if (c == L'\\') seps++;
                    W second = s.size() > 3 ? s.substr(2, s.find(L'\\', 2) == NPOS ? NPOS : s.find(L'\\', 2) - 2) : W();
                    if ((seps == 3 && second != L"?" && second != L".") || seps == 5) p.root = true;
                }
                return p;
            }
            p.drive = s.substr(0, idx2);
            p.root = true;
            rest = s.substr(idx2 + 1);
        } else { p.root = true; rest = s.substr(1); }
    } else if (n >= 2 && s[1] == L':') {
        p.drive = s.substr(0, 2);
        if (n >= 3 && s[2] == L'\\') { p.root = true; rest = s.substr(3); } else rest = s.substr(2);
    } else rest = s;
    size_t a = 0;
    for (;;) {
        size_t b = rest.find(L'\\', a);
        W part = rest.substr(a, b == NPOS ? NPOS : b - a);
        if (!part.empty() && part != L".") p.parts.push_back(part);
        if (b == NPOS) break;
        a = b + 1;
    }
    return p;
}
static W pp_str(const PP& p) {
    W r = p.drive;
    if (p.root) r += L'\\';
    for (size_t i = 0; i < p.parts.size(); i++) { if (i) r += L'\\'; r += p.parts[i]; }
    if (r.empty()) r = L".";
    return r;
}
static W pypath(const W& s) { return pp_str(pp_parse(s)); }                // str(Path(s))
static PP pp_parent(PP p) { if (!p.parts.empty()) p.parts.pop_back(); return p; }
static W py_parent(const W& s) { return pp_str(pp_parent(pp_parse(s))); }  // str(Path(s).parent)
static W py_name(const W& s) { PP p = pp_parse(s); return p.parts.empty() ? W() : p.parts.back(); }   // Path(s).name
static std::vector<W> py_parents(const W& s) {                                  // [str(x) for x in Path(s).parents]
    PP p = pp_parse(s);
    std::vector<W> v;
    while (!p.parts.empty()) { p.parts.pop_back(); v.push_back(pp_str(p)); }
    return v;
}
static PP pp_join(PP a, const PP& b) {   // PureWindowsPath(a) / PureWindowsPath(b), ntpath.join rules
    if (b.root) {
        if (!b.drive.empty() || a.drive.empty()) a.drive = b.drive;
        a.root = true;
        a.parts = b.parts;
        return a;
    }
    if (!b.drive.empty() && b.drive != a.drive) {
        if (wlower(b.drive) != wlower(a.drive)) return b;
        a.drive = b.drive;
    }
    for (auto& x : b.parts) a.parts.push_back(x);
    return a;
}
static W pj(const W& a, const W& b) { return pp_str(pp_join(pp_parse(a), pp_parse(b))); }   // str(Path(a) / b)
static W path_key(const W& s) { return wlower(pypath(s)); }                                  // case-insensitive Path equality

// os.path.realpath / Path.resolve on Windows
static bool final_path(const W& p, W& out) {
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    static wchar_t buf[32768];
    DWORD n = GetFinalPathNameByHandleW(h, buf, 32768, VOLUME_NAME_DOS);
    CloseHandle(h);
    if (!n || n >= 32768) return false;
    out.assign(buf, n);
    return true;
}
static W strip_ext_prefix(const W& p) {
    if (p.compare(0, 8, L"\\\\?\\UNC\\") == 0) return L"\\" + p.substr(7);
    if (p.compare(0, 4, L"\\\\?\\") == 0) return p.substr(4);
    return p;
}
static W py_realpath(const W& in) {
    static wchar_t buf[32768];
    DWORD n = GetFullPathNameW(in.c_str(), 32768, buf, nullptr);
    W abs = pypath(n && n < 32768 ? W(buf, n) : in);
    PP pp = pp_parse(abs);
    std::vector<W> tail;
    for (;;) {
        W fin;
        if (final_path(pp_str(pp), fin)) {
            PP r = pp_parse(strip_ext_prefix(fin));
            for (auto& t : tail) r.parts.push_back(t);
            return pp_str(r);
        }
        if (pp.parts.empty()) return abs;
        tail.insert(tail.begin(), pp.parts.back());
        pp.parts.pop_back();
    }
}

// ================================================================ log dirs
// Return a list of plausible RR log dirs (most-recently-modified first): %LOCALAPPDATA%\Feral Interactive\Total War ROME
// REMASTERED\VFS\Local\<camp>\logs
static std::vector<W> auto_detect_log_dirs() {
    std::vector<W> candidates, bases;
    W local = cr::env(L"LOCALAPPDATA");
    if (!local.empty()) bases.push_back(pj(pj(pj(local, L"Feral Interactive"), L"Total War ROME REMASTERED"), L"VFS\\Local"));
    for (auto& base : bases)
        for (const wchar_t* camp : {L"Rome", L"Alexander", L"Barbarian Invasion"}) {
            W d = pj(pj(base, camp), L"logs");
            if (cr::exists(d)) candidates.push_back(d);
        }
    std::vector<std::pair<double, W>> k;
    for (auto& d : candidates) {
        double mt = 0;
        if (!cr::fstat(jp(d, L"message_log.txt"), nullptr, &mt)) mt = 0;
        k.push_back({mt, d});
    }
    std::stable_sort(k.begin(), k.end(), [](const std::pair<double, W>& a, const std::pair<double, W>& b) { return a.first > b.first; });
    candidates.clear();
    for (auto& e : k) candidates.push_back(e.second);
    return candidates;
}
// cfg_log_dir = cfg.get("log_dir", ""). false = None. An override that does not exist is None (no auto-detect fallback).
static bool resolve_log_dir(const S& cfg_log_dir, W& out) {
    S override_ = cr::strip(cfg_log_dir);
    if (!override_.empty()) {
        W p = pypath(cr::wd(override_));
        if (!cr::exists(p)) return false;
        out = p;
        return true;
    }
    std::vector<W> found = auto_detect_log_dirs();
    if (found.empty()) return false;
    out = found[0];
    return true;
}

// ================================================================ mod detection
struct ModLine { S path, inner, order; };
// re.match(r"\s*Mod\s+(.+?)\s+\(([^)]*)\)\s+enabled,\s+load order:\s+(\d+)", line)
static bool match_mod_line(const S& s, ModLine& m) {
    size_t i = skip_ws(s, 0);
    if (!lit_at(s, i, "Mod")) return false;
    i += 3;
    // \s+ (greedy, gives whitespace back to the lazy group when the rest fails)
    std::vector<size_t> starts;
    for (size_t j = i; j < s.size();) { int l = cr::space_at(s, j); if (!l) break; j += l; starts.push_back(j); }
    for (size_t k = starts.size(); k-- > 0;) {
        size_t gs = starts[k];
        for (size_t e = gs + 1; e < s.size(); e++) {      // (.+?): the shortest group first
            if (((unsigned char)s[e] & 0xC0) == 0x80) continue;
            size_t j = skip_ws(s, e);
            if (j == e || j >= s.size() || s[j] != '(') continue;
            size_t rp = s.find(')', j + 1);
            if (rp == NPOS) continue;
            size_t a = skip_ws(s, rp + 1);
            if (a == rp + 1 || !lit_at(s, a, "enabled,")) continue;
            a = skip_ws(s, a + 8);
            if (!lit_at(s, a, "load order:")) continue;
            a += 11;
            size_t b = skip_ws(s, a);
            if (b == a) continue;
            size_t d = b;
            while (d < s.size() && cr::digit((unsigned char)s[d])) d++;
            if (d == b) continue;
            m.path = s.substr(gs, e - gs);
            m.inner = s.substr(j + 1, rp - j - 1);
            m.order = s.substr(b, d - b);
            return true;
        }
    }
    return false;
}
static bool order_less(const S& a, const S& b) {
    S x = lstrip_chars(a, "0"), y = lstrip_chars(b, "0");
    return x.size() != y.size() ? x.size() < y.size() : x < y;
}
static S last_path_component(const S& path_str) {   // path_str.replace("\\", "/").rstrip("/").split("/")[-1]
    S p = rstrip_chars(cr::replace_all(path_str, "\\", "/"), "/");
    size_t i = p.rfind('/');
    return i == NPOS ? p : p.substr(i + 1);
}
// every enabled mod's display name, ordered by load order (load order 0 first); [] if nothing parseable
static std::vector<S> detect_active_mods(const W& log_dir) {
    S text;
    if (!read_utf8(jp(log_dir, L"mod_loading.txt"), text)) return {};
    std::vector<std::pair<S, S>> candidates;   // (load_order, display_or_folder)
    for (auto& line : cr::splitlines(text)) {
        ModLine m;
        if (!match_mod_line(line, m)) continue;
        std::vector<S> parts = cr::split(m.inner, ',');
        for (auto& p : parts) p = cr::strip(p);
        S display = parts.size() >= 3 && !parts[2].empty() ? parts[2] : S();
        S name = display.empty() ? last_path_component(m.path) : display;
        if (!name.empty()) candidates.push_back({m.order, name});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const std::pair<S, S>& a, const std::pair<S, S>& b) { return order_less(a.first, b.first); });
    std::vector<S> out;
    for (auto& c : candidates) if (std::find(out.begin(), out.end(), c.second) == out.end()) out.push_back(c.second);
    return out;
}
// the mods the engine ACTUALLY ran, from message_log's opening "Active Mods:" block; [] when the block is absent
static std::vector<S> detect_running_mods(const W& message_log) {
    std::vector<S> lines = cr::read_log_head(message_log), out;
    bool inside = false;
    for (auto& ln : lines) {
        S s = cr::strip(ln);
        if (s == "Active Mods:") { inside = true; out.clear(); continue; }
        if (inside) {
            if (cr::starts(s, "Mods Enabled:")) return out;
            if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
            if (out.size() > 40) return std::vector<S>();
        }
    }
    return std::vector<S>();
}
// lowest-load-order active mod's display name; false = None
static bool detect_mod_name(const W& log_dir, S& name) {
    std::vector<S> mods = detect_active_mods(log_dir);
    if (mods.empty()) return false;
    name = mods[0];
    return true;
}
static S header_mod_name(const S& cfg_name, const std::vector<S>& active_mods) {
    if (!cfg_name.empty()) return cfg_name;
    if (active_mods.empty()) return "(unspecified mod)";
    if (active_mods.size() > 1 && active_mods.back() != active_mods[0]) return active_mods[0] + " on " + active_mods.back();
    return active_mods[0];
}
// enabled mods whose display name matches NONE of the allowed substrings (case-sensitive)
static std::vector<S> find_unapproved_mods(const std::vector<S>& active_mods, const std::vector<S>& allowed_subs) {
    std::vector<S> out;
    for (auto& m : active_mods) {
        bool any = false;
        for (auto& s : allowed_subs) if (m.find(s) != NPOS) { any = true; break; }
        if (!any) out.push_back(m);
    }
    return out;
}
static const char* const DEFAULT_ALLOWED_MOD_SUBSTRINGS[] = {"RIS", "Imperium Surrectum"};
// the built-in allowlist plus any comma-separated extras from the ini
static std::vector<S> allowed_mod_substrings(const S& cfg_value) {
    std::vector<S> out;
    for (const char* d : DEFAULT_ALLOWED_MOD_SUBSTRINGS) out.push_back(d);
    for (auto& p : cr::split(cfg_value, ',')) {
        S s = cr::strip(p);
        if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
    return out;
}

// ================================================================ Steam workshop
static const char* const RTWR_APP_ID = "885970";

// All existing .../steamapps/workshop/content/885970 dirs across Steam libraries
static std::vector<W> _steam_workshop_roots() {
    std::vector<W> roots;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &k) != ERROR_SUCCESS) return roots;
    wchar_t buf[4096];
    DWORD type = 0, sz = sizeof buf - sizeof(wchar_t);
    LONG r = RegQueryValueExW(k, L"SteamPath", nullptr, &type, (LPBYTE)buf, &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return roots;
    buf[sz / sizeof(wchar_t)] = 0;
    W steam(buf);
    std::vector<W> libs;
    libs.push_back(pypath(steam));
    S vdf;
    if (read_utf8(jp(pj(steam, L"steamapps"), L"libraryfolders.vdf"), vdf)) {
        // re.finditer(r'"path"\s+"([^"]+)"')
        size_t p = 0;
        while ((p = vdf.find("\"path\"", p)) != NPOS) {
            size_t a = p + 6, b = skip_ws(vdf, a);
            if (b > a && b < vdf.size() && vdf[b] == '"') {
                size_t q = vdf.find('"', b + 1);
                if (q != NPOS && q > b + 1) {
                    libs.push_back(pypath(cr::wd(cr::replace_all(vdf.substr(b + 1, q - b - 1), "\\\\", "\\"))));
                    p = q + 1;
                    continue;
                }
            }
            p++;
        }
    }
    std::vector<W> seen;
    for (auto& lib : libs) {
        W d = pj(pj(pj(pj(lib, L"steamapps"), L"workshop"), L"content"), cr::wd(RTWR_APP_ID));
        if (!cr::is_dir(d)) continue;
        bool dup = false;
        for (auto& s : seen) if (path_key(s) == path_key(d)) dup = true;
        if (!dup) { roots.push_back(d); seen.push_back(d); }
    }
    return roots;
}

// re.search(prefix_literals..., (\d{6,})(?:[/\\]|$)) helper: a pattern of literals and separators ending in the id
// pieces: "/" = [/\\], anything else a literal; ci = re.I. Returns the digits group of the leftmost match.
static bool search_id(const S& s, const char* const* pieces, size_t np, bool ci, S& id) {
    for (size_t i = 0; i < s.size(); i++) {
        size_t p = i;
        bool ok = true;
        for (size_t k = 0; k < np && ok; k++) {
            if (!strcmp(pieces[k], "/")) { ok = p < s.size() && is_sep(s[p]); p++; }
            else { ok = ci ? ilit_at(s, p, pieces[k]) : lit_at(s, p, pieces[k]); p += strlen(pieces[k]); }
        }
        if (!ok) continue;
        size_t d = p;
        while (d < s.size() && cr::digit((unsigned char)s[d])) d++;
        if (d - p < 6) continue;
        if (d < s.size() && !is_sep(s[d])) continue;
        id = s.substr(p, d - p);
        return true;
    }
    return false;
}
// (workshop_item_id, display_name) for every ENABLED mod whose path is a Steam workshop content dir
static std::vector<std::pair<S, S>> detect_workshop_items(const W& log_dir) {
    S text;
    std::vector<std::pair<S, S>> items;
    if (!read_utf8(jp(log_dir, L"mod_loading.txt"), text)) return items;
    static const char* const P1[] = {"/", "workshop", "/", "content", "/", "885970", "/"};
    static const char* const P2[] = {"/", "steam", "/", "workshop", "/"};
    for (auto& line : cr::splitlines(text)) {
        ModLine m;
        if (!match_mod_line(line, m)) continue;
        S id;
        if (!search_id(m.path, P1, 7, false, id) && !search_id(m.path, P2, 5, true, id)) continue;
        std::vector<S> parts = cr::split(m.inner, ',');
        for (auto& p : parts) p = cr::strip(p);
        S display = parts.size() >= 3 && !parts[2].empty() ? parts[2] : last_path_component(m.path);
        std::pair<S, S> entry(id, display);
        if (std::find(items.begin(), items.end(), entry) == items.end()) items.push_back(entry);
    }
    return items;
}

struct AcfState { bool found = false; unsigned long long size = 0, timeupdated = 0; };   // found=false = None
// {'size', 'timeupdated'} for one installed workshop item from appworkshop_885970.acf content
static AcfState parse_acf_item_state(const S& acf_text, const S& item_id) {
    size_t inst = acf_text.find("\"WorkshopItemsInstalled\"");
    S seg = inst != NPOS ? acf_text.substr(inst) : acf_text;
    S key = "\"" + item_id + "\"";
    for (size_t p = 0;; p++) {
        p = seg.find(key, p);
        if (p == NPOS) return AcfState();
        size_t i = skip_ws(seg, p + key.size());
        if (i >= seg.size() || seg[i] != '{') continue;
        size_t e = i + 1;
        while (e < seg.size() && seg[e] != '{' && seg[e] != '}') e++;
        if (e >= seg.size() || seg[e] != '}') continue;
        S block = seg.substr(i + 1, e - i - 1);
        AcfState st;
        st.found = true;
        auto num = [&](const char* name, unsigned long long& v) {
            S k = S("\"") + name + "\"";
            for (size_t q = 0;; q++) {
                q = block.find(k, q);
                if (q == NPOS) return;
                size_t a = skip_ws(block, q + k.size());
                if (a >= block.size() || block[a] != '"') continue;
                size_t d = a + 1;
                while (d < block.size() && cr::digit((unsigned char)block[d])) d++;
                if (d == a + 1 || d >= block.size() || block[d] != '"') continue;
                v = to_ull(block.substr(a + 1, d - a - 1));
                return;
            }
        };
        num("size", st.size);
        num("timeupdated", st.timeupdated);
        return st;
    }
}
// parse_acf_item_state over every Steam library's ACF
static AcfState _workshop_acf_local_state(const S& item_id) {
    for (auto& root : _steam_workshop_roots()) {
        W acf = pj(py_parent(py_parent(root)), L"appworkshop_" + cr::wd(RTWR_APP_ID) + L".acf");
        S text;
        if (!read_utf8(acf, text)) continue;
        AcfState st = parse_acf_item_state(text, item_id);
        if (st.found) return st;
    }
    return AcfState();
}
// The item's CURRENT published title from its public community page; false = None (unreachable / no title)
static bool workshop_page_title(const S& item_id, S& title) {
    S body;
    if (!cr::http_get("https://steamcommunity.com/sharedfiles/filedetails/?id=" + item_id, body, L"Mozilla/5.0")) return false;
    S html = cr::fix_utf8(body);
    // re.search(r'workshopItemTitle"?>([^<]+)<', html)
    for (size_t p = 0; (p = html.find("workshopItemTitle", p)) != NPOS; p++) {
        size_t a = p + 17;
        if (a < html.size() && html[a] == '"') a++;
        if (a >= html.size() || html[a] != '>') continue;
        size_t e = html.find('<', a + 1);
        if (e == NPOS || e == a + 1) continue;
        title = cr::strip(html.substr(a + 1, e - a - 1));
        return true;
    }
    // re.search(r'<title>Steam Workshop::([^<]+)</title>', html)
    for (size_t p = 0; (p = html.find("<title>Steam Workshop::", p)) != NPOS; p++) {
        size_t a = p + 23, e = html.find('<', a);
        if (e == NPOS || e == a || html.compare(e, 8, "</title>") != 0) continue;
        title = cr::strip(html.substr(a, e - a));
        return true;
    }
    return false;
}
// The version token from a mod name - "v7.15", "v7.14.b"; "" = None. re.search(r'\bv(\d+(?:\.\w+)+)', name)
static S mod_version_token(const S& name) {
    for (size_t i = 0; i < name.size(); i++) {
        if (name[i] != 'v' || word_before_i(name, i)) continue;
        size_t d = i + 1;
        while (d < name.size() && cr::digit((unsigned char)name[d])) d++;
        if (d == i + 1) continue;
        size_t e = d;
        int groups = 0;
        while (e < name.size() && name[e] == '.') {
            size_t w = e + 1;
            while (w < name.size() && word_at_i(name, w)) { int l = 1; cp_at(name, w, l); w += l; }
            if (w == e + 1) break;
            e = w;
            groups++;
        }
        if (groups) return name.substr(i, e - i);
    }
    return S();
}

// ---------------------------------------------------------------- version freshness
static std::vector<unsigned long long> _version_tuple(const S& v) {   // the digit runs of '0.1.5' / 'v0.1.5'; (0,) if none
    std::vector<unsigned long long> t;
    for (size_t i = 0; i < v.size();) {
        if (cr::digit((unsigned char)v[i])) {
            size_t j = i;
            while (j < v.size() && cr::digit((unsigned char)v[j])) j++;
            t.push_back(to_ull(v.substr(i, j - i)));
            i = j;
        } else i++;
    }
    if (t.empty()) t.push_back(0);
    return t;
}
// top-level string value of one key in a JSON object (just enough of json.loads for the GitHub release answer)
static bool json_top_string(const S& js, const char* key, S& out) {
    int depth = 0;
    size_t i = 0, n = js.size();
    auto read_str = [&](size_t& pos, S& dst) {   // pos at the opening quote
        W w;
        dst.clear();
        pos++;
        while (pos < n && js[pos] != '"') {
            if (js[pos] == '\\' && pos + 1 < n) {
                char c = js[pos + 1];
                pos += 2;
                if (c == 'u' && pos + 4 <= n) { w += wchar_t(strtoul(js.substr(pos, 4).c_str(), nullptr, 16)); pos += 4; continue; }
                w += c == 'n' ? L'\n' : c == 't' ? L'\t' : c == 'r' ? L'\r' : c == 'b' ? L'\b' : c == 'f' ? L'\f' : wchar_t((unsigned char)c);
                continue;
            }
            int l = 1;
            unsigned cp = cp_at(js, pos, l);
            if (cp >= 0x10000) { cp -= 0x10000; w += wchar_t(0xD800 + (cp >> 10)); w += wchar_t(0xDC00 + (cp & 0x3FF)); }
            else w += wchar_t(cp);
            pos += l;
        }
        pos++;
        dst = cr::u8(w);
    };
    while (i < n) {
        char c = js[i];
        if (c == '{' || c == '[') { depth++; i++; }
        else if (c == '}' || c == ']') { depth--; i++; }
        else if (c == '"') {
            S str;
            read_str(i, str);
            size_t j = i;
            while (j < n && (js[j] == ' ' || js[j] == '\t' || js[j] == '\r' || js[j] == '\n')) j++;
            if (depth == 1 && j < n && js[j] == ':' && str == key) {
                j++;
                while (j < n && (js[j] == ' ' || js[j] == '\t' || js[j] == '\r' || js[j] == '\n')) j++;
                if (j < n && js[j] == '"') { read_str(j, out); return true; }
                return false;
            }
        } else i++;
    }
    return false;
}
// Newest GitHub release tag ("0.1.52"), "" = None if unreachable. Cached for the process; app_version is the User-Agent's.
static S latest_reporter_version(const S& app_version = "0.1.75") {
    static bool checked = false;
    static S cached;
    if (checked) return cached;
    S latest, body, tag;
    if (cr::http_get("https://api.github.com/repos/Tarnholm/CrashReporter/releases/latest", body,
                     cr::wd("RIS Crash Reporter/" + app_version).c_str(), "Accept: application/vnd.github+json\r\n") &&
        json_top_string(cr::fix_utf8(body), "tag_name", tag))
        latest = lstrip_chars(cr::strip(tag), "vV");
    checked = true;
    cached = latest;
    return latest;
}
struct Freshness { S reporter_mark, beta_mark; std::vector<S> details; };   // marks " <check>" / " <red dot>" or ""
// (reporter_mark, beta_mark, detail_lines) for the report header. check_reporter=false skips the GitHub reporter-version
// check (there is no reporter release to compare against in the native build). running = [] means "no filter".
static Freshness version_freshness(const W& log_dir, const std::vector<S>& running, const S& app_version = "0.1.75",
                                   bool check_reporter = true) {
    const S OK = " \xE2\x9C\x85", BAD = " \xF0\x9F\x94\xB4", DOT = "\xF0\x9F\x94\xB4";   // " U+2705", " U+1F534", "U+1F534"
    Freshness f;
    if (check_reporter) {
        S latest = latest_reporter_version(app_version);
        if (!latest.empty()) {
            if (_version_tuple(latest) <= _version_tuple(app_version)) f.reporter_mark = OK;
            else {
                f.reporter_mark = BAD;
                f.details.push_back(DOT + " Reporter v" + app_version + " is OUTDATED \xE2\x80\x94 latest is v" + latest +
                                    ". Standalone: restart the reporter to self-update. Bundled: update Provincia.");
            }
        }
    }
    std::vector<std::pair<S, S>> workshop_items = detect_workshop_items(log_dir);
    if (!running.empty()) {
        std::vector<std::pair<S, S>> kept;
        for (auto& it : workshop_items) if (std::find(running.begin(), running.end(), it.second) != running.end()) kept.push_back(it);
        workshop_items = kept;
    }
    for (auto& it : workshop_items) {
        const S& item_id = it.first;
        const S& disp = it.second;
        S loaded_ver = mod_version_token(disp);
        if (loaded_ver.empty()) continue;   // submod with no version in its name
        S page_title;
        workshop_page_title(item_id, page_title);
        S page_ver = mod_version_token(page_title);
        if (page_ver.empty()) continue;     // page unreachable or unversioned - never accuse
        if (loaded_ver == page_ver) {
            if (f.beta_mark != BAD) f.beta_mark = OK;
        } else {
            f.beta_mark = BAD;
            f.details.push_back(DOT + " " + cr::split(disp, ',')[0] + ": running " + loaded_ver + " but the latest published beta is " +
                                page_ver + ". If you didn't intend to stay on " + loaded_ver +
                                ", RESTART STEAM so it pulls the update (Steam only re-checks workshop items on client restart), then relaunch.");
        }
    }
    return f;
}

// ---------------------------------------------------------------- on-disk verification of engine file:line claims
// Map an engine VFS path (q:/feral/...) to the real file; false = None. workshop_roots nullptr = _steam_workshop_roots().
static bool map_engine_path(const S& engine_path, W& out, const std::vector<W>* workshop_roots = nullptr) {
    S p = cr::replace_all(engine_path, "\\", "/");
    S low = cr::lower(p);
    // re.search(r"/steam/workshop/(\d+)/(.+)$", low)
    for (size_t i = 0; (i = low.find("/steam/workshop/", i)) != NPOS; i++) {
        size_t d = i + 16, e = d;
        while (e < low.size() && cr::digit((unsigned char)low[e])) e++;
        if (e == d || e >= low.size() || low[e] != '/' || e + 1 >= low.size()) continue;
        S id = low.substr(d, e - d), rel = slice_from_lower_pos(p, e + 1);
        std::vector<W> own;
        if (!workshop_roots) { own = _steam_workshop_roots(); workshop_roots = &own; }
        for (auto& root : *workshop_roots) {
            W cand = pj(pj(root, cr::wd(id)), cr::wd(rel));
            if (cr::is_file(cand)) { out = cand; return true; }
        }
        return false;
    }
    // re.search(r"/users/default/appdata/local/(.+)$", low)
    for (size_t i = 0; (i = low.find("/users/default/appdata/local/", i)) != NPOS; i++) {
        size_t d = i + 29;
        if (d >= low.size()) continue;
        W local = cr::env(L"LOCALAPPDATA");
        if (!local.empty()) {
            W cand = pj(pj(pj(pj(pj(local, L"Feral Interactive"), L"Total War ROME REMASTERED"), L"VFS"), L"Local"), cr::wd(slice_from_lower_pos(p, d)));
            if (cr::is_file(cand)) { out = cand; return true; }
        }
        return false;
    }
    return false;
}
// Does the CURRENT on-disk file still contain <token> where the engine said? Returns the verdict: "confirmed" / "elsewhere"
// (detail "line(s) a,b") / "stale", or "" = None (detail = the reason: file unmappable/unreadable).
static S check_token_on_disk(const S& token, const S& engine_path, long long line_no, S& detail,
                             const std::vector<W>* workshop_roots = nullptr) {
    detail.clear();
    W real;
    if (!map_engine_path(engine_path, real, workshop_roots)) { detail = "file not found locally"; return S(); }
    bool ok = false;
    S text = cr::read_text(real, &ok);
    if (!ok) {
        DWORD e = GetLastError();
        detail = S("unreadable (") + (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION ? "PermissionError"
                                      : e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? "FileNotFoundError" : "OSError") + ")";
        return S();
    }
    std::vector<S> lines = cr::splitlines(text);
    // (?<![A-Za-z0-9_])TOKEN(?![A-Za-z0-9_]) on the part before the first ";"
    auto has = [&](const S& ln) {
        S x = ln.substr(0, ln.find(';'));
        if (token.empty()) {
            for (size_t p = 0; p <= x.size(); p++) {
                if (p < x.size() && ((unsigned char)x[p] & 0xC0) == 0x80) continue;
                if ((p == 0 || !asc_word(x[p - 1])) && (p == x.size() || !asc_word(x[p]))) return true;
            }
            return false;
        }
        for (size_t p = 0; (p = x.find(token, p)) != NPOS; p++) {
            size_t e = p + token.size();
            if ((p == 0 || !asc_word(x[p - 1])) && (e >= x.size() || !asc_word(x[e]))) return true;
        }
        return false;
    };
    if (line_no >= 1 && (size_t)line_no <= lines.size() && has(lines[(size_t)line_no - 1])) return "confirmed";
    std::vector<size_t> hits;
    for (size_t i = 0; i < lines.size(); i++) if (has(lines[i])) hits.push_back(i + 1);
    if (!hits.empty()) {
        detail = "line(s) ";
        for (size_t i = 0; i < hits.size() && i < 3; i++) detail += (i ? "," : "") + cr::fmt("%zu", hits[i]);
        return "elsewhere";
    }
    return "stale";
}

// ================================================================ processes
// Image names of every running process (Toolhelp snapshot); false = the snapshot failed or listed nothing
static bool _win_process_names(std::vector<S>& out) {
    out.clear();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE || !snap) return false;
    PROCESSENTRY32W e;
    e.dwSize = sizeof e;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) out.push_back(cr::u8(e.szExeFile));
    CloseHandle(snap);
    return !out.empty();
}
struct RtwProc { S name; bool found = false; bool check_ok = true; };   // name/found = (image_name_or_None); check_ok as Python's
// (image_name_or_None, check_ok): exact, case-insensitive match of the image name against allowed_names (lower-case names).
// check_ok=false = the process list could not be read (inconclusive, NOT "the game exited").
static RtwProc find_rtw_process(const std::set<S>& allowed_names) {
    RtwProc r;
    std::vector<S> names;
    if (!_win_process_names(names)) { r.check_ok = false; return r; }
    for (auto& n : names)
        if (allowed_names.count(cr::lower(n))) { r.name = n; r.found = true; return r; }
    return r;
}
// the names Get-Process -Name was given: ".exe" cut off, lower-cased
static std::set<S> ps_names(const std::set<S>& allowed_names) {
    std::set<S> out;
    for (auto& n : allowed_names) out.insert(cr::lower(cr::ends(cr::lower(n), ".exe") ? n.substr(0, n.size() - 4) : n));
    return out;
}
// the matching process with the biggest working set; false = none (or none readable)
static bool pick_game_process(const std::set<S>& allowed_names, DWORD& pid, PROCESS_MEMORY_COUNTERS_EX& pmc) {
    std::set<S> want = ps_names(allowed_names);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE || !snap) return false;
    bool have = false;
    PROCESSENTRY32W e;
    e.dwSize = sizeof e;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        S n = cr::lower(cr::u8(e.szExeFile));
        if (cr::ends(n, ".exe")) n.resize(n.size() - 4);
        if (!want.count(n)) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!h) continue;
        PROCESS_MEMORY_COUNTERS_EX c = {};
        c.cb = sizeof c;
        bool got = K32GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS*)&c, sizeof c) != 0;
        CloseHandle(h);
        if (got && (!have || c.WorkingSetSize > pmc.WorkingSetSize)) { pmc = c; pid = e.th32ProcessID; have = true; }
    }
    CloseHandle(snap);
    return have;
}
struct GameMem { unsigned long long working_set = 0, peak_working_set = 0, priv = 0; };   // BYTES
// Memory snapshot of the running game process (the one with the biggest working set); false = not found / failed
static bool sample_game_memory(const std::set<S>& allowed_names, GameMem& m) {
    DWORD pid = 0;
    PROCESS_MEMORY_COUNTERS_EX c = {};
    if (!pick_game_process(allowed_names, pid, c)) return false;
    m.working_set = c.WorkingSetSize;
    m.peak_working_set = c.PeakWorkingSetSize;
    m.priv = c.PrivateUsage;
    return true;
}
// Full paths of every module loaded in the running game process, load order; false = none / failed
static bool sample_game_modules(const std::set<S>& allowed_names, std::vector<S>& paths) {
    paths.clear();
    DWORD pid = 0;
    PROCESS_MEMORY_COUNTERS_EX c = {};
    if (!pick_game_process(allowed_names, pid, c)) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) return false;
    std::vector<HMODULE> mods(1024);
    DWORD need = 0;
    for (int tries = 0; tries < 8; tries++) {
        if (!K32EnumProcessModulesEx(h, mods.data(), DWORD(mods.size() * sizeof(HMODULE)), &need, LIST_MODULES_ALL)) { CloseHandle(h); return false; }
        if (need <= mods.size() * sizeof(HMODULE)) break;
        mods.resize(need / sizeof(HMODULE) + 16);
    }
    size_t cnt = std::min<size_t>(need / sizeof(HMODULE), mods.size());
    for (size_t i = 0; i < cnt; i++) {
        wchar_t buf[32768];
        DWORD n = K32GetModuleFileNameExW(h, mods[i], buf, 32768);
        if (!n) continue;
        S p = cr::strip(cr::u8(W(buf, n)));
        if (!p.empty()) paths.push_back(p);
    }
    CloseHandle(h);
    return !paths.empty();
}

// ================================================================ GPUs and modules
static bool _INTEGRATED_GPU(const S& g) {
    return cr::ihas(g, "Radeon(TM) Graphics") || cr::ihas(g, "AMD Radeon Graphics") || cr::ihas(g, "Radeon Vega") ||
           cr::ihas(g, "Intel(R) UHD") || cr::ihas(g, "Intel(R) HD") || cr::ihas(g, "Intel(R) Iris") || cr::ihas(g, "Intel(R) Graphics");
}
static bool reg_sz(HKEY k, const wchar_t* name, W& out) {
    DWORD type = 0, sz = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, nullptr, &sz) != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    std::vector<wchar_t> b(sz / sizeof(wchar_t) + 2, 0);
    if (RegQueryValueExW(k, name, nullptr, &type, (LPBYTE)b.data(), &sz) != ERROR_SUCCESS) return false;
    out = b.data();
    return true;
}
// 'NVIDIA GeForce RTX 4090 (driver 32.0.15.6094)' per display adapter, from the display-adapter class key in the registry;
// the dedicated card first
static std::vector<S> detect_gpus() {
    std::vector<S> out;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}", 0,
                      KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS)
        return out;
    for (DWORD i = 0;; i++) {
        wchar_t sub[256];
        DWORD n = 256;
        if (RegEnumKeyExW(k, i, sub, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        bool digits = n > 0;
        for (DWORD j = 0; j < n; j++) if (sub[j] < L'0' || sub[j] > L'9') digits = false;   // str.isdigit() (ASCII keys here)
        if (!digits) continue;
        HKEY s;
        if (RegOpenKeyExW(k, sub, 0, KEY_READ | KEY_WOW64_64KEY, &s) != ERROR_SUCCESS) continue;
        W wn, wv;
        bool have = reg_sz(s, L"DriverDesc", wn);
        if (have && !reg_sz(s, L"DriverVersion", wv)) wv.clear();
        RegCloseKey(s);
        if (!have) continue;
        S name = cr::strip(cr::u8(wn)), ver = cr::strip(cr::u8(wv));
        if (name.empty() || cr::has(name, "Basic Display") || cr::has(name, "Basic Render") || cr::has(name, "Virtual")) continue;
        S label = !ver.empty() ? name + " (driver " + ver + ")" : name;
        if (std::find(out.begin(), out.end(), label) == out.end()) out.push_back(label);
    }
    RegCloseKey(k);
    std::stable_sort(out.begin(), out.end(), [](const S& a, const S& b) { return (_INTEGRATED_GPU(a) ? 1 : 0) < (_INTEGRATED_GPU(b) ? 1 : 0); });
    return out;
}

static const char* const PROXY_DLL_NAMES[] = {"dxgi.dll", "d3d11.dll", "d3d9.dll", "d3d12.dll", "dinput8.dll", "version.dll", "winmm.dll",
                                              "opengl32.dll", "xinput1_3.dll"};
static const char* const BENIGN_MODULE_NAMES[] = {"steamclient64.dll", "tier0_s64.dll", "vstdlib_s64.dll", "steamclient.dll", "tier0_s.dll", "vstdlib_s.dll"};
template <size_t N> static bool in_set(const char* const (&t)[N], const S& s) { for (auto x : t) if (s == x) return true; return false; }
// Modules that are neither Windows' nor the game's own: injected tools, overlays, proxies. windir "" = %SystemRoot%.
static std::vector<S> third_party_modules(const std::vector<S>& paths, S windir = S()) {
    if (windir.empty()) windir = cr::u8(cr::env(L"SystemRoot"));
    if (windir.empty()) windir = "C:\\Windows";
    windir = rstrip_chars(pylower(cr::replace_all(windir, "/", "\\")), "\\") + "\\";
    std::vector<S> norm;
    for (auto& p : paths) norm.push_back(cr::replace_all(p, "/", "\\"));
    S exe;
    for (auto& p : norm) if (cr::ends(pylower(p), ".exe")) { exe = p; break; }
    bool have_game_dir = exe.find('\\') != NPOS;
    S game_dir = have_game_dir ? pylower(exe.substr(0, exe.rfind('\\'))) + "\\" : S();
    std::vector<S> out;
    for (auto& p : norm) {
        S lp = pylower(p);
        if (cr::ends(lp, ".exe") || lp.compare(0, windir.size(), windir) == 0) continue;
        size_t b = lp.rfind('\\');
        S base = b == NPOS ? lp : lp.substr(b + 1);
        if (in_set(BENIGN_MODULE_NAMES, base)) continue;
        if (have_game_dir && lp.compare(0, game_dir.size(), game_dir) == 0 && !in_set(PROXY_DLL_NAMES, base)) continue;
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}
// 'rtwturbo.dll (RRTurbo)' - file name plus its folder name
static S short_module(const S& path) {
    std::vector<S> parts = split_str(cr::replace_all(path, "/", "\\"), "\\");
    return parts.size() > 1 ? parts.back() + " (" + parts[parts.size() - 2] + ")" : parts.back();
}

static const char* const RRTURBO_ON[] = {"on", "true", "yes", "fast", "verify"};
struct RrTurboInfo { bool found = false; W dir; S settings; S log_tail /*raw bytes*/; std::vector<S> on; };   // found=false = None
// RR Turbo's folder, its active ini settings, the tail of its log and the switched-on keys - when rtwturbo*.dll is among `paths`
static RrTurboInfo rrturbo_info(const std::vector<S>& paths) {
    RrTurboInfo r;
    const S* dll = nullptr;
    for (auto& p : paths) {   // re.fullmatch(r"rtwturbo\w*\.dll", basename.lower())
        S bn = cr::replace_all(p, "/", "\\");
        size_t i = bn.rfind('\\');
        bn = pylower(i == NPOS ? bn : bn.substr(i + 1));
        if (bn.size() < 12 || !cr::starts(bn, "rtwturbo") || !cr::ends(bn, ".dll")) continue;
        bool ok = true;
        for (size_t k = 8; k < bn.size() - 4 && ok;) { int l = 1; ok = pyword_cp(cp_at(bn, k, l)); k += l; }
        if (ok) { dll = &p; break; }
    }
    if (!dll) return r;
    r.found = true;
    r.dir = py_parent(cr::wd(*dll));
    std::vector<S> settings;
    S ini;
    if (read_utf8(jp(r.dir, L"rtwturbo.ini"), ini))
        for (auto& ln : cr::splitlines(ini)) {
            S s = cr::strip(ln);
            if (!s.empty() && s[0] != ';' && s[0] != '#') settings.push_back(s);
        }
    unsigned long long size = 0;
    W logp = jp(r.dir, L"rtwturbo_dll.log");
    if (cr::fstat(logp, &size, nullptr)) {
        unsigned long long off = size > 65536 ? size - 65536 : 0, size2 = size;
        cr::fstat(logp, &size2, nullptr);
        if (!cr::read_range(logp, off, size_t(size2 > off ? size2 - off : 0), r.log_tail)) r.log_tail.clear();
    }
    for (auto& s : settings) {
        size_t eq = s.find('=');
        if (eq == NPOS) continue;
        S v = pylower(cr::strip(s.substr(eq + 1)));
        for (const char* o : RRTURBO_ON) if (v == o) { r.on.push_back(cr::strip(s.substr(0, eq))); break; }
    }
    r.settings = cr::join(settings, "\n");
    return r;
}

// ================================================================ data errors and engine failures
// The part of an engine path a modder recognises: data-relative, with the campaign folder kept
static S _short_data_path(const S& path) {
    S p = cr::replace_all(path, "\\", "/");
    size_t i = cr::lower(p).rfind("/data/");
    p = i != NPOS ? slice_from_lower_pos(p, i, 6) : lstrip_chars(p, "./");
    if (cr::starts(cr::lower(p), "data/")) p = p.substr(5);
    std::vector<S> parts = split_str(p, "/");
    return parts.size() > 2 ? parts[parts.size() - 2] + "/" + parts.back() : p;
}
static bool digits_at(const S& s, size_t& p) {   // \d+ (greedy)
    size_t d = p;
    while (d < s.size() && cr::digit((unsigned char)s[d])) d++;
    if (d == p) return false;
    p = d;
    return true;
}
// DATA_ERR_RES[which] (re.I) searched in ln: which 0 = "Script Error in (?P<path>\S.*?), at line (?P<line>\d+), column \d+\.\s*(?P<msg>.*)",
// 1 = "Error in descr file (?P<path>\S.*?), line (?P<line>\d+)::\d+:\s*(?P<msg>.*)"
static bool match_data_err(const S& ln, int which, S& path, S& line, S& msg) {
    const char* head = which == 0 ? "script error in " : "error in descr file ";
    const char* mid = which == 0 ? ", at line " : ", line ";
    size_t hl = strlen(head), ml = strlen(mid);
    for (size_t p = 0;; p++) {
        p = cr::ifind(ln, head, p);
        if (p == NPOS) return false;
        size_t a = p + hl;
        if (a >= ln.size() || cr::space_at(ln, a)) continue;   // \S
        int l = 1;
        cp_at(ln, a, l);
        for (size_t q = a + l;; q++) {                          // .*? : the shortest path first
            q = cr::ifind(ln, mid, q);
            if (q == NPOS) break;
            size_t d = q + ml, ds = d;
            if (!digits_at(ln, d)) continue;
            size_t line_end = d;
            if (which == 0) {
                if (!ilit_at(ln, d, ", column ")) continue;
                d += 9;
                if (!digits_at(ln, d)) continue;
                if (d >= ln.size() || ln[d] != '.') continue;
                d++;
            } else {
                if (!lit_at(ln, d, "::")) continue;
                d += 2;
                if (!digits_at(ln, d)) continue;
                if (d >= ln.size() || ln[d] != ':') continue;
                d++;
            }
            path = ln.substr(a, q - a);
            line = ln.substr(ds, line_end - ds);
            msg = ln.substr(skip_ws(ln, d));
            return true;
        }
    }
}
static S collapse_ws(const S& s) {   // re.sub(r"\s+", " ", s)
    S o;
    for (size_t i = 0; i < s.size();) {
        int l = cr::space_at(s, i);
        if (l) { while (i < s.size() && (l = cr::space_at(s, i))) i += l; o += ' '; }
        else o += s[i++];
    }
    return o;
}
// re.sub(r"\S*[\\/]data[\\/](\S+)", lambda g: g.group(1).replace("\\", "/"), s)
static S sub_data_paths(const S& s) {
    S o;
    for (size_t i = 0; i < s.size();) {
        int l = cr::space_at(s, i);
        if (l) { o.append(s, i, l); i += l; continue; }
        size_t j = i;
        while (j < s.size() && !cr::space_at(s, j)) j++;
        S run = s.substr(i, j - i);
        size_t best = NPOS;
        for (size_t k = 0; k + 6 < run.size(); k++)   // the LAST [\\/]data[\\/] that still has a character after it
            if (is_sep(run[k]) && run.compare(k + 1, 4, "data") == 0 && is_sep(run[k + 5])) best = k;
        o += best == NPOS ? run : cr::replace_all(run.substr(best + 6), "\\", "/");
        i = j;
    }
    return o;
}
struct DataErr { S where, msg; long long count = 0; };
// ([(where, message, count)], distinct) for engine-located data errors, most frequent first, one row per file:line. `sources`
// is a list of line lists; a row's count is its highest count in any ONE source.
static std::vector<DataErr> collect_data_errors(const std::vector<std::vector<S>>& sources, size_t& distinct, size_t limit = 4) {
    std::unordered_map<S, S> msgs;
    std::unordered_map<S, long long> counts;
    std::vector<S> order;
    for (auto& lines : sources) {
        std::vector<S> here_order;
        std::unordered_map<S, long long> here;
        for (auto& ln : lines)
            for (int which = 0; which < 2; which++) {
                S path, line, msg;
                if (!match_data_err(ln, which, path, line, msg)) continue;
                S where = _short_data_path(cr::strip(path)) + ":" + line;
                if (!msgs.count(where)) {
                    S m = strip_chars(cr::strip(collapse_ws(msg)), "\"");
                    m = sub_data_paths(m);
                    msgs[where] = cr::cut(m, 110);
                }
                if (!here.count(where)) here_order.push_back(where);
                here[where]++;
                break;
            }
        for (auto& w : here_order) {
            if (!counts.count(w)) { order.push_back(w); counts[w] = 0; }
            counts[w] = (std::max)(counts[w], here[w]);
        }
    }
    std::vector<DataErr> out;
    for (auto& w : order) { DataErr e; e.where = w; e.msg = msgs[w]; e.count = counts[w]; out.push_back(e); }
    std::stable_sort(out.begin(), out.end(), [](const DataErr& a, const DataErr& b) { return a.count > b.count; });
    distinct = out.size();
    if (out.size() > limit) out.resize(limit);
    return out;
}
// One report line, most frequent first, or "" when nothing failed. counts = key -> n, first = key -> first example line.
static S engine_failure_line(const cr::Counter& counts, const cr::ODict& first) {
    if (counts.empty()) return S();
    std::vector<S> parts;
    for (auto& kv : counts.most_common()) {
        S ex = cr::strip(first.get(kv.first));
        const char* lab = cr::label_of(crt::ENGINE_FAILURE_LABEL, kv.first);
        S part = S(lab ? lab : kv.first.c_str()) + " \xC3\x97" + cr::fmt("%lld", kv.second);
        if (!ex.empty()) part += " (first: " + cr::cut(ex, 90) + ")";
        parts.push_back(part);
    }
    return "Engine load failures (whole log): " + cr::join(parts, "; ");
}

// ================================================================ Turbo
static S gm_fmt(unsigned long long t, const char* f) {   // time.strftime(f, time.gmtime(t))
    __time64_t tt = (__time64_t)t;
    tm g{};
    if (_gmtime64_s(&g, &tt)) return S();
    char b[128];
    strftime(b, sizeof b, f, &g);
    return b;
}
// '1.1 (DLL built 2026-11-20 13:01 UTC)' for RR Turbo's DLL: the package's VERSION.txt and the DLL's PE link time; "" if unreadable
static S turbo_build(const W& dll_path) {
    W dir = py_parent(dll_path);
    S ver, built;
    S vt;
    if (read_utf8(pj(dir, L"VERSION.txt"), vt)) {
        std::vector<S> ls = cr::splitlines(cr::strip(vt));
        if (!ls.empty()) ver = cr::cut(ls[0], 20);
    }
    S head;
    if (cr::read_range(dll_path, 0, 4096, head) && head.size() >= 0x40) {
        unsigned pe = *(const unsigned*)(head.data() + 0x3C);
        if (pe <= head.size() && head.size() - pe >= 4 && !memcmp(head.data() + pe, "PE\0\0", 4) && head.size() - pe >= 12) {
            unsigned ts = *(const unsigned*)(head.data() + pe + 8);
            built = gm_fmt(ts, "%Y-%m-%d %H:%M UTC");
        }
    }
    if (!ver.empty() && !built.empty()) return ver + " (DLL built " + built + ")";
    return !ver.empty() ? ver : (!built.empty() ? "DLL built " + built : S());
}
// Python int(s, 16) as a normalised upper-case hex string ("" = ValueError); *neg = the value is negative
static bool parse_hex(const S& v, S& norm, bool& neg) {
    size_t i = 0;
    neg = false;
    if (i < v.size() && (v[i] == '+' || v[i] == '-')) { neg = v[i] == '-'; i++; }
    if (i + 1 < v.size() && v[i] == '0' && (v[i + 1] == 'x' || v[i + 1] == 'X')) {
        i += 2;
        if (i < v.size() && v[i] == '_') i++;
    }
    S d;
    bool prev_us = true, any = false;
    for (; i < v.size(); i++) {
        char c = v[i];
        if (c == '_') { if (prev_us) return false; prev_us = true; continue; }
        if (!isxdigit((unsigned char)c)) return false;
        d += (char)toupper((unsigned char)c);
        prev_us = false;
        any = true;
    }
    if (!any || prev_us) return false;
    d = lstrip_chars(d, "0");
    norm = d.empty() ? "0" : d;
    return true;
}
static bool parse_dec(const S& v, double& out) {   // int(s) for the uptime_s field
    size_t i = 0;
    bool neg = false;
    if (i < v.size() && (v[i] == '+' || v[i] == '-')) { neg = v[i] == '-'; i++; }
    double x = 0;
    bool prev_us = true, any = false;
    for (; i < v.size(); i++) {
        char c = v[i];
        if (c == '_') { if (prev_us) return false; prev_us = true; continue; }
        if (!cr::digit((unsigned char)c)) return false;
        x = x * 10 + (c - '0');
        prev_us = false;
        any = true;
    }
    if (!any || prev_us) return false;
    out = neg ? -x : x;
    return true;
}
// RR Turbo's own record of a crash (last_crash.txt next to rtwturbo.dll) as (summary, fields); false = None (absent / older than
// this session / no module and no code)
static bool turbo_crash_note(const W& turbo_dir, double since_ts, S& summary, cr::ODict& kv) {
    W p = pj(turbo_dir, L"last_crash.txt");
    double mt = 0;
    S text;
    if (!cr::fstat(p, nullptr, &mt) || mt < since_ts || !read_utf8(p, text)) return false;
    kv = cr::ODict();
    for (auto& ln : cr::splitlines(text)) {
        size_t eq = ln.find('=');
        if (eq != NPOS) kv.set(cr::strip(ln.substr(0, eq)), cr::strip(ln.substr(eq + 1)));
    }
    if (kv.get("module").empty() && kv.get("code").empty()) return false;
    S hex = "0";
    bool neg = false;
    if (!parse_hex(kv.contains("code") ? kv.get("code") : S("0"), hex, neg)) { hex = "0"; neg = false; }
    S name;
    if (!neg && hex == "C0000005") name = "ACCESS_VIOLATION";
    else if (!neg && hex == "E06D7363") name = "C++ exception (throw)";
    else if (!neg && hex == "C00000FD") name = "STACK_OVERFLOW";
    else if (!neg && hex == "C0000409") name = "STACK_BUFFER_OVERRUN";
    else if (!neg && hex == "80000003") name = "BREAKPOINT";
    else name = std::string("0x") + (neg && hex != "0" ? "-" : "") + hex;
    S module = kv.get("module").empty() ? S("?") : kv.get("module");
    S offset = kv.get("offset").empty() ? S("?") : kv.get("offset");
    S where = module + "+0x" + pyupper(offset);
    std::vector<S> extra;
    if (!kv.get("cpp").empty()) extra.push_back(kv.get("cpp"));
    if (!kv.get("game_gb").empty()) extra.push_back("game " + kv.get("game_gb") + " GB");
    if (!kv.get("uptime_s").empty()) {
        double s = 0;
        if (parse_dec(kv.get("uptime_s"), s)) extra.push_back(cr::fmt("%.1f", s / 60) + " min in");
    }
    summary = name + " in " + where + (extra.empty() ? S() : " (" + cr::join(extra, ", ") + ")");
    return true;
}

// ================================================================ mod build lines
// (display name, folder) for every enabled mod in mod_loading.txt; the folder is the longest prefix before a ' (' that is a dir
static std::vector<std::pair<S, W>> mod_folders(const S& mod_loading_text) {
    std::vector<std::pair<S, W>> out;
    for (auto& ln : cr::splitlines(mod_loading_text)) {
        if (!cr::starts(ln, "Mod ") || !cr::has(ln, " enabled")) continue;
        S body = ln.substr(4);
        std::vector<size_t> idx;
        for (size_t p = 0; (p = body.find(" (", p)) != NPOS; p += 2) idx.push_back(p);
        for (size_t k = idx.size(); k-- > 0;) {
            W folder = pypath(cr::wd(body.substr(0, idx[k])));
            if (!cr::is_dir(folder)) continue;
            std::vector<S> fields = split_str(body.substr(idx[k] + 2), ", ");
            S name = fields.size() > 2 ? cr::strip(fields[2]) : cr::u8(py_name(folder));
            out.push_back({name, folder});
            break;
        }
    }
    return out;
}
struct GitId { bool found = false; W repo; bool has_branch = false; S branch, sha; };   // found=false = None; has_branch=false = branch None
// (repo_root, branch_or_None, short_sha) when `folder` (links resolved) lies in a git checkout - read from the .git files
static GitId git_identity(const W& folder) {
    GitId none;
    std::vector<W> chain;
    W p = py_realpath(folder);
    chain.push_back(p);
    for (auto& q : py_parents(p)) chain.push_back(q);
    if (chain.size() > 8) chain.resize(8);
    for (auto& cand : chain) {
        W g = pj(cand, L".git");
        if (cr::is_file(g)) {   // worktree / submodule: "gitdir: <path>"
            S t;
            if (!read_utf8(g, t)) return none;
            t = cr::strip(t);
            if (cr::starts(t, "gitdir:")) g = py_realpath(pj(cand, cr::wd(cr::strip(t.substr(7)))));
        }
        if (!cr::is_dir(g)) continue;
        S head;
        if (!read_utf8(pj(g, L"HEAD"), head)) return none;
        head = cr::strip(head);
        GitId r;
        r.found = true;
        r.repo = cand;
        S sha;
        if (cr::starts(head, "ref:")) {
            S ref = cr::strip(head.substr(4));
            size_t hp = ref.find("refs/heads/");
            r.has_branch = true;
            r.branch = hp == NPOS ? ref : ref.substr(hp + 11);
            W rf = pj(g, cr::wd(ref));
            if (cr::is_file(rf)) {
                if (read_utf8(rf, sha)) sha = cr::strip(sha); else sha.clear();
            } else {
                S packed;
                if (read_utf8(pj(g, L"packed-refs"), packed))
                    for (auto& pl : cr::splitlines(packed))
                        if (cr::ends(pl, (" " + ref).c_str())) {
                            size_t a = skip_ws(pl, 0), b = a;
                            while (b < pl.size() && !cr::space_at(pl, b)) b++;
                            sha = pl.substr(a, b - a);
                            break;
                        }
            }
        } else sha = head;
        r.sha = cr::cut(sha, 10);
        return r;
    }
    return none;
}
// subprocess.list2cmdline
static W list2cmdline(const std::vector<W>& args) {
    W result;
    for (auto& arg : args) {
        std::vector<wchar_t> bs;
        if (!result.empty()) result += L' ';
        bool needquote = arg.find(L' ') != W::npos || arg.find(L'\t') != W::npos || arg.empty();
        if (needquote) result += L'"';
        for (wchar_t c : arg) {
            if (c == L'\\') bs.push_back(c);
            else if (c == L'"') { result.append(bs.size() * 2, L'\\'); bs.clear(); result += L"\\\""; }
            else { for (wchar_t b : bs) result += b; bs.clear(); result += c; }
        }
        for (wchar_t b : bs) result += b;
        if (needquote) { for (wchar_t b : bs) result += b; result += L'"'; }
    }
    return result;
}
// subprocess.run(args, capture_output=True, timeout, creationflags=CREATE_NO_WINDOW): false = OSError / timeout
static bool run_capture(const std::vector<W>& args, DWORD timeout_ms, S& out, DWORD& code) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE nul_err = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul_in;
    si.hStdOutput = wr;
    si.hStdError = nul_err;
    PROCESS_INFORMATION pi = {};
    W cmd = list2cmdline(args);
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);
    if (nul_err != INVALID_HANDLE_VALUE) CloseHandle(nul_err);
    if (!ok) { CloseHandle(rd); return false; }
    ULONGLONG t0 = GetTickCount64();
    bool timed_out = false;
    auto drain = [&]() {
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) || !avail) return;
            char buf[8192];
            DWORD got = 0;
            if (!ReadFile(rd, buf, sizeof buf, &got, nullptr) || !got) return;
            out.append(buf, got);
        }
    };
    out.clear();
    for (;;) {
        DWORD w = WaitForSingleObject(pi.hProcess, 10);
        drain();
        if (w == WAIT_OBJECT_0) break;
        if (GetTickCount64() - t0 > timeout_ms) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); timed_out = true; break; }
    }
    drain();
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return !timed_out;
}
// shutil.which("git") on Windows: the current directory first (NeedCurrentDirectoryForExePath), then PATH, PATHEXT order
static bool which_git(W& out) {
    std::vector<W> dirs;
    W path = cr::env(L"PATH");
    if (path.empty()) return false;
    if (NeedCurrentDirectoryForExePathW(L"git")) dirs.push_back(L".");
    for (size_t a = 0;;) {
        size_t b = path.find(L';', a);
        dirs.push_back(path.substr(a, b == W::npos ? W::npos : b - a));
        if (b == W::npos) break;
        a = b + 1;
    }
    W pe = cr::env(L"PATHEXT");
    if (pe.empty()) pe = L".COM;.EXE;.BAT;.CMD;.VBS;.JS;.WS;.MSC";
    std::vector<W> exts;
    for (size_t a = 0;;) {
        size_t b = pe.find(L';', a);
        W e = pe.substr(a, b == W::npos ? W::npos : b - a);
        while (!e.empty() && e.back() == L'.') e.pop_back();
        if (!e.empty()) exts.push_back(e);
        if (b == W::npos) break;
        a = b + 1;
    }
    std::vector<W> seen;
    for (auto& d : dirs) {
        W key = wlower(pypath(d.empty() ? W() : d));
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        for (auto& e : exts) {
            W name = d.empty() ? W(L"git") + e : jp(d, W(L"git") + e);
            if (cr::is_file(name)) { out = name; return true; }
        }
    }
    return false;
}
// Modified tracked files under `sub` (needs git on PATH); -1 = None (unknown)
static long long git_modified_count(const W& repo, const W& sub) {
    W git;
    if (!which_git(git)) return -1;
    S out;
    DWORD code = 0;
    if (!run_capture({git, L"-C", repo, L"status", L"--porcelain", L"--untracked-files=no", L"--", pypath(py_realpath(sub))}, 45000, out, code)) return -1;
    if (code) return -1;
    long long n = 0;
    for (auto& l : cr::splitlines(cr::fix_utf8(out))) if (!cr::strip(l).empty()) n++;
    return n;
}
// 'Build: <mod> = git <branch> @ <sha> (N modified)' per enabled mod; workshop copies give their item id and Steam's install
// time; other folders the newest top-level data/*.txt date
static std::vector<S> mod_build_lines(const S& mod_loading_text) {
    std::vector<S> lines;
    for (auto& nf : mod_folders(mod_loading_text)) {
        const S& name = nf.first;
        const W& folder = nf.second;
        GitId gid = git_identity(folder);
        if (gid.found) {
            long long mod_n = git_modified_count(gid.repo, folder);
            S dirty = mod_n > 0 ? cr::fmt(", %lld modified", mod_n) : mod_n == 0 ? S(", clean") : S();
            lines.push_back("Build: " + name + " = git " + (gid.has_branch && !gid.branch.empty() ? gid.branch : S("detached")) + " @ " + gid.sha + dirty);
            continue;
        }
        S fs = cr::u8(folder);
        bool found = false;
        for (size_t i = 0; i < fs.size() && !found; i++) {   // re.search(r"workshop[\\/]content[\\/]\d+[\\/](\d+)", str(folder), re.I)
            size_t p = i;
            if (!ilit_at(fs, p, "workshop")) continue;
            p += 8;
            if (p >= fs.size() || !is_sep(fs[p])) continue;
            p++;
            if (!ilit_at(fs, p, "content")) continue;
            p += 7;
            if (p >= fs.size() || !is_sep(fs[p])) continue;
            p++;
            if (!digits_at(fs, p)) continue;
            if (p >= fs.size() || !is_sep(fs[p])) continue;
            p++;
            size_t e = p;
            if (!digits_at(fs, e)) continue;
            S id = fs.substr(p, e - p);
            AcfState st = _workshop_acf_local_state(id);
            S when = st.found && st.timeupdated ? gm_fmt(st.timeupdated, "%Y-%m-%d %H:%M UTC") : S("install time unknown");
            lines.push_back("Build: " + name + " = workshop " + id + ", updated " + when);
            found = true;
        }
        if (found) continue;
        double newest = 0;
        for (auto& f : cr::list_dir(pj(folder, L"data"), L"*"))
            if (cr::ends(cr::lower(cr::u8(f)), ".txt")) {
                double mt = 0;
                if (!cr::fstat(f, nullptr, &mt)) break;
                newest = (std::max)(newest, mt);
            }
        if (newest != 0)
            lines.push_back("Build: " + name + " = local copy (no git), newest data file " + cr::now_str("%Y-%m-%d %H:%M", (time_t)floor(newest)));
    }
    return lines;
}

// ================================================================ platform.platform()
typedef LONG(WINAPI* RtlGetVersion_t)(OSVERSIONINFOEXW*);
// What Python 3.13's platform.platform() returns on Windows: "Windows-<release>-<major.minor.build>-SP<n>"
static S platform_string() {
    OSVERSIONINFOEXW vi = {};
    vi.dwOSVersionInfoSize = sizeof vi;
    RtlGetVersion_t f = (RtlGetVersion_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!f || f(&vi) != 0) return "Windows";
    struct Rel { unsigned a, b, c; const char* name; };
    static const Rel CLIENT[] = {{10, 1, 0, "post11"}, {10, 0, 22000, "11"}, {6, 4, 0, "10"}, {6, 3, 0, "8.1"}, {6, 2, 0, "8"}, {6, 1, 0, "7"},
                                 {6, 0, 0, "Vista"}, {5, 2, 3790, "XP64"}, {5, 2, 0, "XPMedia"}, {5, 1, 0, "XP"}, {5, 0, 0, "2000"}};
    static const Rel SERVER[] = {{10, 1, 0, "post2025Server"}, {10, 0, 26100, "2025Server"}, {10, 0, 20348, "2022Server"}, {10, 0, 17763, "2019Server"},
                                 {6, 4, 0, "2016Server"}, {6, 3, 0, "2012ServerR2"}, {6, 2, 0, "2012Server"}, {6, 1, 0, "2008ServerR2"},
                                 {6, 0, 0, "2008Server"}, {5, 2, 0, "2003Server"}, {5, 0, 0, "2000Server"}};
    bool client = vi.wProductType == 1;
    S release;
    auto le = [&](const Rel& r) {   // (a, b, c) <= (major, minor, build)
        return r.a != vi.dwMajorVersion ? r.a < vi.dwMajorVersion : r.b != vi.dwMinorVersion ? r.b < vi.dwMinorVersion : r.c <= vi.dwBuildNumber;
    };
    if (client) { for (auto& r : CLIENT) if (le(r)) { release = r.name; break; } }
    else { for (auto& r : SERVER) if (le(r)) { release = r.name; break; } }
    S version = cr::fmt("%lu.%lu.%lu", vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
    S csd = vi.wServicePackMinor ? cr::fmt("SP%u.%u", unsigned(vi.wServicePackMajor), unsigned(vi.wServicePackMinor))
                                 : cr::fmt("SP%u", unsigned(vi.wServicePackMajor));
    // platform._platform("Windows", release, version, csd)
    std::vector<S> args = {"Windows", release, version, csd}, parts;
    for (auto& a : args) { S t = cr::strip(a); if (!a.empty()) parts.push_back(t); }
    S p = cr::join(parts, "-");
    for (auto& c : p) if (c == ' ') c = '_'; else if (c == '/' || c == '\\' || c == ':' || c == ';' || c == '"' || c == '(' || c == ')') c = '-';
    p = cr::replace_all(p, "unknown", "");
    for (;;) { S c = cr::replace_all(p, "--", "-"); if (c == p) break; p = c; }
    while (!p.empty() && p.back() == '-') p.pop_back();
    return p;
}

}  // namespace crenv
