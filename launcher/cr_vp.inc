// cr_vp.inc - the native crash reporter's virtual player battle uploads, AI watch zip and verbatim script errors.
// Port of RIS-CrashReporter crash_reporter.py v0.1.75: turbo_ini_value, vplayer_setting, vp_head_ts, VpLogCutter,
// battle_record_rows, vp_bundle, VpBattleWatcher (thread, battle_logs_sent.txt ledger, battle_logs_unsent spool of at
// most 20, late send, finish()), extract_aiwatch, extract_script_errors. Names follow the Python so the two read side
// by side; text, file names, ledger/spool formats and limits are the same.
//
// RR Turbo's test battle AI (the virtual player: vplayer=<alliance> in rtwturbo.ini) writes every battle it commands
// into battle_ai.log next to rtwturbo.dll. That file grows past 100k lines, so it is never sent whole: while the game
// runs, VpBattleWatcher (its own thread - the game never waits for it) cuts each finished battle out of it (its
// "=== battle" header up to its "vp battle over" line), adds that battle's rows of battle_record.tsv when the DLL
// writes one and the game's replay (temp/battle.rpy - rewritten at every battle, so it is taken once the battle is
// over and the file has settled), and posts them as one LZMA zip. Only when rtwturbo*.dll is loaded in the running
// game, while that DLL's rtwturbo.ini has vplayer on, and only battles with the virtual player's "vp alliance N taken"
// line; each battle once (battle_logs_sent.txt beside the reporter); an upload that fails waits in battle_logs_unsent\
// for the next session.
//
// Include once into the single translation unit after windows.h, cr_core.inc, cr_net.inc, lzma_enc.inc, cr_ailog.inc
// and cr_dump.inc. C++14. Python's regexes are hand matchers (ASCII digits for \d).
// Python text-mode files on Windows write "\n" as "\r\n": the ledger and the spooled .txt are written the same way.
#ifndef CR_VP_INC
#define CR_VP_INC

#include <mutex>
#include <stdexcept>

namespace crvp {

// ---------------------------------------------------------------- hooks the caller sets
static void (*g_say)(const std::string&) = nullptr;   // console line (Python print / banner)
static void (*g_log)(const std::string&) = nullptr;   // crash_reporter.log line (Python log_line)
// the upload; a test points it at a stub. Same contract as cr::post_to_discord.
static bool (*g_post)(const std::string& url, const std::string& message, const cr::Files& attachments,
                      const std::string& status, int& http_status, cr::PostError& err) = cr::post_to_discord;

static void log_line(const std::string& s) { if (g_log) g_log(s); }
static void banner(const std::string& s) { if (g_say) g_say(s); if (g_log) g_log(s); }

static const char* const APP_NAME = "RIS Crash Reporter";
static const char* const VP_SENT_FILE = "battle_logs_sent.txt";
static const char* const VP_SPOOL_DIR = "battle_logs_unsent";
static const int VP_SPOOL_MAX = 20;                         // unsent bundles kept for the next session, at most
static const int VP_POLL_S = 5;
static const unsigned long long VP_READ_BACK = 8ull * 1024 * 1024;   // first look at a log: this far back
static const size_t VP_MAX_LINES = 60000;                   // the DLL stops at 20000 lines a battle; a cap for the rest
static const double VP_REPLAY_SETTLE_S = 30;                // battle.rpy is still rewritten for a while after the end ...
static const double VP_REPLAY_WAIT_S = 15 * 60;             // ... taken as it is after this long
static const double VP_NO_REPLAY_S = 180;                   // no replay this long after the battle ended: sent without

// %LOCALAPPDATA%\Feral Interactive\Total War ROME REMASTERED\VFS\Local\Rome\temp
static std::wstring game_temp_dir() {
    return cr::env(L"LOCALAPPDATA") + L"\\Feral Interactive\\Total War ROME REMASTERED\\VFS\\Local\\Rome\\temp";
}
// %LOCALAPPDATA%\RIS-AIWatch\sessions.txt
static std::wstring aiwatch_sessions_file() { return cr::env(L"LOCALAPPDATA") + L"\\RIS-AIWatch\\sessions.txt"; }

namespace detail {

// ---------------------------------------------------------------- small helpers
inline std::wstring jp(const std::wstring& a, const std::wstring& b) { return crdump::detail::join(a, b); }
inline std::wstring lw(const std::wstring& s) { return crdump::detail::lower_w(s); }

// pathlib's string form of a Windows path, roughly: '/' -> '\', repeated separators collapsed (a leading UNC '\\'
// kept), '.' parts dropped, no trailing separator except at a drive root.
inline std::wstring norm_path(std::wstring p) {
    for (auto& c : p) if (c == L'/') c = L'\\';
    std::wstring o;
    size_t i = 0;
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') { o = L"\\\\"; i = 2; }
    for (; i < p.size(); i++) {
        if (p[i] == L'\\' && !o.empty() && o.back() == L'\\') continue;
        o += p[i];
    }
    for (;;) {   // "\.\" parts
        size_t k = o.find(L"\\.\\");
        if (k == std::wstring::npos) break;
        o.erase(k, 2);
    }
    if (o.size() >= 2 && o.compare(o.size() - 2, 2, L"\\.") == 0) o.erase(o.size() - 2);
    if (o.size() >= 2 && o.compare(0, 2, L".\\") == 0) o.erase(0, 2);
    while (o.size() > 1 && o.back() == L'\\' && !(o.size() == 3 && o[1] == L':') && o != L"\\\\") o.pop_back();
    return o;
}
inline bool same_path(const std::wstring& a, const std::wstring& b) { return lw(a) == lw(b); }   // PureWindowsPath ==

// Python OSError repr for a Win32 error (the log lines carry {e!r})
inline std::string oserror_repr(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return "FileNotFoundError(2, 'No such file or directory')";
    if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return "PermissionError(13, 'Permission denied')";
    return cr::fmt("OSError(22, 'Invalid argument') [winerror %lu]", e);
}
inline const char* oserror_class(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return "FileNotFoundError";
    if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return "PermissionError";
    return "OSError";
}
inline std::string post_err_repr(const cr::PostError& e) {   // repr(urllib.error.HTTPError / URLError)
    if (e.code) return cr::fmt("<HTTPError %d: '%s'>", e.code, e.reason.c_str());
    return "URLError('" + e.reason + "')";
}

// whole file, shared read; false = could not open (err = GetLastError)
inline bool read_bytes(const std::wstring& p, std::string& out, DWORD* err = nullptr) {
    out.clear();
    HANDLE f = cr::open_read(p);
    if (f == INVALID_HANDLE_VALUE) { if (err) *err = GetLastError(); return false; }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz)) { if (err) *err = GetLastError(); CloseHandle(f); return false; }
    out.resize((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < out.size()) {
        DWORD want = DWORD(std::min<size_t>(out.size() - got, 1 << 24)), n = 0;
        if (!ReadFile(f, &out[got], want, &n, nullptr) || !n) break;
        got += n;
    }
    out.resize(got);
    CloseHandle(f);
    return true;
}

// Python text mode: universal newlines on read, "\n" -> "\r\n" on write (Windows)
inline std::string universal_newlines(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\r') { r += '\n'; if (i + 1 < s.size() && s[i + 1] == '\n') i++; }
        else r += s[i];
    }
    return r;
}
inline std::string to_crlf(const std::string& s) { return cr::replace_all(s, "\n", "\r\n"); }
inline std::string with_commas(unsigned long long v) {   // f"{v:,}"
    std::string d = std::to_string(v), r;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) r += ',';
        r += d[i];
    }
    return r;
}

