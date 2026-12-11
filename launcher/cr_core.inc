// The native crash reporter, part 1 (crashreport.inc has the rest): helpers, the log line matchers and LogTail.
// Ported from the RIS Crash Reporter (crash_reporter.py v0.1.75); the names follow it so the
// two can be read side by side. Text is UTF-8 in std::string throughout (Python decoded the logs as UTF-8 with
// replacement; fix_utf8 does the same). The per-line patterns are hand matchers with the same answers as Python's re
// (std::regex is far too slow for multi-GB logs and can overflow the stack on long lines); std::regex only runs on a
// few short lines after a substring guard.
#include <algorithm>
#include <map>
#include <regex>
#include <unordered_map>
#include <unordered_set>
#include <cmath>
#include <ctime>

namespace cr {

// ---------------------------------------------------------------- strings
static std::string u8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring wd(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n);
    return w;
}
static std::string fmt(const char* f, ...) {
    va_list a;
    va_start(a, f);
    int n = _vscprintf(f, a);
    va_end(a);
    std::string s(n > 0 ? n : 0, '\0');
    va_start(a, f);
    if (n > 0) vsnprintf(&s[0], n + 1, f, a);
    va_end(a);
    return s;
}
// bytes.decode("utf-8", errors="replace"): every invalid sequence becomes U+FFFD
static std::string fix_utf8(const char* p, size_t n) {
    std::string o;
    o.reserve(n);
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x80) { o += char(c); i++; continue; }
        int len = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        bool ok = len && i + len <= n;
        if (ok) {
            unsigned char c1 = (unsigned char)p[i + 1];
            unsigned lo = 0x80, hi = 0xBF;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
            ok = c1 >= lo && c1 <= hi;
            for (int k = 2; ok && k < len; k++) ok = ((unsigned char)p[i + k] & 0xC0) == 0x80;
        }
        if (ok) { o.append(p + i, len); i += len; continue; }
        // Python replaces the maximal valid prefix of a broken sequence with one U+FFFD
        size_t j = i + 1;
        if (len) {
            unsigned char c1 = j < n ? (unsigned char)p[j] : 0;
            unsigned lo = 0x80, hi = 0xBF;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
            if (j < n && c1 >= lo && c1 <= hi) {
                j++;
                while (j < n && j < i + len && ((unsigned char)p[j] & 0xC0) == 0x80) j++;
            }
        }
        o += "\xEF\xBF\xBD";
        i = j;
    }
    return o;
}
static std::string fix_utf8(const std::string& s) { return fix_utf8(s.data(), s.size()); }
static std::string latin1_to_utf8(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (unsigned char c : s) {
        if (c < 0x80) o += char(c);
        else { o += char(0xC0 | (c >> 6)); o += char(0x80 | (c & 0x3F)); }
    }
    return o;
}
// Python's str.isspace() for the code point starting at s[i]; returns its byte length (0 = not space)
static int space_at(const std::string& s, size_t i) {
    unsigned char c = (unsigned char)s[i];
    if (c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F)) return 1;
    if (c == 0xC2 && i + 1 < s.size() && ((unsigned char)s[i + 1] == 0x85 || (unsigned char)s[i + 1] == 0xA0)) return 2;
    if (c == 0xE1 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x9A && (unsigned char)s[i + 2] == 0x80) return 3;
    if (c == 0xE2 && i + 2 < s.size()) {
        unsigned char a = (unsigned char)s[i + 1], b = (unsigned char)s[i + 2];
        if (a == 0x80 && ((b >= 0x80 && b <= 0x8A) || b == 0xA8 || b == 0xA9 || b == 0xAF)) return 3;
        if (a == 0x81 && b == 0x9F) return 3;
    }
    if (c == 0xE3 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x80 && (unsigned char)s[i + 2] == 0x80) return 3;
    return 0;
}
static bool space_ending_at(const std::string& s, size_t end, int& len) {   // a space code point ending just before end
    for (int k = 1; k <= 3 && (size_t)k <= end; k++) {
        size_t st = end - k;
        if (k > 1 && ((unsigned char)s[st] & 0xC0) == 0x80) continue;
        int l = space_at(s, st);
        if (l == k) { len = k; return true; }
        if (((unsigned char)s[st] & 0xC0) != 0x80) break;
    }
    return false;
}
static std::string strip(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b) { int l = space_at(s, a); if (!l) break; a += l; }
    while (b > a) { int l = 0; if (!space_ending_at(s, b, l)) break; b -= l; }
    return s.substr(a, b - a);
}
static std::string rstrip(const std::string& s) {
    size_t b = s.size();
    while (b > 0) { int l = 0; if (!space_ending_at(s, b, l)) break; b -= l; }
    return s.substr(0, b);
}
static std::string lstrip(const std::string& s) {
    size_t a = 0;
    while (a < s.size()) { int l = space_at(s, a); if (!l) break; a += l; }
    return s.substr(a);
}
// s[:n] in code points
static std::string cut(const std::string& s, size_t n) {
    size_t cps = 0, i = 0;
    while (i < s.size()) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) { if (cps == n) return s.substr(0, i); cps++; }
        i++;
    }
    return s;
}
static size_t cplen(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++;
    return n;
}
// s[-n:] in code points
static std::string cut_tail(const std::string& s, size_t n) {
    size_t total = cplen(s);
    if (total <= n) return s;
    size_t skip = total - n, cps = 0;
    for (size_t i = 0; i < s.size(); i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) { if (cps == skip) return s.substr(i); cps++; }
    return std::string();
}
// str.splitlines(): \n \r \r\n \v \f \x1c \x1d \x1e U+0085 U+2028 U+2029
static std::vector<std::string> splitlines(const std::string& t) {
    std::vector<std::string> out;
    size_t a = 0, i = 0, n = t.size();
    while (i < n) {
        unsigned char c = (unsigned char)t[i];
        size_t br = 0;
        if (c == '\n' || c == '\v' || c == '\f' || c == 0x1C || c == 0x1D || c == 0x1E) br = 1;
        else if (c == '\r') br = (i + 1 < n && t[i + 1] == '\n') ? 2 : 1;
        else if (c == 0xC2 && i + 1 < n && (unsigned char)t[i + 1] == 0x85) br = 2;
        else if (c == 0xE2 && i + 2 < n && (unsigned char)t[i + 1] == 0x80 &&
                 ((unsigned char)t[i + 2] == 0xA8 || (unsigned char)t[i + 2] == 0xA9)) br = 3;
        if (br) { out.push_back(t.substr(a, i - a)); i += br; a = i; }
        else i++;
    }
    if (a < n) out.push_back(t.substr(a));
    return out;
}
static std::string lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32); return s; }
static bool has(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }
static bool starts(const std::string& s, const char* t) { return s.compare(0, strlen(t), t) == 0; }
static bool ends(const std::string& s, const char* t) { size_t n = strlen(t); return s.size() >= n && s.compare(s.size() - n, n, t) == 0; }
static std::string join(const std::vector<std::string>& v, const char* sep) {
    std::string o;
    for (size_t i = 0; i < v.size(); i++) { if (i) o += sep; o += v[i]; }
    return o;
}
static std::string replace_all(std::string s, const std::string& a, const std::string& b) {
    if (a.empty()) return s;
    size_t p = 0;
    while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); }
    return s;
}
static std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> v;
    size_t a = 0;
    for (size_t b; (b = s.find(sep, a)) != std::string::npos; a = b + 1) v.push_back(s.substr(a, b - a));
    v.push_back(s.substr(a));
    return v;
}
// Python's \w for one character: [A-Za-z0-9_] or a non-ASCII character (letters in the logs' languages; the
// replacement character U+FFFD is not \w in Python but logs carry almost none)
static bool wordc(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }
static bool digit(unsigned char c) { return c >= '0' && c <= '9'; }
static char lc(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
// case-insensitive find (ASCII), from pos
static size_t ifind(const std::string& s, const char* t, size_t pos = 0) {
    size_t n = strlen(t);
    if (n == 0) return pos <= s.size() ? pos : std::string::npos;
    for (size_t i = pos; i + n <= s.size(); i++) {
        size_t k = 0;
        while (k < n && lc(s[i + k]) == lc(t[k])) k++;
        if (k == n) return i;
    }
    return std::string::npos;
}
static bool ihas(const std::string& s, const char* t) { return ifind(s, t) != std::string::npos; }
// \bWORD (and \b after it when end_b): any occurrence, case-insensitive when ci
static bool word_at(const std::string& s, const char* w, bool end_b, bool ci) {
    size_t n = strlen(w);
    for (size_t p = 0;; p++) {
        p = ci ? ifind(s, w, p) : s.find(w, p);
        if (p == std::string::npos) return false;
        bool lb = p == 0 || !wordc((unsigned char)s[p - 1]);
        bool rb = !end_b || p + n >= s.size() || !wordc((unsigned char)s[p + n]);
        if (lb && rb) return true;
    }
}
// "A .* B": A, then B anywhere after it (case-insensitive when ci)
static bool then(const std::string& s, const char* a, const char* b, bool ci) {
    size_t p = ci ? ifind(s, a) : s.find(a);
    if (p == std::string::npos) return false;
    return (ci ? ifind(s, b, p + strlen(a)) : s.find(b, p + strlen(a))) != std::string::npos;
}
static std::string now_str(const char* f, time_t t = 0) {
    if (!t) t = time(nullptr);
    tm lt{};
    localtime_s(&lt, &t);
    char b[128];
    strftime(b, sizeof b, f, &lt);
    return b;
}
static double now_ts() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return double(u.QuadPart) / 1e7 - 11644473600.0;
}

