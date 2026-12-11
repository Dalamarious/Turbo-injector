// --- RR Turbo translations (28 Nov 2026) ---------------------------------------------------------------------------
// User: "I want to be able to translate Turbo, just Turbo itself and everything in it shown to the user, we got some
// chinese users". One header for the launcher (RRTurbo.exe / Speedo.exe) and the DLL.
//
// Files: <Turbo folder>\lang\<code>\*.txt, UTF-8. Every .txt in the folder is read (ui.txt = the launcher and the
// game, settings.txt = the settings window's list). lang\en\ is the English master, made by l10n/l10n.py extract from
// the sources; a translation is a copy of that folder with the text after "=" translated. Lines:
//     # a comment
//     @language = English          meta: the name in the launcher's language list
//     @font = Microsoft YaHei      meta: the face Turbo's own in-game panels draw with (map modes, chronicle)
//     1a2b3c4d = Save              a text: its id (FNV-1a 32 of the English UTF-8 text, hex) and the text
// Escapes in a text: \n new line, \t tab, \\ backslash. An empty text, a missing id or a text whose placeholders
// (%s %d ... in order, {1} {2} ... in any order) differ from the English one shows the English text.
//
// The setting: language in [launcher] of rtwturbo_local.ini / rtwturbo.ini (the player's alone, a mod cannot set it):
// auto (Windows' language when there is a folder for it, else English), en, or a folder name under lang\.
//
// In code: TR(L"text") / TR("text") give the translated text (const wchar_t* / UTF-8 const char*; a std::wstring /
// std::string in gives one back). TRF(L"Saved {1} of {2}", a, b) fills {1}..{9} after translating, so a translation
// may put them in another order. TRN(L"text") is the text itself: it marks a literal kept in a table for the
// extractor, and the code translates it where it is shown with TR(table[i].name).
#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cwchar>
#include <type_traits>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace l10n {

struct Entry {
    std::wstring w;
    std::string a;
    mutable std::atomic<int8_t> ok{0};   // 0 not checked against the English yet, 1 placeholders agree, -1 they do not
    Entry() = default;
    Entry(const Entry& o) : w(o.w), a(o.a), ok(o.ok.load()) {}
};
struct Table {
    std::wstring code, name, dir;
    std::wstring font_w;
    std::string font_a;
    std::unordered_map<uint32_t, Entry> text;
};
// set once (the launcher: again on a language change), never freed, read from any thread without a lock. A function-local
// static, not an inline variable: the launcher builds as C++14.
inline std::atomic<Table*>& g_table_ref() {
    static std::atomic<Table*> t{nullptr};
    return t;
}

// ---- helpers
inline std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}
inline std::string utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
inline uint32_t fnv(uint32_t h, unsigned char c) { return (h ^ c) * 16777619u; }
inline uint32_t id_of(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = fnv(h, static_cast<unsigned char>(*s));
    return h;
}
inline uint32_t id_of(const wchar_t* s) {   // the same id as the UTF-8 bytes, without making them
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        uint32_t c = *s;
        if (c >= 0xD800 && c < 0xDC00 && s[1] >= 0xDC00 && s[1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (*++s - 0xDC00);
        if (c < 0x80) h = fnv(h, uint8_t(c));
        else if (c < 0x800) { h = fnv(h, uint8_t(0xC0 | c >> 6)); h = fnv(h, uint8_t(0x80 | (c & 63))); }
        else if (c < 0x10000) { h = fnv(h, uint8_t(0xE0 | c >> 12)); h = fnv(h, uint8_t(0x80 | (c >> 6 & 63))); h = fnv(h, uint8_t(0x80 | (c & 63))); }
        else { h = fnv(h, uint8_t(0xF0 | c >> 18)); h = fnv(h, uint8_t(0x80 | (c >> 12 & 63))); h = fnv(h, uint8_t(0x80 | (c >> 6 & 63))); h = fnv(h, uint8_t(0x80 | (c & 63))); }
    }
    return h;
}

// The placeholders of a text: printf conversions in order, then {n} sorted. A translation must have the same.
template <class C> std::string marks(const C* s) {
    std::string seq, braces;
    for (; *s; s++) {
        if (*s == '%') {
            if (s[1] == '%') { s++; continue; }
            const C* p = s + 1;
            while (*p && wcschr(L"-+ #0123456789.*", wchar_t(*p))) p++;
            while (*p && wcschr(L"hlLzjtI6", wchar_t(*p))) p++;   // h l ll z I64 ...
            if (*p && wcschr(L"diouxXeEfFgGaAcCsSpn", wchar_t(*p))) {
                for (const C* q = s; q <= p; q++) seq += char(*q);
                seq += ' ';
                s = p;
            }
        } else if (*s == '{' && s[1] >= '1' && s[1] <= '9' && s[2] == '}') {
            braces += char(s[1]);
        }
    }
    std::sort(braces.begin(), braces.end());
    return seq + "|" + braces;
}

inline std::wstring unescape(const std::wstring& t) {
    std::wstring o;
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] == L'\\' && i + 1 < t.size()) {
            wchar_t e = t[++i];
            o += e == L'n' ? L'\n' : e == L't' ? L'\t' : e;
        } else {
            o += t[i];
        }
    }
    return o;
}
inline std::wstring trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r"), b = s.find_last_not_of(L" \t\r");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}
inline bool read_file(const std::wstring& path, std::string& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char buf[65536];
    out.clear();
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
    fclose(f);
    return true;
}