// str.splitlines(keepends=True)
inline std::vector<std::string> splitlines_keep(const std::string& t) {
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
        if (br) { i += br; out.push_back(t.substr(a, i - a)); a = i; }
        else i++;
    }
    if (a < n) out.push_back(t.substr(a));
    return out;
}
// str.split() (no argument)
inline std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> v;
    size_t i = 0;
    while (i < s.size()) {
        int l = cr::space_at(s, i);
        if (l) { i += l; continue; }
        size_t a = i;
        while (i < s.size() && !cr::space_at(s, i)) i++;
        v.push_back(s.substr(a, i - a));
    }
    return v;
}

// ---------------------------------------------------------------- battle_ai.log line matchers
// ^\s*[\d.]+\s+  ; returns the index after it (npos = no match); na/nb = the [\d.]+ span
inline size_t vp_prefix(const std::string& s, size_t* na = nullptr, size_t* nb = nullptr) {
    size_t i = 0;
    while (i < s.size()) { int l = cr::space_at(s, i); if (!l) break; i += l; }
    size_t a = i;
    while (i < s.size() && (cr::digit((unsigned char)s[i]) || s[i] == '.')) i++;
    if (i == a) return std::string::npos;
    size_t b = i;
    while (i < s.size()) { int l = cr::space_at(s, i); if (!l) break; i += l; }
    if (i == b) return std::string::npos;
    if (na) *na = a;
    if (nb) *nb = b;
    return i;
}
inline bool lit(const std::string& s, size_t& i, const char* t) {
    size_t n = strlen(t);
    if (s.compare(i, n, t) != 0) return false;
    i += n;
    return true;
}
inline size_t digits(const std::string& s, size_t& i) {
    size_t a = i;
    while (i < s.size() && cr::digit((unsigned char)s[i])) i++;
    return i - a;
}
inline bool word_end(const std::string& s, size_t i) { return i >= s.size() || !cr::wordc((unsigned char)s[i]); }   // \b after \w

// VP_HEAD_RE ^\s*[\d.]+\s+=== battle \d+, (\d{4}-\d\d-\d\d \d\d:\d\d)\b ; date = group 1
inline bool match_head(const std::string& s, std::string* date = nullptr) {
    size_t i = vp_prefix(s);
    if (i == std::string::npos || !lit(s, i, "=== battle ") || !digits(s, i) || !lit(s, i, ", ")) return false;
    size_t a = i;
    static const char shape[] = "dddd-dd-dd dd:dd";
    for (size_t k = 0; k < sizeof shape - 1; k++, i++) {
        if (i >= s.size()) return false;
        if (shape[k] == 'd' ? !cr::digit((unsigned char)s[i]) : s[i] != shape[k]) return false;
    }
    if (!word_end(s, i)) return false;
    if (date) *date = s.substr(a, i - a);
    return true;
}
// VP_TAKEN_RE ^\s*[\d.]+\s+vp alliance (\d+) taken\b
inline bool match_taken(const std::string& s) {
    size_t i = vp_prefix(s);
    return i != std::string::npos && lit(s, i, "vp alliance ") && digits(s, i) && lit(s, i, " taken") && word_end(s, i);
}
// VP_OVER_RE ^\s*([\d.]+)\s+vp battle over\b ; secs = group 1
inline bool match_over(const std::string& s, std::string* secs = nullptr) {
    size_t a = 0, b = 0, i = vp_prefix(s, &a, &b);
    if (i == std::string::npos || !lit(s, i, "vp battle over") || !word_end(s, i)) return false;
    if (secs) *secs = s.substr(a, b - a);
    return true;
}
// VP_REPORT_RE ^\s*[\d.]+\s+vp report: (\d+ decisions.*)$ ; rep = group 1
inline bool match_report(const std::string& s, std::string* rep) {
    size_t i = vp_prefix(s);
    if (i == std::string::npos || !lit(s, i, "vp report: ")) return false;
    size_t a = i;
    if (!digits(s, i) || !lit(s, i, " decisions")) return false;
    size_t nl = s.find('\n', i);   // . stops at \n; $ = end, or before a final \n
    if (nl != std::string::npos && nl != s.size() - 1) return false;
    if (rep) *rep = s.substr(a, (nl == std::string::npos ? s.size() : nl) - a);
    return true;
}
// float(str) of [\d.]+ ; Python raises ValueError for "1.2.3" or "."
inline double py_float(const std::string& t) {
    size_t dots = std::count(t.begin(), t.end(), '.');
    if (dots > 1 || t == ".") throw std::runtime_error("ValueError(\"could not convert string to float: '" + t + "'\")");
    return atof(t.c_str());
}