// ---------------------------------------------------------------- files
static bool fstat(const std::wstring& p, unsigned long long* size, double* mtime, bool* dir = nullptr) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return false;
    if (size) *size = (unsigned long long(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    if (mtime) {
        ULARGE_INTEGER u;
        u.LowPart = a.ftLastWriteTime.dwLowDateTime;
        u.HighPart = a.ftLastWriteTime.dwHighDateTime;
        *mtime = double(u.QuadPart) / 1e7 - 11644473600.0;
    }
    if (dir) *dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return true;
}
static bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool is_dir(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static bool is_file(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static HANDLE open_read(const std::wstring& p) {
    return CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}
// bytes [off, off+max) of a file (the game holds its logs open for writing: shared read)
static bool read_range(const std::wstring& p, unsigned long long off, size_t max, std::string& out) {
    out.clear();
    HANDLE f = open_read(p);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    SetFilePointerEx(f, li, nullptr, FILE_BEGIN);
    out.resize(max);
    size_t got = 0;
    while (got < max) {
        DWORD want = DWORD(std::min<size_t>(max - got, 1 << 24)), n = 0;
        if (!ReadFile(f, &out[got], want, &n, nullptr) || !n) break;
        got += n;
    }
    out.resize(got);
    CloseHandle(f);
    return true;
}
static bool read_all(const std::wstring& p, std::string& out, size_t cap = size_t(1) << 31) {
    unsigned long long sz = 0;
    if (!fstat(p, &sz, nullptr)) { out.clear(); return false; }
    return read_range(p, 0, size_t(std::min<unsigned long long>(sz, cap)), out);
}
static std::string read_text(const std::wstring& p, bool* ok = nullptr) {   // read_text(encoding="utf-8", errors="replace")
    std::string b;
    bool r = read_all(p, b);
    if (ok) *ok = r;
    if (b.size() >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF && false) b.erase(0, 3);
    return fix_utf8(b);
}
static std::string read_text_sig(const std::wstring& p, bool* ok = nullptr) {   // encoding="utf-8-sig"
    std::string b;
    bool r = read_all(p, b);
    if (ok) *ok = r;
    if (b.size() >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) b.erase(0, 3);
    return fix_utf8(b);
}
static bool write_file(const std::wstring& p, const std::string& data) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = data.empty() || (WriteFile(f, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size());
    CloseHandle(f);
    return ok;
}
static bool append_file(const std::wstring& p, const std::string& data) {
    HANDLE f = CreateFileW(p.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(f, data.data(), DWORD(data.size()), &n, nullptr) != 0;
    CloseHandle(f);
    return ok;
}
static std::wstring parent(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(0, i);
}
static std::wstring base(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}
static std::wstring env(const wchar_t* n) {
    wchar_t b[32768];
    DWORD k = GetEnvironmentVariableW(n, b, 32768);
    return k && k < 32768 ? std::wstring(b, k) : std::wstring();
}
// entries of a folder matching a wildcard (FindFirstFile order = NTFS name order, which is what Python's glob/iterdir
// gives on NTFS too)
static std::vector<std::wstring> list_dir(const std::wstring& dir, const wchar_t* pat = L"*", bool files_only = false) {
    std::vector<std::wstring> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + pat).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (files_only && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        v.push_back(dir + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}

// ---------------------------------------------------------------- Counter (Python collections.Counter)
struct Counter {
    std::vector<std::string> order;   // insertion order (most_common's tie order)
    std::unordered_map<std::string, long long> n;
    void add(const std::string& k, long long c = 1) {
        auto it = n.find(k);
        if (it == n.end()) { order.push_back(k); n[k] = c; }
        else it->second += c;
    }
    bool contains(const std::string& k) const { return n.count(k) != 0; }
    long long get(const std::string& k) const { auto it = n.find(k); return it == n.end() ? 0 : it->second; }
    size_t size() const { return order.size(); }
    bool empty() const { return order.empty(); }
    long long total() const { long long t = 0; for (auto& k : order) t += n.at(k); return t; }
    void update(const Counter& o) { for (auto& k : o.order) add(k, o.n.at(k)); }
    std::vector<std::pair<std::string, long long>> most_common(size_t lim = size_t(-1)) const {
        std::vector<std::pair<std::string, long long>> v;
        for (auto& k : order) v.push_back({k, n.at(k)});
        std::stable_sort(v.begin(), v.end(), [](const std::pair<std::string, long long>& a, const std::pair<std::string, long long>& b) {
            return a.second > b.second;
        });
        if (v.size() > lim) v.resize(lim);
        return v;
    }
};
// an insertion-ordered dict of strings
struct ODict {
    std::vector<std::string> order;
    std::unordered_map<std::string, std::string> m;
    void set(const std::string& k, const std::string& v) { if (!m.count(k)) order.push_back(k); m[k] = v; }
    bool contains(const std::string& k) const { return m.count(k) != 0; }
    std::string get(const std::string& k) const { auto it = m.find(k); return it == m.end() ? std::string() : it->second; }
    void update(const ODict& o) { for (auto& k : o.order) set(k, o.m.at(k)); }
};

// ---------------------------------------------------------------- the line patterns (crash_reporter.py names)
// ERROR_PATTERNS, any of: \bERROR\b \bFATAL\b \bASSERT\b (i), \bCTD\b, \bcrash\w* (i), \bexceptions?\b (i),
// "failed to" (i), "could not (?:find|load|open)" (i)
static bool exceptions_word(const std::string& s) {
    for (size_t p = 0;; p++) {
        p = ifind(s, "exception", p);
        if (p == std::string::npos) return false;
        if (p > 0 && wordc((unsigned char)s[p - 1])) continue;
        size_t e = p + 9;
        if (e >= s.size() || !wordc((unsigned char)s[e])) return true;
        if (lc(s[e]) == 's' && (e + 1 >= s.size() || !wordc((unsigned char)s[e + 1]))) return true;
    }
}
static bool could_not_fl(const std::string& s, const char* a = "could not ") {
    for (size_t p = 0;; p++) {
        p = ifind(s, a, p);
        if (p == std::string::npos) return false;
        size_t e = p + strlen(a);
        if (ifind(s, "find", e) == e || ifind(s, "load", e) == e || ifind(s, "open", e) == e) return true;
    }
}
static bool is_error_line(const std::string& s) {
    return word_at(s, "ERROR", true, true) || word_at(s, "FATAL", true, true) || word_at(s, "ASSERT", true, true) ||
           word_at(s, "CTD", true, false) || word_at(s, "crash", false, true) || exceptions_word(s) ||
           ihas(s, "failed to") || could_not_fl(s);
}
// FATAL_PATTERNS: \bFATAL\b (i), \bCTD\b, crash (i), "unhandled exception" (i)
static bool is_fatal_line(const std::string& s) {
    return word_at(s, "FATAL", true, true) || word_at(s, "CTD", true, false) || ihas(s, "crash") || ihas(s, "unhandled exception");
}
static const char* const ERROR_IGNORE_SUBSTRINGS[] = {"Error dialogs disabled", "Could not find a .rwm or needed files",
    "Music manager failed to get track", "failed to get a track when falling back"};
static const char* const ASSERT_IGNORE_SUBSTRINGS[] = {"Failed to find", "Failed to load", "Failed to open", "n < N Failed",
    "min <= max Failed", "bdg.construction_type_get()", "BUILDING_CONSTRUCTION_ITEM_BUILDING_NEW", "diplomatic_stance_get(",
    "Conflict Type(", "triggers tested by event"};
static const char* const CLEAN_SHUTDOWN_MARKERS[] = {"BATTLE_ALLIANCE_STATS::clear", "UI Texture Handler Closed",
    "sundry manager closed", "closing FMV", "libs called display_close()"};
static const char* const QUIT_MARKER = "libs called display_close()";
static const char* const SAVE_INCOMPAT_MARKER = "Incompatible save game with the current world map";
static const char* const DISPLAY_INIT_FAIL = "could not initialise the display on this machine";
static const char* const SURFACE_FAIL = "could not create SURFACE";
static const int LOOP_MIN_REPEATS = 8;

// ASSERT_RE = .*?\bFailed : the line up to and including the first "Failed" that starts a word. "" = none.
static std::string assert_expr(const std::string& s) {
    for (size_t p = 0;; p++) {
        p = s.find("Failed", p);
        if (p == std::string::npos) return std::string();
        if (p == 0 || !wordc((unsigned char)s[p - 1])) return s.substr(0, p + 6);
    }
}
// RESOLUTION_FAILURE_RE on line.strip(): ^Failed to (?P<what>[^.]+?)\.\s*Provided:\s*'(?P<token>[^']+)'
static bool parse_resolution_failure(const std::string& line, std::string& what, std::string& token) {
    std::string s = strip(line);
    if (!starts(s, "Failed to ")) return false;
    size_t dot = s.find('.', 10);
    if (dot == std::string::npos || dot == 10) return false;
    size_t i = dot + 1;
    while (i < s.size()) { int l = space_at(s, i); if (!l) break; i += l; }
    if (s.compare(i, 9, "Provided:") != 0) return false;
    i += 9;
    while (i < s.size()) { int l = space_at(s, i); if (!l) break; i += l; }
    if (i >= s.size() || s[i] != '\'') return false;
    size_t q = s.find('\'', i + 1);
    if (q == std::string::npos || q == i + 1) return false;
    what = strip(s.substr(10, dot - 10));
    token = strip(s.substr(i + 1, q - i - 1));
    return true;
}
// SOURCE_REF_RE = ([A-Za-z0-9_./\\-]+\.txt):(\d+)\s*$ on a stripped line
static bool source_ref(const std::string& s, std::string& file, int& line) {
    size_t e = s.size();
    while (e > 0) { int l = 0; if (!space_ending_at(s, e, l)) break; e -= l; }
    size_t d = e;
    while (d > 0 && digit((unsigned char)s[d - 1])) d--;
    if (d == e || d == 0 || s[d - 1] != ':') return false;
    size_t c = d - 1, a = c;
    auto ok = [](unsigned char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || digit(ch) || ch == '_' || ch == '.' || ch == '/' || ch == '\\' || ch == '-'; };
    while (a > 0 && ok((unsigned char)s[a - 1])) a--;
    std::string f = s.substr(a, c - a);
    if (f.size() < 5 || f.compare(f.size() - 4, 4, ".txt") != 0) return false;
    file = f;
    line = atoi(s.substr(d, e - d).c_str());
    return true;
}
// ASSET_FAIL_PATTERNS
static bool asset_fail(const std::string& s) {
    if (has(s, "PHYSICAL_GRID failed to open file") || ihas(s, "could not find named geometry")) return true;
    for (size_t p = 0;; p++) {   // MODEL_\w+ .*(?:could not|failed)  (i)
        p = ifind(s, "model_", p);
        if (p == std::string::npos) break;
        size_t e = p + 6;
        while (e < s.size() && wordc((unsigned char)s[e])) e++;
        if (e > p + 6 && e < s.size() && s[e] == ' ' && (ifind(s, "could not", e + 1) != std::string::npos || ifind(s, "failed", e + 1) != std::string::npos))
            return true;
    }
    auto ext_after = [&](size_t from) {
        return ifind(s, ".cas", from) != std::string::npos || ifind(s, ".tga", from) != std::string::npos ||
               ifind(s, ".dds", from) != std::string::npos || ifind(s, ".mesh", from) != std::string::npos;
    };
    const char* heads[] = {"could not find ", "could not load ", "could not open ", "failed to open ", "failed to load ", "failed to find "};
    for (const char* h : heads)
        for (size_t p = 0;; p++) {
            p = ifind(s, h, p);
            if (p == std::string::npos) break;
            if (ext_after(p + strlen(h))) return true;
        }
    return false;
}
// BATTLE_SETUP_PATTERNS
static bool battle_setup(const std::string& s) {
    if (has(s, "Battle Setup Phase Started") || has(s, ":ASSAULT:") || has(s, ":BESIEGE:") || has(s, "Conflict Type(") ||
        has(s, "Initialising army data for battle:") || then(s, "surrenders ", " to faction", false))
        return true;
    size_t p = s.find("siege by ");   // siege by .*? on [A-Z]
    if (p != std::string::npos)
        for (size_t q = p + 9;; q++) {
            q = s.find(" on ", q);
            if (q == std::string::npos) break;
            if (q + 4 < s.size() && s[q + 4] >= 'A' && s[q + 4] <= 'Z') return true;
        }
    return false;
}
// SCRIPT_ERROR_PATTERNS (all case-insensitive)
static bool script_error(const std::string& s) {
    if (ihas(s, "script error") || could_not_fl(s) || ihas(s, "unrecognised") || ihas(s, "unrecognized") || ihas(s, "in expanded string table"))
        return true;
    for (size_t p = 0;; p++) {   // \berror in\b
        p = ifind(s, "error in", p);
        if (p == std::string::npos) break;
        if ((p == 0 || !wordc((unsigned char)s[p - 1])) && (p + 8 >= s.size() || !wordc((unsigned char)s[p + 8]))) return true;
    }
    for (size_t p = 0;; p++) {   // \bat line\b.*\bcolumn\b
        p = ifind(s, "at line", p);
        if (p == std::string::npos) break;
        if ((p == 0 || !wordc((unsigned char)s[p - 1])) && (p + 7 >= s.size() || !wordc((unsigned char)s[p + 7]))) {
            for (size_t q = p + 7;; q++) {
                q = ifind(s, "column", q);
                if (q == std::string::npos) break;
                if (!wordc((unsigned char)s[q - 1]) && (q + 6 >= s.size() || !wordc((unsigned char)s[q + 6]))) return true;
            }
        }
    }
    return false;
}
// GAMEPLAY_ENDER_PATTERNS
static bool gameplay_ender(const std::string& s) {
    return has(s, "has gained a new trait") || has(s, "has lost a trait") || has(s, "has gained a level") || has(s, "death_type(") ||
           has(s, "has been assessed") || has(s, "Setting battle result") || then(s, "surrenders ", " to faction", false) ||
           has(s, "CAPTURE_RESIDENCE");
}
// LOAD_ENDER_PATTERNS
static bool load_ender(const std::string& s) {
    if (has(s, "Loaded BG sound descr pack") || has(s, "TrueSky - Sequence File Loaded") || then(s, "Loading ", "pack", false))
        return true;
    for (size_t p = 0;; p++) {   // Verifying \(\d+, ?\d+\)
        p = s.find("Verifying (", p);
        if (p == std::string::npos) break;
        size_t i = p + 11, a = i;
        while (i < s.size() && digit((unsigned char)s[i])) i++;
        if (i == a || i >= s.size() || s[i] != ',') continue;
        i++;
        if (i < s.size() && s[i] == ' ') i++;
        a = i;
        while (i < s.size() && digit((unsigned char)s[i])) i++;
        if (i > a && i < s.size() && s[i] == ')') return true;
    }
    for (size_t p = 0;; p++) {   // File Path: .*[\\/](data|ui)[\\/]  (i)
        p = ifind(s, "file path: ", p);
        if (p == std::string::npos) break;
        for (size_t q = p + 11; q < s.size(); q++)
            if (s[q] == '\\' || s[q] == '/') {
                size_t r = q + 1;
                if (ifind(s, "data", r) == r && r + 4 < s.size() && (s[r + 4] == '\\' || s[r + 4] == '/')) return true;
                if (ifind(s, "ui", r) == r && r + 2 < s.size() && (s[r + 2] == '\\' || s[r + 2] == '/')) return true;
            }
    }
    return false;
}
// COORD_ENDER_RE = ^-?\d+\.\d+,\s*-?\d+\.\d+,\s*-?\d+\.\d+\s*$
static bool coord_ender(const std::string& s) {
    size_t i = 0;
    auto num = [&]() {
        if (i < s.size() && s[i] == '-') i++;
        size_t a = i;
        while (i < s.size() && digit((unsigned char)s[i])) i++;
        if (i == a || i >= s.size() || s[i] != '.') return false;
        i++;
        a = i;
        while (i < s.size() && digit((unsigned char)s[i])) i++;
        return i > a;
    };
    auto ws = [&]() { while (i < s.size()) { int l = space_at(s, i); if (!l) break; i += l; } };
    if (!num()) return false;
    for (int k = 0; k < 2; k++) {
        if (i >= s.size() || s[i] != ',') return false;
        i++;
        ws();
        if (!num()) return false;
    }
    ws();
    return i == s.size();
}
// TRAIT_NOISE_RE on line.strip(): ^Current Trait: .{0,120}mismatch between attribute list and listed effects\s*$
static bool trait_noise(const std::string& line) {
    std::string s = strip(line);
    static const char P[] = "Current Trait: ", Q[] = "mismatch between attribute list and listed effects";
    size_t pn = sizeof P - 1, qn = sizeof Q - 1;
    if (!starts(s, P) || !ends(s, Q) || s.size() < pn + qn) return false;
    return cplen(s.substr(pn, s.size() - pn - qn)) <= 120;
}
// COA_FAIL_RE: Could not find a suitable place for coming of age character\s+(\S.*?)\s*$ -> group 1 ("" = no match)
static bool coa_fail(const std::string& s, std::string* name) {
    static const char P[] = "Could not find a suitable place for coming of age character";
    for (size_t p = 0;; p++) {
        p = s.find(P, p);
        if (p == std::string::npos) return false;
        size_t i = p + sizeof P - 1, a = i;
        while (i < s.size()) { int l = space_at(s, i); if (!l) break; i += l; }
        if (i == a || i >= s.size()) continue;
        std::string g = s.substr(i);
        if (!g.empty() && g.back() == '\n') g.pop_back();
        g = rstrip(g);
        if (g.empty()) continue;
        if (name) *name = g;
        return true;
    }
}
// ZERO_POS_RE: character\s+(\S.*?)\s+\([^()]*at \(0,0\)\)
static bool zero_pos(const std::string& s) {
    for (size_t h = 0;; h++) {
        h = s.find("at (0,0))", h);
        if (h == std::string::npos) return false;
        size_t p = h;
        bool found = false;
        while (p > 0) { char c = s[p - 1]; if (c == '(') { found = true; break; } if (c == ')') break; p--; }
        if (!found) continue;
        size_t paren = p - 1;   // index of '('
        int l = 0;
        if (paren == 0 || !space_ending_at(s, paren, l)) continue;
        for (size_t c = 0;; c++) {
            c = s.find("character", c);
            if (c == std::string::npos || c >= paren) break;
            size_t i = c + 9, a = i;
            while (i < s.size()) { int k = space_at(s, i); if (!k) break; i += k; }
            if (i == a) continue;
            if (i + l < paren) return true;   // the name: at least one character before the space(s) before '('
        }
    }
}
// SOUND_RAW_RE: Could not load raw file\s+(data/sounds/\S+)
static bool sound_raw(const std::string& s, std::string& file) {
    static const char P[] = "Could not load raw file";
    for (size_t p = 0;; p++) {
        p = s.find(P, p);
        if (p == std::string::npos) return false;
        size_t i = p + sizeof P - 1, a = i;
        while (i < s.size()) { int l = space_at(s, i); if (!l) break; i += l; }
        if (i == a || s.compare(i, 12, "data/sounds/") != 0) continue;
        size_t e = i + 12;
        while (e < s.size() && !space_at(s, e)) e++;
        if (e == i + 12) continue;
        file = s.substr(i, e - i);
        return true;
    }
}

// KNOWN_NOISE / ENGINE_FAILURES (cr_tables.inc)
static bool noise_rx(int id, const std::string& line) {
    switch (id) {
        case 1: return trait_noise(line);
        case 2: return coa_fail(strip(line), nullptr);
        case 3: return zero_pos(strip(line));
        default: return true;
    }
}
static const char* known_noise_category(const std::string& line) {
    for (auto& k : crt::KNOWN_NOISE)
        if (has(line, k.needle) && noise_rx(k.rx, line)) return k.key;
    return nullptr;
}
static bool is_known_noise_line(const std::string& l) { return known_noise_category(l) != nullptr; }
static const char* engine_failure_category(const std::string& line) {
    for (auto& k : crt::ENGINE_FAILURES)
        if (has(line, k.needle) && (k.rx == 0 || then(line, "Unit info image ", " missing", false))) return k.key;
    return nullptr;
}
template <size_t N> static const char* label_of(const crt::Label (&t)[N], const std::string& k) {
    for (auto& l : t) if (k == l.key) return l.label;
    return nullptr;
}

// re.sub(r"\b\d+\b", "#", s)
static std::string sub_word_digits(const std::string& s) {
    std::string o;
    size_t i = 0;
    while (i < s.size()) {
        if (digit((unsigned char)s[i]) && (i == 0 || !wordc((unsigned char)s[i - 1]))) {
            size_t e = i;
            while (e < s.size() && digit((unsigned char)s[e])) e++;
            if (e >= s.size() || !wordc((unsigned char)s[e])) { o += '#'; i = e; continue; }
            o.append(s, i, e - i);
            i = e;
            continue;
        }
        o += s[i++];
    }
    return o;
}
// re.sub(r"\d+", "#", s)
static std::string sub_digits(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (digit((unsigned char)s[i])) { while (i < s.size() && digit((unsigned char)s[i])) i++; o += '#'; }
        else o += s[i++];
    }
    return o;
}
static bool hexx(unsigned char c) { return digit(c) || (c >= 'a' && c <= 'f') || c == 'x'; }
// re.sub(r"\b[0-9a-fx]{4,}\b", "#", s)
static std::string sub_hex_words(const std::string& s) {
    std::string o;
    size_t i = 0;
    while (i < s.size()) {
        if (hexx((unsigned char)s[i]) && (i == 0 || !wordc((unsigned char)s[i - 1]))) {
            size_t e = i;
            while (e < s.size() && hexx((unsigned char)s[e])) e++;
            if (e - i >= 4 && (e >= s.size() || !wordc((unsigned char)s[e]))) { o += '#'; i = e; continue; }
        }
        o += s[i++];
    }
    return o;
}
// re.sub(r"\(?[0-9a-fx]{4,}\)?", "#", s)
static std::string sub_hex_paren(const std::string& s) {
    std::string o;
    size_t i = 0;
    while (i < s.size()) {
        size_t a = i + (s[i] == '(' ? 1 : 0), e = a;
        while (e < s.size() && hexx((unsigned char)s[e])) e++;
        if (a > i && e - a < 4) { a = i; e = i; }   // '(' then too short: the bare run from here (none: '(' is not a hex char)
        if (e - a >= 4) {
            if (e < s.size() && s[e] == ')') e++;
            o += '#';
            i = e;
            continue;
        }
        o += s[i++];
    }
    return o;
}

// ---------------------------------------------------------------- LogTail
static const unsigned long long POLL_MAX_BYTES = 32ull * 1024 * 1024;
struct LogTail {
    std::wstring path;
    unsigned long long pos = 0;
    std::string mark;
    bool has_mark = false;
    std::vector<std::string> buffer;
    long long error_count = 0, fatal_count = 0, turn_count = 0, noise_count = 0;
    Counter asserts, resolution_failures, overflow_suffixes, asset_fails, noise_counts, coa_failures, sound_raw, engine_fails;
    ODict resolution_source, assert_first_ctx, asset_fail_ctx, engine_fail_first;
    std::map<std::string, std::pair<std::string, int>> resolution_fullsrc;
    int capture = 0;   // 0 none, 1 battle setup, 2 script errors
    std::vector<std::string> captured, level_ctx, matched_lines;

    explicit LogTail(const std::wstring& p = L"", bool from_end = false) : path(p) {
        if (from_end) {
            unsigned long long size = 0;
            if (fstat(p, &size, nullptr) && read_range(p, size > 4096 ? size - 4096 : 0, size_t(size > 4096 ? 4096 : size), mark)) {
                pos = size;
                has_mark = true;
            } else { pos = 0; has_mark = false; }
        }
    }
    long long assert_count() const { return asserts.total(); }
    std::vector<std::string> poll() {
        std::vector<std::string> none;
        unsigned long long size = 0;
        if (!exists(path)) return none;
        if (!fstat(path, &size, nullptr)) return none;
        if (size < pos) { pos = 0; has_mark = false; }
        else if (has_mark) {
            std::string b;
            if (!read_range(path, pos - mark.size(), mark.size(), b)) return none;
            if (b != mark) { pos = 0; has_mark = false; }
            else if (size == pos) return none;
            else has_mark = false;
        }
        if (size == pos) return none;
        unsigned long long want = (std::min)(size - pos, POLL_MAX_BYTES);
        std::string chunk;
        read_range(path, pos, size_t(want), chunk);
        if (chunk.size() == POLL_MAX_BYTES) {
            size_t cutp = chunk.rfind('\n');
            if (cutp != std::string::npos && cutp > 0) chunk.resize(cutp + 1);
        }
        pos += chunk.size();
        std::vector<std::string> lines = splitlines(fix_utf8(chunk));
        for (auto& ln : lines) feed(ln);
        if (buffer.size() > 5000) buffer.erase(buffer.begin(), buffer.end() - 2000);
        return lines;
    }
    std::string ctx(size_t n, size_t w, const char* sep) const {
        std::vector<std::string> v;
        for (size_t i = buffer.size() > n ? buffer.size() - n : 0; i < buffer.size(); i++) v.push_back(cut(strip(buffer[i]), w));
        return join(v, sep);
    }
    void feed(const std::string& ln) {
        if (const char* nk = known_noise_category(ln)) {
            noise_count++;
            noise_counts.add(nk);
            if (!strcmp(nk, "zero_pos") && has(ln, "coming of age")) {
                std::string g;
                if (coa_fail(ln, &g)) {
                    std::string k = cut(g, 60);
                    if (coa_failures.contains(k) || coa_failures.size() < 60) coa_failures.add(k);
                }
            }
            return;
        }
        if (const char* ef = engine_failure_category(ln)) {
            engine_fails.add(ef);
            if (!engine_fail_first.contains(ef)) engine_fail_first.set(ef, cut(strip(ln), 200));
        }
        if (has(ln, "Could not load raw file")) {
            std::string f;
            if (cr::sound_raw(ln, f)) {
                std::string k = cut(f, 120);
                if (sound_raw.contains(k) || sound_raw.size() < 40) sound_raw.add(k);
                return;
            }
        }
        buffer.push_back(ln);
        std::string stripped = strip(ln);
        if (stripped == "between turns") turn_count++;
        if (starts(stripped, "====") || starts(stripped, "----")) return;
        for (const char* ig : ERROR_IGNORE_SUBSTRINGS) if (has(ln, ig)) return;
        if (has(ln, "Failed")) {
            std::string what, token;
            if (parse_resolution_failure(ln, what, token)) {
                std::string key = what + ": '" + token + "'";
                if (!resolution_failures.contains(key)) {
                    std::string src;
                    for (size_t i = buffer.size(), k = 0; i > 0 && k < 4; i--, k++) {
                        std::string f;
                        int l = 0;
                        if (source_ref(strip(buffer[i - 1]), f, l)) {
                            std::string fs = replace_all(f, "\\", "/");
                            src = fmt("%s:%d", fs.substr(fs.rfind('/') == std::string::npos ? 0 : fs.rfind('/') + 1).c_str(), l);
                            resolution_fullsrc[key] = {fs, l};
                            break;
                        }
                    }
                    resolution_source.set(key, src);
                }
                resolution_failures.add(key);
                return;
            }
            std::string am = assert_expr(ln);
            if (!am.empty()) {
                std::string expr = strip(am);
                bool ign = false;
                for (const char* ig : ASSERT_IGNORE_SUBSTRINGS) if (has(expr, ig)) ign = true;
                if (!ign) {
                    if (!asserts.contains(expr)) assert_first_ctx.set(expr, ctx(4, 120, "\n"));
                    asserts.add(expr);
                }
            }
            if (has(ln, "uni_char_string") && overflow_suffixes.size() < 40) {
                std::string suf = strip(ln.substr(ln.find("Failed") + 6));
                if (!suf.empty()) {
                    suf = cut(strip(sub_digits(sub_hex_paren(suf))), 60);
                    if (!suf.empty()) overflow_suffixes.add(suf);
                }
            }
        }
        if ((has(ln, "Uknown settlement level") || has(ln, "Unknown settlement level")) && level_ctx.size() < 3)
            level_ctx.push_back(ctx(8, 80, " | "));
        if ((has(ln, "PHYSICAL_GRID") || has(ln, "geometry") || has(ln, "could not find") || has(ln, "could not load") ||
             has(ln, "could not open") || has(ln, "failed to open") || has(ln, "failed to load")) && asset_fail(ln)) {
            std::string key = cut(sub_hex_words(stripped), 120);
            if (!asset_fails.contains(key) && asset_fails.size() < 40) asset_fail_ctx.set(key, ctx(4, 110, "\n"));
            asset_fails.add(key);
        }
        bool is_err = is_error_line(ln), is_fat = is_fatal_line(ln);
        if (is_err) error_count++;
        if (is_fat) fatal_count++;
        if ((is_err || is_fat) && matched_lines.size() < 2000) matched_lines.push_back(ln);
        if ((capture == 1 && battle_setup(ln)) || (capture == 2 && script_error(ln))) {
            captured.push_back(ln);
            if (captured.size() > 60) captured.erase(captured.begin(), captured.end() - 60);
        }
    }
    bool behind() const { unsigned long long s = 0; return exists(path) && fstat(path, &s, nullptr) && s > pos; }
    void drain() { for (int g = 0; g < 100000; g++) if (poll().empty() && !behind()) break; }
};

// last n non-blank lines from the final 64 KB
static std::vector<std::string> last_nonblank_lines(const std::wstring& path, size_t n) {
    unsigned long long size = 0;
    std::string d;
    if (!fstat(path, &size, nullptr) || !read_range(path, size > 65536 ? size - 65536 : 0, size_t(size > 65536 ? 65536 : size), d))
        return {};
    std::vector<std::string> out;
    for (auto& l : splitlines(fix_utf8(d))) if (!strip(l).empty()) out.push_back(l);
    if (out.size() > n) out.erase(out.begin(), out.end() - n);
    return out;
}
// last max_lines lines, reading only from the end (window doubles up to 16 MB)
static std::string tail_bytes(const std::wstring& path, size_t max_lines) {
    if (!exists(path)) return std::string();
    unsigned long long size = 0;
    if (!fstat(path, &size, nullptr)) return "[crash_reporter] could not read " + u8(base(path)) + "\n";
    const unsigned long long CAP = 16ull * 1024 * 1024;
    unsigned long long window = (std::min)({size, CAP, std::max<unsigned long long>(256 * 1024, max_lines * 512ull)});
    std::string data;
    for (;;) {
        if (!read_range(path, size - window, size_t(window), data)) return "[crash_reporter] could not read " + u8(base(path)) + "\n";
        if (window >= size || window >= CAP || (size_t)std::count(data.begin(), data.end(), '\n') > max_lines) break;
        window = (std::min)({size, CAP, window * 2});
    }
    if (data.empty()) return std::string();
    std::vector<std::string> lines = splitlines(fix_utf8(data));
    if (window < size && !lines.empty()) lines.erase(lines.begin());
    if (lines.size() > max_lines) lines.erase(lines.begin(), lines.end() - max_lines);
    return join(lines, "\n");
}
static std::vector<std::string> read_log_head(const std::wstring& p, size_t max = 262144) {
    std::string b;
    if (!read_range(p, 0, max, b)) return {};
    return splitlines(fix_utf8(b));
}

}  // namespace cr