// One .txt of a language folder into t. meta: "language", "font".
inline void read_into(Table& t, const std::wstring& path) {
    std::string raw;
    if (!read_file(path, raw)) return;
    if (raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
    std::wstring all = wide(raw);
    size_t i = 0;
    while (i <= all.size()) {
        size_t j = all.find(L'\n', i);
        if (j == std::wstring::npos) j = all.size();
        std::wstring l = all.substr(i, j - i);
        i = j + 1;
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        std::wstring s = trim(l);
        if (s.empty() || s[0] == L'#') continue;
        size_t eq = l.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = trim(l.substr(0, eq));
        std::wstring v = l.substr(eq + 1);
        if (!v.empty() && v[0] == L' ') v.erase(0, 1);   // "id = text": one space after "=" belongs to the format
        // spaces at the end stay: "Could not write " is followed by a path in the code
        if (k.size() > 1 && k[0] == L'@') {
            std::wstring m = k.substr(1);
            if (_wcsicmp(m.c_str(), L"language") == 0) t.name = trim(v);
            if (_wcsicmp(m.c_str(), L"font") == 0) { t.font_w = trim(v); t.font_a = utf8(t.font_w); }
            continue;
        }
        if (k.size() != 8 || v.empty()) continue;
        wchar_t* end = nullptr;
        uint32_t id = uint32_t(wcstoul(k.c_str(), &end, 16));
        if (*end) continue;
        Entry& e = t.text[id];
        e.w = unescape(v);
        e.a = utf8(e.w);
    }
}

inline std::wstring lower(std::wstring s);
// No Russian translation is ever used or listed (the team's decision, 1 Dec 2026: Ukrainian instead). A folder is
// ignored by its code (ru, ru_*, ru-*) and by the name its ui.txt gives itself (Russian, or its own name for it).
inline bool blocked_code(const std::wstring& code) {
    std::wstring c = lower(code);
    return c == L"ru" || c.compare(0, 3, L"ru_") == 0 || c.compare(0, 3, L"ru-") == 0;
}
inline bool blocked_name(const std::wstring& name) {
    std::wstring n = trim(name);
    if (!n.empty()) CharLowerBuffW(&n[0], DWORD(n.size()));   // Unicode lower case (towlower does ASCII only in the C locale)
    return n == L"russian" || n == L"russkij" || n == L"russkiy" || n == L"\u0440\u0443\u0441\u0441\u043a\u0438\u0439";
}
inline Table* read_folder(const std::wstring& lang_root, const std::wstring& code) {
    if (blocked_code(code)) return nullptr;
    std::wstring dir = lang_root + L"\\" + code;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    Table* t = new Table;
    t->code = code;
    t->dir = dir;
    std::vector<std::wstring> files;
    do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end());   // ui.txt's @meta wins over settings.txt's: read it last
    std::stable_partition(files.begin(), files.end(), [](const std::wstring& f) { return _wcsicmp(f.c_str(), L"ui.txt") != 0; });
    for (auto& f : files) read_into(*t, dir + L"\\" + f);
    if (blocked_name(t->name)) { delete t; return nullptr; }
    if (t->name.empty()) t->name = code;
    return t;
}