// ---------------------------------------------------------------- SHA-1 (hashlib.sha1(...).hexdigest())
inline std::string sha1_hex(const std::string& msg) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::string m = msg;
    uint64_t bits = (uint64_t)msg.size() * 8;
    m += (char)0x80;
    while (m.size() % 64 != 56) m += (char)0;
    for (int k = 7; k >= 0; k--) m += (char)(bits >> (8 * k));
    auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[80];
        for (int t = 0; t < 16; t++)
            w[t] = (uint32_t)(unsigned char)m[off + 4 * t] << 24 | (uint32_t)(unsigned char)m[off + 4 * t + 1] << 16 |
                   (uint32_t)(unsigned char)m[off + 4 * t + 2] << 8 | (uint32_t)(unsigned char)m[off + 4 * t + 3];
        for (int t = 16; t < 80; t++) w[t] = rol(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int t = 0; t < 80; t++) {
            uint32_t f, k;
            if (t < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (t < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t tmp = rol(a, 5) + f + e + k + w[t];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string o;
    for (int i = 0; i < 5; i++) o += cr::fmt("%08x", h[i]);
    return o;
}

}  // namespace detail

// ---------------------------------------------------------------- rtwturbo.ini
// A key of rtwturbo.ini's [rtwturbo] section, as the DLL reads it (the first one counts). false = not there.
static bool turbo_ini_value(const std::wstring& ini, const std::string& key, std::string& out) {
    bool ok = false;
    std::string text = cr::read_text_sig(ini, &ok);
    if (!ok) return false;
    std::string sec;
    for (auto& ln : cr::splitlines(text)) {
        std::string s = cr::strip(ln);
        if (cr::starts(s, "[") && cr::ends(s, "]")) {
            sec = cr::lower(cr::strip(s.size() >= 2 ? s.substr(1, s.size() - 2) : std::string()));
        } else if (sec == "rtwturbo" && s.find('=') != std::string::npos && !cr::starts(s, ";") && !cr::starts(s, "#")) {
            size_t e = s.find('=');
            if (cr::lower(cr::strip(s.substr(0, e))) == key) { out = cr::strip(s.substr(e + 1)); return true; }
        }
    }
    return false;
}

// The alliance rtwturbo.ini gives the virtual player ("0".."7"); false = off. Like the DLL (vplayer.inc): off, blank,
// missing or anything but a number 0-7 is off.
static bool vplayer_setting(const std::wstring& ini, std::string& out) {
    std::string v;
    if (!turbo_ini_value(ini, "vplayer", v) || v.size() != 1 || v[0] < '0' || v[0] > '7') return false;
    out = v;
    return true;
}

// The local start time in a battle_ai.log '=== battle N, YYYY-MM-DD HH:MM' header. false = none.
static bool vp_head_ts(const std::string& line, double& ts) {
    std::string d;
    if (!detail::match_head(line, &d)) return false;
    int y = atoi(d.substr(0, 4).c_str()), mo = atoi(d.substr(5, 2).c_str()), dy = atoi(d.substr(8, 2).c_str());
    int hh = atoi(d.substr(11, 2).c_str()), mm = atoi(d.substr(14, 2).c_str());
    if (y < 1 || mo < 1 || mo > 12 || dy < 1 || hh > 23 || mm > 59) return false;   // strptime's ValueError
    static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int md = dm[mo - 1] + ((mo == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ? 1 : 0);
    if (dy > md) return false;
    tm t{};
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = dy; t.tm_hour = hh; t.tm_min = mm; t.tm_isdst = -1;
    __time64_t r = _mktime64(&t);
    if (r == (__time64_t)-1) return false;   // OverflowError
    ts = (double)r;
    return true;
}

// ---------------------------------------------------------------- VpLogCutter
// battle_ai.log lines in, in order -> the battles the virtual player commanded, each from its '=== battle' header to
// its 'vp battle over' line. A battle without the virtual player's 'taken' line is none of them.
struct VpLogCutter {
    std::vector<std::string> cur;
    bool has_cur = false, taken = false;
    int heads = 0;

    // Forget the battle in progress (the header count stays: it orders battles against the next one).
    void reset() { cur.clear(); has_cur = false; taken = false; }

    // (battle lines, number of its header) for every battle that ended in these lines.
    std::vector<std::pair<std::vector<std::string>, int>> feed(const std::vector<std::string>& lines) {
        std::vector<std::pair<std::vector<std::string>, int>> done;
        for (auto& ln : lines) {
            if (detail::match_head(ln)) {
                cur.assign(1, ln);
                has_cur = true;
                taken = false;
                heads++;
                continue;
            }
            if (!has_cur) continue;
            bool over = detail::match_over(ln);
            if (cur.size() < VP_MAX_LINES || over) cur.push_back(ln);
            if (detail::match_taken(ln)) taken = true;
            else if (over) {
                if (taken) done.push_back(std::make_pair(std::move(cur), heads));
                reset();
            }
        }
        return done;
    }

    // The battle still running when the log ends (the game closed or crashed in it), if the virtual player had it.
    bool open_battle(std::vector<std::string>& out) const {
        if (!has_cur || !taken) return false;
        out = cur;
        return true;
    }
};

// ---------------------------------------------------------------- battle_record.tsv / the bundle
// The last battle's rows of battle_record.tsv: from its header line ('battle<TAB>tick...', written before each
// battle's first rows) to the end. "" when the file is not there or was not written during this battle.
static std::string battle_record_rows(const std::wstring& tsv, double since_ts, size_t max_bytes = 16 * 1024 * 1024) {
    unsigned long long size = 0;
    double mt = 0;
    if (!cr::fstat(tsv, &size, &mt)) return std::string();
    if (mt < since_ts - 60) return std::string();
    std::string data;
    if (!cr::read_range(tsv, size > max_bytes ? size - max_bytes : 0, max_bytes, data)) return std::string();
    size_t i = data.rfind("\nbattle\ttick\t");
    if (i != std::string::npos) return data.substr(i + 1);
    if (data.compare(0, 12, "battle\ttick\t") == 0) return data;
    size_t j = data.find('\n');   // a battle longer than the window: its last max_bytes, whole lines
    return j != std::string::npos ? data.substr(j + 1) : std::string();
}

// One LZMA zip: the battle's battle_ai.log lines, its battle_record rows, its replay, the settings. Over max_bytes the
// rows go first, then the replay, then the oldest log lines. names = what is in it. replay "" = none.
static std::string vp_bundle(const std::string& stamp, const std::vector<std::string>& section, const std::string& rows,
                             const std::string& replay, const std::string& settings, std::vector<std::string>& names,
                             size_t max_bytes = cr::MAX_REPORT_BYTES) {
    std::string log;
    for (auto& s : section) log += s;
    std::vector<crdump::ZipIn> parts(2), extra;
    parts[0].name = "battle_ai_" + stamp + ".log";
    parts[0].data = log;
    parts[1].name = "settings.txt";
    parts[1].data = settings;
    if (!rows.empty()) { crdump::ZipIn z; z.name = "battle_record_" + stamp + ".tsv"; z.data = rows; extra.push_back(z); }
    if (!replay.empty()) { crdump::ZipIn z; z.name = "battle_" + stamp + ".rpy"; z.data = replay; extra.push_back(z); }
    auto build = [](const std::vector<crdump::ZipIn>& a, const std::vector<crdump::ZipIn>& b) {
        std::vector<crdump::ZipIn> f(a);
        f.insert(f.end(), b.begin(), b.end());
        return crdump::zip_build(f, 14);
    };
    std::string blob = build(parts, extra);
    while (blob.size() > max_bytes && !extra.empty()) {
        extra.erase(extra.begin());
        blob = build(parts, extra);
    }
    while (blob.size() > max_bytes && log.size() > 4096) {
        log = log.substr(log.size() / 2);
        size_t nl = log.find('\n');
        log = log.substr(nl == std::string::npos ? 0 : nl + 1);
        parts[0].data = "(older lines of this battle left out to fit)\n" + log;
        blob = build(parts, std::vector<crdump::ZipIn>());
    }
    names.clear();
    for (auto& p : parts) names.push_back(p.name);
    for (auto& p : extra) names.push_back(p.name);
    return blob;
}

// ---------------------------------------------------------------- VpBattleWatcher
// Sends each battle the virtual player commanded, while the game runs. Only players who run the game through RR
// Turbo: it does nothing at all - no thread, no file read, no message, not even a late one from battle_logs_unsent\ -
// until rtwturbo*.dll is seen loaded in THIS game process (add_modules, from the reporter's module sampling).
// script_dir = the folder Python's script_dir() gave (ledger + spool live there); app_version = APP_VERSION.
class VpBattleWatcher {
public:
    std::string webhook, tester, app_version;
    double started;
    std::wstring script_dir, game_temp;          // game_temp = GAME_TEMP (a test may point it elsewhere)
    std::vector<std::wstring> dirs;
    int sent = 0, spooled = 0;
    std::wstring ledger;
    std::unordered_set<std::string> done_keys;

    VpBattleWatcher(const std::string& webhook_, const std::string& tester_, double started_ts, const std::wstring& script_dir_,
                    const std::string& app_version_ = "0.2.0")
        : webhook(webhook_), tester(tester_), app_version(app_version_), started(started_ts), script_dir(script_dir_),
          game_temp(game_temp_dir()) {
        stop_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ledger = detail::jp(script_dir, cr::wd(VP_SENT_FILE));
        bool ok = false;
        std::string t = cr::read_text(ledger, &ok);
        if (ok) for (auto& k : detail::split_ws(t)) done_keys.insert(k);
    }
    ~VpBattleWatcher() {
        if (stop_ev) SetEvent(stop_ev);
        if (thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
        if (stop_ev) CloseHandle(stop_ev);
    }
    VpBattleWatcher(const VpBattleWatcher&) = delete;
    VpBattleWatcher& operator=(const VpBattleWatcher&) = delete;

    bool thread_started() const { return thread != nullptr; }

    // rtwturbo*.dll among the game's modules (a dev build too): its folder, which holds rtwturbo.ini and battle_ai.log,
    // is watched from now on. The first one starts the watcher thread.
    void add_modules(const std::vector<std::wstring>& paths) {
        for (auto p : paths) {
            for (auto& c : p) if (c == L'/') c = L'\\';
            size_t bs = p.rfind(L'\\');
            std::wstring nm = detail::lw(bs == std::wstring::npos ? p : p.substr(bs + 1));
            if (nm.size() < 12 || nm.compare(0, 8, L"rtwturbo") != 0 || nm.compare(nm.size() - 4, 4, L".dll") != 0) continue;
            bool word = true;
            for (size_t i = 8; i < nm.size() - 4; i++)
                if (!(nm[i] == L'_' || IsCharAlphaNumericW(nm[i]))) { word = false; break; }
            if (!word) continue;
            std::wstring d = detail::norm_path(crdump::detail::parent_of(detail::norm_path(p)));
            std::lock_guard<std::recursive_mutex> g(lock);
            bool have = false;
            for (auto& x : dirs) if (detail::same_path(x, d)) have = true;
            if (have || !cr::is_file(detail::jp(d, L"rtwturbo.ini"))) continue;
            dirs.push_back(d);
            log_line("[vpbattle] RR Turbo loaded from " + cr::u8(d) + ": watching its battle_ai.log");
            if (!thread && WaitForSingleObject(stop_ev, 0) != WAIT_OBJECT_0) start();
        }
    }

    int battles() {
        std::lock_guard<std::recursive_mutex> g(lock);
        return sent + spooled + int(pending.size());
    }

    // The game has closed: the last battle's replay is final now, and a battle the game closed in goes too.
    void finish() {
        SetEvent(stop_ev);
        {
            std::lock_guard<std::recursive_mutex> g(lock);
            if (dirs.empty()) return;   // RR Turbo never loaded in this game: nothing at all
        }
        if (thread) WaitForSingleObject(thread, 180 * 1000);
        try { poll(true); }
        catch (const std::exception& e) { log_line(std::string("[vpbattle] final poll: ") + e.what()); }
        catch (...) { log_line("[vpbattle] final poll: unknown error"); }
    }

    void poll(bool final_) {
        std::lock_guard<std::recursive_mutex> g(lock);
        std::vector<std::wstring> ds(dirs);
        for (auto& d : ds) read_(d, final_);
        pending_(final_);
    }

    // Bundles an earlier session could not upload. Each is removed from the folder once it is in the channel.
    void send_spooled() {
        std::wstring sp = detail::jp(script_dir, cr::wd(VP_SPOOL_DIR));
        if (!cr::is_dir(sp)) return;
        std::vector<std::wstring> zips = spool_zips(sp);
        for (auto& z : zips) {
            std::wstring t = z + L".txt";
            std::string zname = cr::u8(cr::base(z));
            std::string text = "Virtual player battle", blob;
            DWORD e = 0;
            if (cr::exists(t)) {
                std::string raw;
                if (!detail::read_bytes(t, raw, &e)) { log_line("[vpbattle] " + zname + " still not sent: " + detail::oserror_repr(e)); return; }
                text = detail::universal_newlines(raw);
            }
            if (!detail::read_bytes(z, blob, &e)) { log_line("[vpbattle] " + zname + " still not sent: " + detail::oserror_repr(e)); return; }
            int st = 0;
            cr::PostError pe;
            cr::Files files;
            files.push_back(std::make_pair(zname, blob));
            if (!g_post(webhook, text + "\n(sent late: kept from an earlier session)", files, "vpbattle", st, pe)) {
                log_line("[vpbattle] " + zname + " still not sent: " + detail::post_err_repr(pe));
                return;   // offline / webhook down: try again next session
            }
            log_line("[vpbattle] sent late " + zname);
            DeleteFileW(z.c_str());
            DeleteFileW(t.c_str());
        }
    }

private:
    struct LogState {
        unsigned long long pos = 0;
        std::string rest;
        VpLogCutter cut;
        bool partial = false;
    };
    struct Pending {
        std::string key;
        std::vector<std::string> sec;
        std::wstring dir, log;
        int head = 0;
        double hts = 0, over = 0;
        std::string rows;
        bool finished = true;
    };
    std::recursive_mutex lock;
    HANDLE stop_ev = nullptr, thread = nullptr;
    std::map<std::wstring, LogState> logs;   // lower-cased battle_ai.log path -> read state
    std::vector<Pending> pending;            // finished battles waiting for their replay

    static DWORD WINAPI thunk(LPVOID p) { static_cast<VpBattleWatcher*>(p)->run_(); return 0; }
    void start() { thread = CreateThread(nullptr, 0, thunk, this, 0, nullptr); }

    void run_() {
        try { send_spooled(); }
        catch (const std::exception& e) { log_line(std::string("[vpbattle] spool: ") + e.what()); }
        catch (...) { log_line("[vpbattle] spool: unknown error"); }
        while (WaitForSingleObject(stop_ev, 0) != WAIT_OBJECT_0) {
            try { poll(false); }
            catch (const std::exception& e) { log_line(std::string("[vpbattle] poll: ") + e.what()); }
            catch (...) { log_line("[vpbattle] poll: unknown error"); }
            WaitForSingleObject(stop_ev, VP_POLL_S * 1000);
        }
    }

    // *.zip in the spool, sorted like Python's sorted(sp.glob("*.zip")) (case-folded)
    static std::vector<std::wstring> spool_zips(const std::wstring& sp) {
        std::vector<std::wstring> v;
        for (auto& f : cr::list_dir(sp, L"*.zip", true)) {
            std::wstring l = detail::lw(cr::base(f));
            if (l.size() >= 4 && l.compare(l.size() - 4, 4, L".zip") == 0) v.push_back(f);   // not the 8.3 "*.zipx" matches
        }
        std::sort(v.begin(), v.end(), [](const std::wstring& a, const std::wstring& b) { return detail::lw(a) < detail::lw(b); });
        return v;
    }

    void read_(const std::wstring& d, bool final_) {
        std::wstring log = detail::jp(d, L"battle_ai.log");
        unsigned long long size = 0;
        if (!cr::fstat(log, &size, nullptr)) return;
        std::wstring lk = detail::lw(log);
        auto it = logs.find(lk);
        if (it == logs.end()) {
            LogState s;
            s.pos = size > VP_READ_BACK ? size - VP_READ_BACK : 0;
            s.partial = size > VP_READ_BACK;
            it = logs.insert(std::make_pair(lk, s)).first;
        }
        LogState& st = it->second;
        if (size < st.pos) {   // the log was emptied or replaced
            st.pos = 0; st.rest.clear(); st.partial = false;
            st.cut.reset();
        }
        std::string vp;
        if (!vplayer_setting(detail::jp(d, L"rtwturbo.ini"), vp)) {
            // vplayer off: nothing of this log is read or sent; reading picks up from here if it is switched on
            st.pos = size; st.rest.clear(); st.partial = false;
            st.cut.reset();
            return;
        }
        if (size > st.pos) {
            HANDLE f = cr::open_read(log);
            if (f == INVALID_HANDLE_VALUE) throw std::runtime_error(detail::oserror_repr(GetLastError()));
            CloseHandle(f);
            std::string data;
            cr::read_range(log, st.pos, size_t(std::min<unsigned long long>(size - st.pos, 32ull * 1024 * 1024)), data);
            st.pos += data.size();
            data = st.rest + data;
            size_t cut = (final_ && st.pos >= size) ? data.size() : (data.rfind('\n') == std::string::npos ? 0 : data.rfind('\n') + 1);
            st.rest = data.substr(cut);
            std::vector<std::string> lines = detail::splitlines_keep(cr::fix_utf8(data.data(), cut));
            if (st.partial && !lines.empty()) lines.erase(lines.begin());   // read back from the middle of a line
            st.partial = false;
            for (auto& b : st.cut.feed(lines)) battle_(b.first, d, lk, b.second, true);
        }
        if (final_) {
            std::vector<std::string> ob;
            if (st.cut.open_battle(ob)) {
                ob.push_back("(battle_ai.log ends here: the game closed during this battle)\n");
                battle_(ob, d, lk, st.cut.heads, false);
            }
            st.cut.reset();
        }
    }

    void battle_(const std::vector<std::string>& sec, const std::wstring& d, const std::wstring& lk, int head, bool finished) {
        std::string all;
        for (auto& s : sec) all += s;
        std::string key = detail::sha1_hex(all);
        double hts = 0;
        bool have_ts = vp_head_ts(sec[0], hts);
        if (done_keys.count(key)) return;
        for (auto& b : pending) if (b.key == key) return;
        if (!have_ts || hts < started - 120) return;   // a battle of an earlier session
        Pending p;
        p.key = key; p.sec = sec; p.dir = d; p.log = lk; p.head = head; p.hts = hts; p.over = cr::now_ts();
        p.rows = battle_record_rows(detail::jp(d, L"battle_record.tsv"), hts);
        p.finished = finished;
        pending.push_back(std::move(p));
    }

    void pending_(bool final_) {
        double now = cr::now_ts();
        std::wstring rp = detail::jp(game_temp, L"battle.rpy");
        std::vector<Pending> copy(pending);
        for (auto& b : copy) {
            double mt = 0;
            if (!cr::fstat(rp, nullptr, &mt)) mt = 0.0;
            bool fresh = mt >= b.hts - 60;
            std::string replay, note;
            if (logs[b.log].cut.heads > b.head) {
                note = "replay left out: the next battle had started (it overwrites battle.rpy)";
            } else if (!fresh) {
                if (!final_ && now - b.over < VP_NO_REPLAY_S) continue;
                note = "no replay of this battle in the game's temp folder";
            } else if (!final_ && now - mt < VP_REPLAY_SETTLE_S && now - b.over < VP_REPLAY_WAIT_S) {
                continue;   // the game is still writing it
            } else {
                DWORD e = 0;
                if (!detail::read_bytes(rp, replay, &e)) { replay.clear(); note = std::string("replay could not be read (") + detail::oserror_class(e) + ")"; }
            }
            for (size_t i = 0; i < pending.size(); i++) if (pending[i].key == b.key) { pending.erase(pending.begin() + i); break; }
            send_(b, replay, note);
        }
    }

    void send_(const Pending& b, const std::string& replay, const std::string& note) {
        const std::wstring& d = b.dir;
        const std::vector<std::string>& sec = b.sec;
        std::wstring ini = detail::jp(d, L"rtwturbo.ini");
        std::string stamp = cr::now_str("%Y%m%d_%H%M", (time_t)b.hts);
        std::vector<std::string> settings;
        bool ok = false;
        std::string ver = cr::read_text(detail::jp(d, L"VERSION.txt"), &ok);
        if (ok) settings.push_back("package " + cr::strip(detail::universal_newlines(ver)));
        settings.push_back(std::string("reporter ") + APP_NAME + " v" + app_version + ", folder " + cr::u8(d));
        std::string it = cr::read_text_sig(ini, &ok);
        if (ok)
            for (auto& s : cr::splitlines(it)) {
                std::string t = cr::strip(s);
                if (!t.empty() && !cr::starts(t, ";") && !cr::starts(t, "#")) settings.push_back(t);
            }
        std::vector<std::string> names;
        std::string blob = vp_bundle(stamp, sec, b.rows, replay, cr::join(settings, "\n") + "\n", names);
        std::string secs, num;
        if (detail::match_over(sec.back(), &num)) secs = cr::fmt(", %.0f s of battle", detail::py_float(num));
        std::string side, brain;
        if (!vplayer_setting(ini, side)) side = "?";
        if (!turbo_ini_value(ini, "vplayer_brain", brain) || brain.empty()) brain = "v0";
        std::string rep;
        for (auto& x : sec) if (detail::match_report(x, &rep)) break;
        std::vector<std::string> msg;
        msg.push_back("Virtual player battle - " + tester);
        msg.push_back("Started " + cr::now_str("%Y-%m-%d %H:%M", (time_t)b.hts) + secs + "; virtual player = alliance " + side +
                      " (" + brain + ")");
        if (!b.finished) msg.push_back("UNFINISHED: the game closed during this battle");
        if (!rep.empty()) msg.push_back("vp report: " + cr::cut(rep, 300));
        msg.push_back(detail::with_commas(sec.size()) + " log lines; zip " + cr::fmt("%u", unsigned(blob.size() / 1024)) +
                      " KB: " + cr::join(names, ", "));
        if (!note.empty()) msg.push_back(note);
        std::string text = cr::join(msg, "\n");
        std::string name = "vp_battle_" + stamp + "_" + b.key.substr(0, 8) + ".zip";
        int st = 0;
        cr::PostError pe;
        cr::Files files;
        files.push_back(std::make_pair(name, blob));
        if (g_post(webhook, text, files, "vpbattle", st, pe)) {
            sent++;
            log_line("[vpbattle] sent " + name + cr::fmt(" (%u bytes)", unsigned(blob.size())));
            banner("Battle log sent (battle against the virtual player).");
        } else {
            log_line("[vpbattle] upload failed, kept for the next session: " + detail::post_err_repr(pe));
            spool_(name, text, blob);
        }
        done_keys.insert(b.key);
        if (!cr::append_file(ledger, b.key + "\r\n")) log_line("[vpbattle] ledger: " + detail::oserror_repr(GetLastError()));
    }

    void spool_(const std::string& name, const std::string& text, const std::string& blob) {
        std::wstring sp = detail::jp(script_dir, cr::wd(VP_SPOOL_DIR));
        if (!CreateDirectoryW(sp.c_str(), nullptr) && !cr::is_dir(sp)) {
            log_line("[vpbattle] spool " + name + ": " + detail::oserror_repr(GetLastError()));
            return;
        }
        if ((int)spool_zips(sp).size() >= VP_SPOOL_MAX) {
            log_line(cr::fmt("[vpbattle] %s is full (%d); ", VP_SPOOL_DIR, VP_SPOOL_MAX) + name + " not kept");
            return;
        }
        std::wstring z = detail::jp(sp, cr::wd(name));
        if (!cr::write_file(z, blob)) { log_line("[vpbattle] spool " + name + ": " + detail::oserror_repr(GetLastError())); return; }
        if (!cr::write_file(z + L".txt", detail::to_crlf(text))) {
            log_line("[vpbattle] spool " + name + ": " + detail::oserror_repr(GetLastError()));
            return;
        }
        spooled++;
    }
};

// ---------------------------------------------------------------- AI watch
// AIWatch.exe (shipped with the RIS team's test launcher) reads the running game's AI state and writes one folder per
// loaded campaign (turnNNN / truelogNNN / whyNNN.txt + changes.txt). It lists every folder it opens in
// %LOCALAPPDATA%\RIS-AIWatch\sessions.txt, newest last. Zip (LZMA) the folders written since since_ts: every folder's
// changes.txt, then whole rounds (turn + truelog + why) newest first until max_bytes. false = nothing from this
// session (or it does not fit). sessions_file "" = the default.
static bool extract_aiwatch(double since_ts, std::string& blob, std::string& summary, size_t max_bytes = cr::MAX_REPORT_BYTES,
                            const std::wstring& sessions_file = std::wstring()) {
    std::wstring sf = sessions_file.empty() ? aiwatch_sessions_file() : sessions_file;
    bool ok = false;
    std::string text = cr::read_text(sf, &ok);
    if (!ok) return false;
    std::vector<std::wstring> folders;
    for (auto& ln : cr::splitlines(text)) {
        std::string s = cr::strip(ln);
        if (s.empty()) continue;
        std::wstring d = detail::norm_path(cr::wd(s));
        unsigned long long sz;
        double mt = 0;
        bool isd = false;
        if (!cr::fstat(d, &sz, &mt, &isd) || !isd || !(mt >= since_ts - 120)) continue;
        bool have = false;
        for (auto& f : folders) if (detail::same_path(f, d)) have = true;
        if (!have) folders.push_back(d);
    }
    if (folders.empty()) return false;
    struct Round { double mt; std::wstring dir; std::vector<std::wstring> fs; };
    std::vector<Round> rounds;
    std::vector<std::wstring> head;
    for (auto& d : folders) {
        std::vector<crdump::detail::Ent> ents;
        crdump::detail::list_dir(d, ents);
        std::vector<std::string> order;   // turn numbers in first-seen order (dict insertion order)
        std::map<std::string, std::vector<std::wstring>> groups;
        for (auto& e : ents) {
            if (e.dir) continue;
            std::string nm = cr::u8(e.name);
            size_t p = 0;
            if (cr::starts(nm, "truelog")) p = 7;
            else if (cr::starts(nm, "turn")) p = 4;
            else if (cr::starts(nm, "why")) p = 3;
            bool m = false;
            std::string num;
            if (p) {
                size_t i = p;
                while (i < nm.size() && cr::digit((unsigned char)nm[i])) i++;
                if (i > p && nm.substr(i) == ".txt") {
                    m = true;
                    num = nm.substr(p, i - p);
                    size_t z = num.find_first_not_of('0');
                    num = z == std::string::npos ? "0" : num.substr(z);   // int()
                }
            }
            std::wstring full = detail::jp(d, e.name);
            if (m) {
                if (!groups.count(num)) order.push_back(num);
                groups[num].push_back(full);
            } else if (nm == "changes.txt") head.push_back(full);
        }
        for (auto& t : order) {
            Round r;
            r.dir = d;
            r.fs = groups[t];
            r.mt = 0;
            bool first = true;
            for (auto& f : r.fs) {
                double mt = 0;
                cr::fstat(f, nullptr, &mt);
                if (first || mt > r.mt) r.mt = mt;
                first = false;
            }
            std::sort(r.fs.begin(), r.fs.end(), [](const std::wstring& a, const std::wstring& b) { return detail::lw(a) < detail::lw(b); });
            rounds.push_back(r);
        }
    }
    if (rounds.empty()) return false;   // AI watch ran but no round was written (menu only / quit early)
    std::stable_sort(rounds.begin(), rounds.end(), [](const Round& a, const Round& b) { return a.mt > b.mt; });

    // file contents read once
    std::map<std::wstring, std::string> cache;
    bool read_fail = false;
    auto arc = [](const std::wstring& f) {
        std::wstring par = crdump::detail::parent_of(f);
        return cr::u8(cr::base(par)) + "/" + cr::u8(cr::base(f));
    };
    auto data_of = [&](const std::wstring& f) -> const std::string& {
        auto it = cache.find(f);
        if (it != cache.end()) return it->second;
        std::string b;
        if (!detail::read_bytes(f, b)) read_fail = true;
        return cache.insert(std::make_pair(f, b)).first->second;
    };
    auto build = [&](long long n) {
        std::vector<crdump::ZipIn> files;
        for (auto& f : head) { crdump::ZipIn z; z.name = arc(f); z.data = data_of(f); files.push_back(z); }
        for (long long i = 0; i < n && i < (long long)rounds.size(); i++)
            for (auto& f : rounds[i].fs) { crdump::ZipIn z; z.name = cr::u8(cr::base(rounds[i].dir)) + "/" + cr::u8(cr::base(f)); z.data = data_of(f); files.push_back(z); }
        return crdump::zip_build(files, 14);
    };
    long long n = (long long)rounds.size();
    std::string b = build(n);
    if (read_fail) return false;   // Python: the OSError of zf.write
    while (b.size() > max_bytes && n > 0) {   // drop the oldest rounds, scaled to the overshoot
        n = (std::min)(n - 1, (long long)(double(n) * double(max_bytes) * 0.9 / double(b.size())));
        b = build((std::max)(n, 0LL));
    }
    if (b.size() > max_bytes) return false;
    blob = b;
    summary = cr::fmt("%u campaign folder(s), %lld of %u rounds (newest first), %u KB", unsigned(folders.size()), n,
                      unsigned(rounds.size()), unsigned(blob.size() / 1024));
    return true;
}

// ---------------------------------------------------------------- verbatim script errors
// Verbatim `Script Error` / `Error while executing` lines from scripting_log (latin-1, output UTF-8, joined by "\n").
// Provincia's script analyser matches on the ENGINE's own wording, anchored at the start of the line, so these pass
// through untouched. false = no file, unreadable, or no such line.
static bool extract_script_errors(const std::wstring& scripting_log, std::string& out, size_t max_lines = 4000) {
    out.clear();
    if (!cr::exists(scripting_log)) return false;
    HANDLE f = cr::open_read(scripting_log);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::vector<std::string> keep;
    auto ws = [](unsigned char c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F) || c == 0x85 || c == 0xA0; };
    auto line = [&](const char* p, size_t n) {   // one line, terminator removed
        std::string s(p, n);
        if (s.find("Error") == std::string::npos) return;   // cheap reject; >99.9% of lines
        size_t a = 0;
        while (a < s.size() && ws((unsigned char)s[a])) a++;
        if (s.compare(a, 15, "Script Error in") == 0 || s.compare(a, 21, "Error while executing") == 0)
            keep.push_back(cr::latin1_to_utf8(s));
    };
    std::string carry, buf(1 << 22, '\0');
    bool skip_lf = false, err = false;
    for (;;) {
        if (keep.size() >= max_lines) break;
        DWORD n = 0;
        if (!ReadFile(f, &buf[0], DWORD(buf.size()), &n, nullptr)) { err = true; break; }
        if (!n) break;
        size_t a = 0;
        for (size_t i = 0; i < n && keep.size() < max_lines; i++) {   // universal newlines: \r\n, \r, \n
            char c = buf[i];
            if (skip_lf) { skip_lf = false; if (c == '\n') { a = i + 1; continue; } }
            if (c == '\n' || c == '\r') {
                if (carry.empty()) line(&buf[a], i - a);
                else { carry.append(&buf[a], i - a); line(carry.data(), carry.size()); carry.clear(); }
                if (c == '\r') skip_lf = true;
                a = i + 1;
            }
        }
        if (keep.size() >= max_lines) break;
        carry.append(&buf[a], n - a);
    }
    CloseHandle(f);
    if (err) return false;
    if (!carry.empty() && keep.size() < max_lines) line(carry.data(), carry.size());
    if (keep.empty()) return false;
    out = cr::join(keep, "\n");
    return true;
}

}  // namespace crvp

#endif  // CR_VP_INC