inline std::wstring lower(std::wstring s) { for (auto& c : s) c = towlower(c); return s; }
inline bool folder_exists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// The folder a setting value picks: "auto" = Windows' language (zh-CN -> zh_cn, then zh, then the first zh_*),
// "" when English is shown.
inline std::wstring resolve(const std::wstring& lang_root, std::wstring want) {
    want = lower(trim(want));
    if (want == L"en" || want == L"english" || want == L"off") return L"";
    if (!want.empty() && want != L"auto") return folder_exists(lang_root + L"\\" + want) ? want : L"";
    wchar_t loc[LOCALE_NAME_MAX_LENGTH] = {};
    if (!GetUserDefaultUILanguage() || !LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), loc, LOCALE_NAME_MAX_LENGTH, 0))
        GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH);
    std::wstring c = lower(loc);
    for (auto& ch : c) if (ch == L'-') ch = L'_';
    if (c.compare(0, 7, L"zh_hans") == 0) c = L"zh_cn";
    if (c.compare(0, 7, L"zh_hant") == 0) c = L"zh_tw";
    if (blocked_code(c)) c = L"uk";   // a Russian Windows gets the Ukrainian folder (uk, then uk_*) when there is one, else English
    if (c.empty() || c.compare(0, 2, L"en") == 0) return L"";
    if (folder_exists(lang_root + L"\\" + c)) return c;
    std::wstring base = c.substr(0, c.find(L'_'));
    if (folder_exists(lang_root + L"\\" + base)) return base;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((lang_root + L"\\" + base + L"_*").c_str(), &fd);
    std::wstring found;
    if (h != INVALID_HANDLE_VALUE) {
        do if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { found = lower(fd.cFileName); break; } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return found;
}

// Load once, before the texts are used (a second call is ignored). turbo_dir = the folder with rtwturbo.ini.
inline void load(const std::wstring& turbo_dir, const std::wstring& setting) {
    if (g_table_ref().load()) return;
    std::wstring root = turbo_dir + L"\\lang";
    std::wstring code = resolve(root, setting);
    if (code.empty()) return;
    if (Table* t = read_folder(root, code)) {
        Table* none = nullptr;
        if (!g_table_ref().compare_exchange_strong(none, t)) delete t;
    }
}
// The setting as the DLL and the launcher read it: rtwturbo_local.ini, then rtwturbo.ini, [launcher] language.
inline std::wstring setting(const std::wstring& turbo_dir) {
    wchar_t v[64] = {};
    GetPrivateProfileStringW(L"launcher", L"language", L"", v, 64, (turbo_dir + L"\\rtwturbo_local.ini").c_str());
    if (!v[0]) GetPrivateProfileStringW(L"launcher", L"language", L"auto", v, 64, (turbo_dir + L"\\rtwturbo.ini").c_str());
    return v;
}
inline void load_from_ini(const std::wstring& turbo_dir) { load(turbo_dir, setting(turbo_dir)); }
// The launcher after the language setting changed: the new table in place. The old one is never freed, so a text
// handed out before stays valid.
inline void reload(const std::wstring& turbo_dir, const std::wstring& setting) {
    std::wstring root = turbo_dir + L"\\lang";
    std::wstring code = resolve(root, setting);
    g_table_ref().store(code.empty() ? nullptr : read_folder(root, code));
}

inline const Table* current() { return g_table_ref().load(); }
inline std::wstring code() { const Table* t = current(); return t ? t->code : L"en"; }

// The folders list() left out (a blocked language), for the launcher to log. Cleared by the caller.
inline std::vector<std::wstring>& ignored() {
    static std::vector<std::wstring> v;
    return v;
}
// The language folders there are, with their @language names (English first). For the launcher's list.
inline std::vector<std::pair<std::wstring, std::wstring>> list(const std::wstring& turbo_dir) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    WIN32_FIND_DATAW fd;
    std::wstring root = turbo_dir + L"\\lang";
    HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        std::wstring c = lower(fd.cFileName);
        if (c == L"en") continue;
        Table t;
        read_into(t, root + L"\\" + fd.cFileName + L"\\ui.txt");
        if (blocked_code(c) || blocked_name(t.name)) { ignored().push_back(c); continue; }   // never shown, never used
        out.push_back({c, t.name.empty() ? c : t.name});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

// ---- lookups
inline const Entry* find(uint32_t id) {
    const Table* t = current();
    if (!t) return nullptr;
    auto it = t->text.find(id);
    return it == t->text.end() ? nullptr : &it->second;
}
template <class C> bool agrees(const Entry& e, const C* en, const C* tr) {
    int8_t k = e.ok.load(std::memory_order_relaxed);
    if (!k) { k = marks(en) == marks(tr) ? 1 : -1; e.ok.store(k, std::memory_order_relaxed); }
    return k > 0;
}
inline const wchar_t* tr(const wchar_t* en) {
    if (!en || !current()) return en;
    const Entry* e = find(id_of(en));
    return e && agrees(*e, en, e->w.c_str()) ? e->w.c_str() : en;
}
inline const char* tr(const char* en) {
    if (!en || !current()) return en;
    const Entry* e = find(id_of(en));
    return e && agrees(*e, en, e->a.c_str()) ? e->a.c_str() : en;
}
inline std::wstring tr(const std::wstring& en) {
    const wchar_t* r = tr(en.c_str());
    return r == en.c_str() ? en : std::wstring(r);
}
inline std::string tr(const std::string& en) {
    const char* r = tr(en.c_str());
    return r == en.c_str() ? en : std::string(r);
}

// {1}..{9}
inline std::wstring arg_w(const std::wstring& s) { return s; }
inline std::wstring arg_w(const wchar_t* s) { return s ? s : L""; }
inline std::wstring arg_w(const std::string& s) { return wide(s); }
inline std::wstring arg_w(const char* s) { return s ? wide(s) : L""; }
inline std::wstring arg_w(wchar_t c) { return std::wstring(1, c); }
template <class N, class = std::enable_if_t<std::is_arithmetic<N>::value>> std::wstring arg_w(N n) { return std::to_wstring(n); }
inline std::string arg_a(const std::string& s) { return s; }
inline std::string arg_a(const char* s) { return s ? s : ""; }
inline std::string arg_a(const std::wstring& s) { return utf8(s); }
inline std::string arg_a(const wchar_t* s) { return s ? utf8(s) : ""; }
inline std::string arg_a(char c) { return std::string(1, c); }
template <class N, class = std::enable_if_t<std::is_arithmetic<N>::value>> std::string arg_a(N n) { return std::to_string(n); }

template <class S> S fill(const S& f, const std::vector<S>& a) {
    S o;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] == '{' && i + 2 < f.size() && f[i + 1] >= '1' && f[i + 1] <= '9' && f[i + 2] == '}') {
            size_t n = size_t(f[i + 1] - '1');
            if (n < a.size()) o += a[n];
            i += 2;
        } else {
            o += f[i];
        }
    }
    return o;
}
template <class... A> std::wstring trf(const wchar_t* en, const A&... args) { return fill<std::wstring>(tr(en), {arg_w(args)...}); }
template <class... A> std::string trf(const char* en, const A&... args) { return fill<std::string>(tr(en), {arg_a(args)...}); }

// The face Turbo's own panels draw with: the language's @font, else the one asked for.
inline const wchar_t* font(const wchar_t* face) { const Table* t = current(); return t && !t->font_w.empty() ? t->font_w.c_str() : face; }
inline const char* font(const char* face) { const Table* t = current(); return t && !t->font_a.empty() ? t->font_a.c_str() : face; }

}  // namespace l10n

#define TR(s) ::l10n::tr(s)
#define TRF(s, ...) ::l10n::trf(s, __VA_ARGS__)
#define TRN(s) s
