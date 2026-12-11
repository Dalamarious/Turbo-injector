// The native crash reporter, part 2: the verdict, the report and the watch loop (RRTurbo.exe --crash-report).
// Ported from the RIS Crash Reporter (crash_reporter.py v0.1.75 main() and the helpers
// after it); the names follow Python so the two read side by side. cr_core.inc has the matchers and LogTail,
// cr_net.inc the Discord upload, cr_env.inc the machine/mod facts, cr_vp.inc the virtual-player battle uploads,
// cr_ailog.inc the AI log extract, cr_dump.inc dumps and zips. Every text below is UTF-8.
// Dropped from the standalone reporter: the self-updater, its installer, starting the game, the console name
// prompt and the console window itself (stdout goes to crash_reporter_session.log, which RR Turbo's window reads).

namespace crr {
using namespace cr;

static const char* const APP_NAME = "RIS Crash Reporter";
static const char* const APP_VERSION = "0.2.0";
static const char* const LOG_FILENAME = "crash_reporter.log";
static const char* const CONFIG_FILENAME = "crash_reporter.ini";
static const int POLL_INTERVAL_MS = 2000;
static const double STALE_LOG_MIN_MINUTES = 3.0;
static const double STALE_LOG_SECONDS = 120.0;
static const double LONG_SESSION_MIN = 180.0;
static const long long UNSTABLE_ASSERT_STORM = 1000;
static const char* const RETIRED_WEBHOOK_IDS[] = {"1509586141605531688"};
static const char* const WEBHOOK_DISABLED_VALUES[] = {"none", "off", "no", "disabled", "false"};
static const char* const DEFAULT_RTW_PROCESS_NAMES[] = {"total war rome remastered.exe", "rometw.exe", "rometw_bi.exe",
                                                        "rometw_alx.exe", "total war rome remastered"};
static std::wstring g_dir;          // the Turbo folder (RRTurbo.exe's folder)
static std::wstring g_logfile;      // <Turbo>\crash_reporter.log
static std::string g_turbo_version; // RR Turbo's version, for the report header

// ---------------------------------------------------------------- output
// banner() = Python's banner/print: one line to stdout (the session log RR Turbo reads) and the log file.
static void log_line(const std::string& line) {
    if (g_logfile.empty()) return;
    std::string out, t = now_str("%Y-%m-%d %H:%M:%S");   // Python: "<time>  <line>" for each line of the text
    std::vector<std::string> ls = splitlines(line);
    if (ls.empty()) ls.push_back("");
    for (auto& l : ls) out += t + "  " + l + "\n";
    append_file(g_logfile, out);
}
static void banner(const std::string& line = "") {
    std::string s = line + "\n";
    DWORD w = 0;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, s.data(), DWORD(s.size()), &w, nullptr);
    log_line(line);
}

static std::string long_session_note(double duration_min) {
    return duration_min >= LONG_SESSION_MIN ? std::string(crt::LONG_SESSION_NOTE) : std::string();
}

static std::string webhook_id(const std::string& url) {
    size_t p = url.find("/webhooks/");
    if (p == std::string::npos) return "";
    p += 10;
    size_t e = p;
    while (e < url.size() && url[e] >= '0' && url[e] <= '9') e++;
    return url.substr(p, e - p);
}
static bool is_retired_webhook(const std::string& url) {
    std::string id = webhook_id(url);
    if (id.empty()) return false;
    for (auto r : RETIRED_WEBHOOK_IDS) if (id == r) return true;
    return false;
}

// ---------------------------------------------------------------- shutdown + verdict
static const char* const QUIT_TEARDOWN_SKIP = "BATTLE_ALLIANCE_STATS::clear";
template <class V> static size_t tail20(const V& lines) { return lines.size() > 20 ? lines.size() - 20 : 0; }
static bool tail_shows_quit(const std::vector<std::string>& lines) {
    for (size_t i = tail20(lines); i < lines.size(); i++) if (has(lines[i], QUIT_MARKER)) return true;
    return false;
}
static bool tail_shows_teardown(const std::vector<std::string>& lines) {
    for (size_t i = tail20(lines); i < lines.size(); i++)
        for (auto m : CLEAN_SHUTDOWN_MARKERS)
            if (strcmp(m, QUIT_TEARDOWN_SKIP) != 0 && has(lines[i], m)) return true;
    return false;
}
static bool is_quit_heap_dump(const std::string& summary, const std::vector<std::string>& tail_lines) {
    return !summary.empty() && starts(summary, "HEAP_CORRUPTION in ntdll.dll") && tail_shows_teardown(tail_lines);
}

struct Shutdown { std::string verdict, signal; };
static Shutdown classify_shutdown(const std::wstring& message_log, double /*duration_min*/) {
    std::vector<std::string> all = last_nonblank_lines(message_log, 120), tail;
    for (auto& l : all) if (!is_known_noise_line(l)) tail.push_back(l);
    if (tail.empty()) return {"clean", ""};
    const std::string& last = tail.back();
    if (tail_shows_quit(tail)) return {"clean", ""};
    if (gameplay_ender(last))
        return {"crash", "message_log ends mid turn-processing with no clean-shutdown markers (silent CTD signature) "
                         "\xE2\x80\x94 last line: " + cut(strip(last), 160)};
    int reps = 0;
    for (size_t i = tail.size(); i-- > 0;) { if (tail[i] == last) reps++; else break; }
    bool marker = false;
    for (auto m : CLEAN_SHUTDOWN_MARKERS) if (has(last, m)) marker = true;
    if (reps >= LOOP_MIN_REPEATS && !marker) {
        size_t start = tail.size() - reps;
        std::string trigger;
        for (size_t i = start; i-- > 0;) {
            std::string st = strip(tail[i]);
            if (!st.empty() && !coord_ender(st)) { trigger = cut(st, 170); break; }
        }
        std::string sig = "ended in a repeated-line loop (hang/stuck) \xE2\x80\x94 \"" + cut(strip(last), 80) +
                          "\" \xC3\x97" + std::to_string(reps) + "+ at the tail";
        if (!trigger.empty()) sig += "; trigger (last real activity before the loop): " + trigger;
        return {"crash", sig};
    }
    if (load_ender(last))
        return {"crash", "message_log ends on an asset-load step with no clean-shutdown markers \xE2\x80\x94 CTD during "
                         "scene/asset load (battle or map load); last line: " + cut(strip(last), 160)};
    if (coord_ender(last)) {
        for (auto& l : tail)
            if (load_ender(l))
                return {"crash", "message_log ends on a coordinate dump amid load markers \xE2\x80\x94 CTD during "
                                 "scene/asset load; last line: " + cut(strip(last), 120)};
    }
    return {"clean", ""};
}

// summarize_battle: settlement / factions / conflict out of the captured battle-setup lines ("" = None)
static size_t word_run(const std::string& s, size_t i) {   // end of a \w+ run starting at i (non-ASCII counts as \w)
    while (i < s.size() && wordc((unsigned char)s[i])) i++;
    return i;
}
static std::string summarize_battle(const std::vector<std::string>& captured) {
    if (captured.empty()) return "";
    std::string text = join(captured, "\n");
    std::vector<std::string> bits;
    // siege by .*? on ([A-Z][\w' .-]+?)\(    (. does not cross a newline)
    {
        bool found = false;
        for (size_t p = text.find("siege by "); p != std::string::npos && !found; p = text.find("siege by ", p + 1)) {
            size_t ls = p + 9, le = text.find('\n', ls);
            if (le == std::string::npos) le = text.size();
            for (size_t q = text.find(" on ", ls); q != std::string::npos && q + 4 <= le && !found; q = text.find(" on ", q + 1)) {
                size_t a = q + 4;
                if (a >= le || !(text[a] >= 'A' && text[a] <= 'Z')) continue;
                size_t i = a + 1;
                // lazy: first '(' reached through [\w' .-] characters (at least one)
                while (i < le) {
                    if (text[i] == '(' && i > a + 1) { bits.push_back("settlement=" + strip(text.substr(a, i - a))); found = true; break; }
                    char c = text[i];
                    if (wordc((unsigned char)c) || c == '\'' || c == ' ' || c == '.' || c == '-') { i++; continue; }
                    break;
                }
            }
        }
    }
    std::vector<std::string> facs;
    static const char* const IA = "Initialising army data for battle: ";
    for (size_t p = text.find(IA); p != std::string::npos; p = text.find(IA, p + 1)) {
        size_t i = p + strlen(IA), e = word_run(text, i);
        if (e == i || text.compare(e, 2, ", ") != 0) continue;
        size_t f = e + 2, fe = word_run(text, f);
        if (fe == f) continue;
        std::string g = text.substr(f, fe - f);
        if (std::find(facs.begin(), facs.end(), g) == facs.end()) facs.push_back(g);
    }
    if (!facs.empty()) bits.push_back("factions=" + join(facs, "/"));
    for (size_t p = text.find("Conflict Type("); p != std::string::npos; p = text.find("Conflict Type(", p + 1)) {
        size_t i = p + 14, e = word_run(text, i);
        if (e > i && e < text.size() && text[e] == ')') { bits.push_back("conflict=" + text.substr(i, e - i)); break; }
    }
    if (bits.empty()) return "last battle line: " + cut(strip(captured.back()), 160);
    return join(bits, ", ");
}

// clean_unstable: -1 = None (use soft_unstable)
static std::string decide_status(bool hard_crash, const std::string& shutdown_verdict, bool soft_unstable,
                                 bool log_stale, bool save_incompat, int clean_unstable) {
    if (save_incompat) return "savemap";
    if (hard_crash) return "crash";
    if (log_stale) return "nolog";
    if (shutdown_verdict == "crash") return "crash";
    return (clean_unstable < 0 ? soft_unstable : clean_unstable != 0) ? "unstable" : "clean";
}

static std::string short_crash_why(const std::string& signal) {
    std::string last;
    size_t p = signal.find("last line: ");
    if (p != std::string::npos) last = cut(strip(signal.substr(p + 11)), 110);   // (.*)$ : signals hold no newline
    if (has(signal, "repeated-line loop")) {
        std::string g;
        bool ok = false;
        size_t q = signal.find('"');
        while (q != std::string::npos) {   // "(.*?)" ×  - first quote whose lazy close is followed by ' ×'
            size_t r = signal.find("\" \xC3\x97", q + 1);
            if (r != std::string::npos) { g = signal.substr(q + 1, r - q - 1); ok = g.find('\n') == std::string::npos; }
            break;
        }
        return "hung in a repeated-line loop on: " + cut(ok ? g : last, 90);
    }
    if (has(signal, "turn-processing")) return "the log ended mid turn-processing on: " + last;
    if (has(signal, "load")) return "the log ended during a battle/map load on: " + last;
    return cut(signal, 140);
}

static std::string session_status_label(const std::string& report_status, std::string why = "") {
    if (report_status == "crash") {
        why = cut(strip(replace_all(why, "\n", " ")), 160);
        return why.empty() ? "**CRASH**" : "**CRASH** (" + why + ")";
    }
    std::string detail;
    if (report_status == "unstable") detail = "; asserts or errors fired during play - bugs to fix, the game did not crash";
    else if (report_status == "nolog")
        detail = "; message_log stopped updating mid-session, so its tail could not be read - game logging appears off. "
                 "Tester: check that message_log.txt grows while playing and re-enable RTW-R logging if not, updates "
                 "and reinstalls can reset it";
    else if (report_status == "savemap")
        detail = "; the engine refused to load a save made on a different version of the campaign map - tester-side: "
                 "start a new campaign or load a current-version save";
    return "clean exit (**NO CRASH**" + detail + ")";
}

// ---------------------------------------------------------------- asserts
static bool is_4tpy_season_assert(const std::string& e) { return has(e, "SE_SUMMER") && has(e, "date.season"); }
static int assert_risk(const std::string& e, std::string* note = nullptr) {
    for (auto& r : crt::ASSERT_RISK)
        if (has(e, r.needle)) { if (note) *note = r.note; return r.score; }
    if (note) note->clear();
    return 0;
}
static bool unstable_after_clean_exit(const Counter& asserts, long long error_total, long long asset_fail_total) {
    if (error_total >= 5 || asset_fail_total > 0) return true;
    long long plain = 0;
    for (auto& k : asserts.order) {
        int s = assert_risk(k);
        if (s > 0) return true;
        if (s == 0 && !is_4tpy_season_assert(k)) plain += asserts.get(k);
    }
    return plain >= UNSTABLE_ASSERT_STORM;
}
static std::vector<std::string> rank_asserts(const Counter& c, size_t limit = 5) {
    struct S { int score; long long n; std::string e, note; };
    std::vector<S> v;
    for (auto& k : c.order) { S s; s.score = assert_risk(k, &s.note); s.n = c.get(k); s.e = k; v.push_back(s); }
    std::stable_sort(v.begin(), v.end(), [](const S& a, const S& b) {
        return a.score != b.score ? a.score > b.score : a.n > b.n;
    });
    std::vector<std::string> out;
    for (size_t i = 0; i < v.size() && i < limit; i++) {
        std::string tag;
        if (v[i].score > 0) tag = " [HIGH-RISK: " + v[i].note + "]";
        else if (v[i].score < 0) tag = " [" + v[i].note + "]";
        out.push_back(v[i].e + " x" + std::to_string(v[i].n) + tag);
    }
    return out;
}

// ---------------------------------------------------------------- known fault signatures (crt::SIGS)
struct FaultSig { bool ok = false; std::string scope, action, label, detail; };
static bool hexc(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static bool hexU(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); }
static bool signature_matches(const crt::Sig& sig, const std::string& s) {
    if (sig.kind == 0 || sig.kind == 1) {   // literal (kind 1: REMASTERED.exe+0x807A3A) not followed by a hex digit
        const char* lit = sig.kind == 1 ? "REMASTERED.exe+0x807A3A" : sig.match;
        size_t L = strlen(lit);
        for (size_t p = s.find(lit); p != std::string::npos; p = s.find(lit, p + 1))
            if (p + L >= s.size() || !hexc(s[p + L])) return true;
        return false;
    }
    // kind 2: \+0x1910[34][0-9A-F]{2}(?![0-9A-F])
    for (size_t p = s.find("+0x1910"); p != std::string::npos; p = s.find("+0x1910", p + 1)) {
        size_t i = p + 7;
        if (i + 3 > s.size() || (s[i] != '3' && s[i] != '4') || !hexU(s[i + 1]) || !hexU(s[i + 2])) continue;
        if (i + 3 < s.size() && hexU(s[i + 3])) continue;
        return true;
    }
    return false;
}
static FaultSig known_fault_signature(const std::string& summary, const std::set<std::string>& evidence) {
    FaultSig r;
    if (summary.empty()) return r;
    for (int i = 0; i < crt::NSIGS; i++) {
        const crt::Sig& g = crt::SIGS[i];
        if (!signature_matches(g, summary)) continue;
        r.ok = true;
        r.scope = g.scope ? g.scope : "";
        r.action = g.action ? g.action : "";
        r.label = g.label ? g.label : "";
        r.detail = g.detail ? g.detail : "";
        for (int k = 0; k < g.nvar; k++) {
            const crt::Variant& v = g.var[k];
            if (!evidence.count(v.when)) continue;
            if (v.scope) r.scope = v.scope;
            if (v.action) r.action = v.action;
            if (v.label) r.label = v.label;
            if (v.detail) r.detail = v.detail;
            break;
        }
        return r;
    }
    return r;
}
static std::string known_fault_note(const std::string& summary, const std::set<std::string>& evidence) {
    FaultSig g = known_fault_signature(summary, evidence);
    return g.ok ? "\xE2\x9A\xA0 " + g.label + " \xE2\x80\x94 " + g.detail : std::string();
}

// ---------------------------------------------------------------- script locations
// SCRIPT_LOC_RE: Script Error in (\S.*?), at line (\d+), column (\d+)   (re.I)
static bool script_loc(const std::string& ln, std::string& path, long long& line_no) {
    for (size_t p = ifind(ln, "script error in ", 0); p != std::string::npos; p = ifind(ln, "script error in ", p + 1)) {
        size_t a = p + 16;
        if (a >= ln.size() || space_at(ln, a) || ln[a] == '\n' || ln[a] == '\r') continue;
        for (size_t q = ifind(ln, ", at line ", a + 1); q != std::string::npos; q = ifind(ln, ", at line ", q + 1)) {
            size_t d = q + 10, e = d;
            while (e < ln.size() && ln[e] >= '0' && ln[e] <= '9') e++;
            if (e == d) continue;
            if (ln.size() - e < 9 || _strnicmp(ln.c_str() + e, ", column ", 9) != 0) continue;
            size_t c = e + 9;
            if (c >= ln.size() || !(ln[c] >= '0' && ln[c] <= '9')) continue;
            path = strip(ln.substr(a, q - a));
            line_no = _atoi64(ln.substr(d, std::min<size_t>(e - d, 18)).c_str());
            return true;
        }
    }
    return false;
}
static std::vector<std::string> read_mod_text_lines(const std::wstring& path, bool& ok) {
    std::string raw;
    ok = read_all(path, raw);
    if (!ok) return {};
    if (raw.size() >= 2 && ((unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE)) {
        std::wstring w((raw.size() - 2) / 2, L'\0');
        if (!w.empty()) memcpy(&w[0], raw.data() + 2, w.size() * 2);
        return splitlines(u8(w));
    }
    if (raw.size() >= 2 && ((unsigned char)raw[0] == 0xFE && (unsigned char)raw[1] == 0xFF)) {
        std::wstring w((raw.size() - 2) / 2, L'\0');
        for (size_t i = 0; i < w.size(); i++) w[i] = wchar_t(((unsigned char)raw[2 + 2 * i] << 8) | (unsigned char)raw[3 + 2 * i]);
        return splitlines(u8(w));
    }
    return splitlines(fix_utf8(raw));
}
struct ScriptLoc { std::string engine_path; long long line_no; bool has_text; std::string text; };
static std::vector<ScriptLoc> resolve_script_locations(const std::vector<std::string>& captured, size_t limit = 3) {
    std::vector<ScriptLoc> out;
    std::set<std::pair<std::string, long long>> seen;
    for (auto& ln : captured) {
        std::string ep;
        long long no = 0;
        if (!script_loc(ln, ep, no)) continue;
        auto key = std::make_pair(lower(ep), no);
        if (seen.count(key)) continue;
        seen.insert(key);
        ScriptLoc s{ep, no, false, ""};
        std::wstring real;
        if (crenv::map_engine_path(ep, real)) {
            bool ok = false;
            std::vector<std::string> lines = read_mod_text_lines(real, ok);
            if (ok && no >= 1 && no <= (long long)lines.size()) { s.has_text = true; s.text = cut(strip(lines[size_t(no - 1)]), 120); }
        }
        out.push_back(s);
        if (out.size() >= limit) break;
    }
    return out;
}

// ---------------------------------------------------------------- triage
struct SetupIssue { bool on = false; std::string headline, action; };
// init_failed: -1 = None
static std::vector<std::string> triage_block(const std::string& report_status, const std::vector<std::string>& md_summaries,
                                             const std::vector<std::string>& high_risk_asserts, bool refcount_limit,
                                             const std::vector<ScriptLoc>& script_locations,
                                             const std::vector<std::string>& unapproved_mods, bool has_dump,
                                             const SetupIssue& setup_issue, const std::set<std::string>& evidence,
                                             int init_failed) {
    if (report_status == "clean") return {};
    std::string verdict, headline;
    std::vector<std::string> actions;
    if (report_status == "savemap") {
        verdict = "LOCAL";
        headline = "tester-side save/map mismatch, not a mod crash";
        actions.push_back("start a new campaign, or load a save made on the current map version");
    } else if (report_status == "nolog") {
        verdict = "CANNOT PIN DOWN";
        headline = "session could not be assessed - game logging was not updating";
        actions.push_back("tester: confirm message_log.txt grows while playing, then re-run");
    } else if (setup_issue.on) {
        verdict = "LOCAL";
        headline = setup_issue.headline;
        actions.push_back(setup_issue.action);
    }
    if (verdict.empty()) {
        std::vector<FaultSig> matched;
        for (auto& x : md_summaries) { FaultSig g = known_fault_signature(x, evidence); if (g.ok) matched.push_back(g); }
        const FaultSig* pick = nullptr;
        for (auto& g : matched) if ((g.scope.empty() ? "unknown" : g.scope) != std::string("unknown")) { pick = &g; break; }
        if (!pick && !matched.empty()) pick = &matched[0];
        if (pick) {
            std::string scope = pick->scope.empty() ? "unknown" : pick->scope;
            verdict = scope == "mod" ? "MOD-SIDE" : scope == "engine" ? "ENGINE" : scope == "local" ? "LOCAL" : "CANNOT PIN DOWN";
            headline = pick->label;
            if (!pick->action.empty()) actions.push_back(pick->action);
        }
    }
    if (verdict.empty() && refcount_limit && !(report_status == "crash" && !high_risk_asserts.empty())) {
        verdict = "ENGINE";
        headline = "known 16-bit string-refcount overflow - an engine limit, not a defect";
        actions.push_back("mitigation only: save and restart every ~2 h. Nothing to fix mod-side");
    }
    if (verdict.empty() && !script_locations.empty() && (report_status != "crash" || init_failed != 0)) {
        verdict = "MOD-SIDE";
        headline = "the engine named a file and line in the mod it loaded";
        for (auto& s : script_locations) {
            std::string name = replace_all(s.engine_path, "\\", "/");
            size_t sl = name.rfind('/');
            if (sl != std::string::npos) name = name.substr(sl + 1);
            actions.push_back(name + ":" + std::to_string(s.line_no) +
                              (s.has_text && !s.text.empty() ? " reads: " + s.text : std::string(" (file not readable on this machine)")));
        }
    }
    if (verdict.empty() && !high_risk_asserts.empty()) {
        verdict = "CANNOT PIN DOWN";
        headline = "a crash-associated assert fired, but no known crash signature";
        std::vector<std::string> h = high_risk_asserts;
        std::sort(h.begin(), h.end());
        if (h.size() > 3) h.resize(3);
        actions.push_back("needed: the save from just before the crash. Assert(s): " + join(h, ", "));
    }
    if (verdict.empty()) {
        verdict = "CANNOT PIN DOWN";
        headline = "no known signature in this session";
        actions.push_back(!has_dump ? "needed: a crash dump for this session"
                                    : "the dump address is not in this build's table - a NEW signature, worth recording centrally");
    }
    if (verdict == "CANNOT PIN DOWN" && report_status != "crash") return {};
    std::vector<std::string> lines{"Triage: **" + verdict + "** - " + headline};
    for (size_t i = 0; i < actions.size() && i < 3; i++) lines.push_back("  \xE2\x86\x92 " + actions[i]);
    if (refcount_limit && verdict != "ENGINE")
        lines.push_back("  \xE2\x9A\xA0 the 3h+ string-refcount limit also matched here - it explains the assert volume, "
                        "not necessarily this crash");
    if (!unapproved_mods.empty())
        lines.push_back("  \xE2\x9A\xA0 a non-RIS mod was loaded (" + join(unapproved_mods, ", ") +
                        ") - this verdict may not describe the beta as shipped");
    return lines;
}

// ---------------------------------------------------------------- config: <Turbo>\crash_reporter.ini [reporter]
// The standalone reporter's keys, in RR Turbo's folder (auto_update and launch_game are gone with the updater and the
// game start). Missing keys take Python load_config's defaults.
static std::wstring cfg_path() { return g_dir + L"\\" + wd(CONFIG_FILENAME); }
static std::string cfg(const char* key, const char* def) {
    ui::IniText f;
    std::wstring v;
    if (f.load(cfg_path()) && f.get(L"reporter", wd(key), v)) return u8(v);
    return def;
}
static bool truthy(const std::string& v) {
    std::string s = lower(strip(v));
    return s == "1" || s == "true" || s == "yes" || s == "on";
}
static bool save_config_values(const std::vector<std::pair<std::string, std::string>>& values) {
    ui::IniText f;
    f.load(cfg_path());
    if (!f.found) f.lines = {"[reporter]"};
    for (auto& kv : values) f.set(L"reporter", wd(kv.first), wd(kv.second));
    DWORD e;
    return f.save(&e);
}
// The built-in upload channel (Dec 2026, source-available launcher): not in this exe. crchannel.dll, packed and sealed
// with the package (closed, like rtwturbo.dll), hands it out, and only to the official launcher (it checks this exe's
// launcher stub against the one it was built for). No crchannel.dll, or a launcher built from changed source = no
// built-in channel: uploads then go only to a webhook_url set in crash_reporter.ini.
static std::string default_webhook(const std::wstring& dir = std::wstring()) {
    std::wstring d = dir.empty() ? g_dir : dir;
    if (d.empty()) {   // no Turbo folder given (the selftest): this exe's own folder
        wchar_t me[2 * MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, me, DWORD(sizeof me / sizeof *me));
        if (!n || n >= sizeof me / sizeof *me) return "";
        d.assign(me, n);
        d.resize(d.find_last_of(L"\\/") == std::wstring::npos ? 0 : d.find_last_of(L"\\/"));
        if (d.empty()) return "";
    }
    HMODULE m = LoadLibraryExW((d + L"\\crchannel.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) return "";
    std::string s;
    typedef int(__cdecl * ChannelFn)(char*, int);
    if (auto fn = reinterpret_cast<ChannelFn>(GetProcAddress(m, "turbo_report_channel"))) {
        char buf[512] = {};
        const int n = fn(buf, int(sizeof buf));
        if (n > 0 && n < int(sizeof buf)) s.assign(buf, size_t(n));
        SecureZeroMemory(buf, sizeof buf);
    }
    FreeLibrary(m);
    return s;
}
// resolve_webhook: (url, reason) - reason default / disabled / healed / config
static std::string resolve_webhook(std::string& reason) {
    std::string raw = strip(cfg("webhook_url", ""));
    std::string l = lower(raw);
    for (auto d : WEBHOOK_DISABLED_VALUES) if (l == d) { reason = "disabled"; return ""; }
    if (raw.empty()) { reason = "default"; return default_webhook(); }
    if (is_retired_webhook(raw)) {
        save_config_values({{"webhook_url", ""}});   // blank = the built-in default (never the URL in plain text)
        reason = "healed";
        return default_webhook();
    }
    reason = "config";
    return raw;
}
static std::string heal_dead_webhook(const std::string& used) {
    std::string def = default_webhook();
    if (used.empty() || used == def) return "";
    save_config_values({{"webhook_url", ""}});
    return def;
}
static bool looks_autofilled(const std::string& name) {
    std::string n = lower(strip(name));
    if (n.empty() || n == "anonymous") return true;
    std::string pc = lower(strip(u8(env(L"USERNAME"))));
    return !pc.empty() && n == pc;
}
// resolve_tester_name, non-interactive (the name is typed in RR Turbo's window)
static std::string resolve_tester_name() {
    std::string name = strip(cfg("tester_name", ""));
    if (truthy(cfg("name_confirmed", "false")) && !name.empty()) return name;
    if (!name.empty() && !looks_autofilled(name)) return name;
    banner("  [non-interactive] no confirmed tester name in the config - reports will be tagged 'unnamed (set it in RR Turbo)'");
    return "unnamed (set it in RR Turbo)";
}

static std::string ts_fmt(double ts, const char* f) { return now_str(f, time_t(ts)); }
static std::string gb2(unsigned long long b) { return fmt("%.2f GB", double(b) / 1073741824.0); }
static std::string name_of(const std::wstring& p) { return u8(p.substr(p.find_last_of(L"\\/") + 1)); }
static std::string stem_of(const std::wstring& p) {
    std::string n = name_of(p);
    size_t d = n.rfind('.');
    return d == std::string::npos || d == 0 ? n : n.substr(0, d);
}
static std::wstring error_log_in(const std::wstring& d) {
    std::wstring e = d + L"\\error_log.txt";
    if (!cr::exists(e))
        for (const wchar_t* alt : {L"\\system.log.txt", L"\\system.log"})
            if (cr::exists(d + alt)) return d + alt;
    return e;
}
// re.sub(r";\s*overlays injected:.*$", "", s)
static std::string drop_overlays(const std::string& s) {
    for (size_t p = s.find(';'); p != std::string::npos; p = s.find(';', p + 1)) {
        size_t q = p + 1, n;
        while (q < s.size() && (n = space_at(s, q)) > 0) q += n;
        if (s.compare(q, 18, "overlays injected:") == 0 && s.find('\n', q) == std::string::npos) return s.substr(0, p);
    }
    return s;
}

// VANILLA_FALLBACK_RE / SUBMOD_PARENT_RE (short lines, substring-guarded)
static bool vanilla_fallback(const std::string& l, std::string& file) {
    if (!has(l, "Error in descr file ./data/")) return false;
    static const std::regex rx("Error in descr file \\./data/([^,]+), line \\d+::\\d+: \"");
    std::smatch m;
    if (!std::regex_search(l, m, rx)) return false;
    file = m[1].str();
    return true;
}
static bool submod_parent(const std::string& l, std::string& id, std::string& file) {
    if (!has(l, "Error in descr file ")) return false;
    static const std::regex rx("Error in descr file \\S*?[\\\\/](3842546910|3842535937)[\\\\/]data[\\\\/]([^,]+), line \\d+::\\d+");
    std::smatch m;
    if (!std::regex_search(l, m, rx)) return false;
    id = m[1].str();
    file = m[2].str();
    return true;
}
static const char* submod_parent_name(const std::string& id) { return id == "3842546910" ? "RIS Light" : "RIS Classic"; }
static bool init_fail(const std::string& l) {
    return ihas(l, "Failed to initialise game due to error in data file") || ihas(l, "DB failed to initialise");
}

static std::string build_embed(const std::string& header, const std::string& session, const std::string& status,
                               const std::vector<std::string>& triage, const std::vector<std::string>& crashes,
                               const std::string& ended_on, const std::string& battle, const std::vector<std::string>& setup,
                               const std::vector<crenv::DataErr>& data_errors, size_t data_errors_total,
                               const std::vector<std::string>& high_asserts, const std::string& mods,
                               const std::string& turbo, const std::string& machine, const std::string& files_note) {
    std::vector<std::string> out{header, session, status};
    out.insert(out.end(), triage.begin(), triage.end());
    for (size_t i = 0; i < crashes.size() && i < 3; i++) out.push_back("Crash: " + crashes[i]);
    if (!ended_on.empty()) out.push_back("Ended on: " + ended_on);
    if (!battle.empty()) out.push_back("last battle before exit: " + battle);
    for (auto& s : setup) out.push_back("\xE2\x9A\xA0 " + s);
    if (!data_errors.empty()) {
        std::string more = data_errors_total > data_errors.size() ? fmt(", top %u", unsigned(data_errors.size())) : std::string();
        out.push_back(fmt("Data errors (%u file:line", unsigned(data_errors_total)) + more + "):");
        for (auto& d : data_errors)
            out.push_back("  \xE2\x80\xA2 " + d.where + " - " + d.msg + (d.count > 1 ? " \xC3\x97" + std::to_string(d.count) : std::string()));
    }
    if (!high_asserts.empty()) {
        std::vector<std::string> h(high_asserts.begin(), high_asserts.begin() + std::min<size_t>(3, high_asserts.size()));
        out.push_back("Crash-linked asserts: " + join(h, ", "));
    }
    if (!mods.empty()) out.push_back(mods);
    std::vector<std::string> t;
    if (!turbo.empty()) t.push_back(turbo);
    if (!machine.empty()) t.push_back(machine);
    if (!t.empty()) out.push_back(join(t, " \xC2\xB7 "));
    if (!files_note.empty()) out.push_back(files_note);
    return join(out, "\n");
}

// ---------------------------------------------------------------- main
// Replay (offline parity tests, never uploads): the session's timestamps and log folder are given, the logs are read
// once instead of watched, and everything that would be posted is written to out_dir.
// --post-to http://127.0.0.1:PORT/... sends the posts there instead (a local capture server; loopback only).
struct Replay { bool on = false; std::wstring log_dir, out_dir; double start = 0, end = 0; std::string post_to; };
static Replay g_replay;
static void (*g_switches)() = nullptr;   // RR Turbo's ensure_switches with its ini values (game_logging respected)

static bool upload(const std::string& url, const std::string& message, const Files& files, const std::string& status,
                   int& http_status, PostError& err) {
    if (g_replay.on && !g_replay.post_to.empty())
        return post_to_discord(g_replay.post_to, message, files, status, http_status, err);
    if (g_replay.on) {
        static int n = 0;
        n++;
        std::wstring d = g_replay.out_dir + L"\\" + wd(fmt("post%d_%s", n, status.c_str()));
        CreateDirectoryW(d.c_str(), nullptr);
        write_file(d + L"\\_message.txt", message);
        std::string names;
        for (auto& f : files) { write_file(d + L"\\" + wd(f.first), f.second); names += f.first + "\n"; }
        write_file(d + L"\\_files.txt", names);
        http_status = 200;
        return true;
    }
    return post_to_discord(url, message, files, status, http_status, err);
}
static std::string times(long long n) { return " \xC3\x97" + std::to_string(n); }

static int crash_report_main() {
    banner(fmt("=== %s v%s (RR Turbo) ===", APP_NAME, APP_VERSION));
    banner("RR Turbo watches the game and sends a report after it exits.");
    banner("(If this ever stops unexpectedly, send this file: " + u8(g_logfile) + ")");
    banner("");

    std::string webhook_reason;
    std::string webhook = resolve_webhook(webhook_reason);
    if (webhook_reason == "healed") {
        banner("[info] Your saved webhook was retired \xE2\x80\x94 switched to the current one and updated");
        banner(fmt("       %s. Nothing for you to do; reports upload normally again.", CONFIG_FILENAME));
        banner("");
    } else if (webhook_reason == "disabled") {
        banner("[warn] webhook_url is set to 'none' in config \xE2\x80\x94 reports won't upload.");
        banner(fmt("       Blank the line in %s to go back to the built-in default.", CONFIG_FILENAME));
        banner("");
    }
    std::wstring log_dir;
    if (g_replay.on) log_dir = g_replay.log_dir;
    else if (!crenv::resolve_log_dir(cfg("log_dir", ""), log_dir)) log_dir.clear();
    if (log_dir.empty()) {
        banner("[error] Could not auto-detect RTW Remastered log folder.");
        banner(fmt("        Set log_dir = ... in %s (RR Turbo's folder)", CONFIG_FILENAME));
        return 1;
    }
    banner("Watching logs in: " + u8(log_dir));
    std::wstring error_log = error_log_in(log_dir), message_log = log_dir + L"\\message_log.txt",
                 scripting_log = log_dir + L"\\scripting_log.txt";

    std::set<std::string> allowed_proc_names(std::begin(DEFAULT_RTW_PROCESS_NAMES), std::end(DEFAULT_RTW_PROCESS_NAMES));
    for (auto& n : split(cfg("rtw_process_names", ""), ',')) {
        std::string t = lower(strip(n));
        if (!t.empty()) allowed_proc_names.insert(t);
    }
    bool game_up = !g_replay.on && crenv::find_rtw_process(allowed_proc_names).found;
    bool prev_logs = !g_replay.on && !game_up;
    LogTail sys_tail(error_log, prev_logs), msg_tail(message_log, prev_logs), script_tail(scripting_log, prev_logs);
    msg_tail.capture = 1;
    script_tail.capture = 2;

    std::string tester = resolve_tester_name();
    std::string mod_name_cfg = strip(cfg("mod_name", ""));
    bool always_report = truthy(cfg("always_report", "true"));

    if (!g_replay.on) {
        if (game_up) banner("Game already running - its full logging will be switched on after it closes.");
        else if (g_switches) { g_switches(); log_line("[switches] set before the game"); }
    }

    banner("Waiting for RTW Remastered to start...");
    std::string proc_name = g_replay.on ? "replay" : "";
    for (int waited = 0; proc_name.empty() && waited < 600000; waited += POLL_INTERVAL_MS) {
        crenv::RtwProc rp = crenv::find_rtw_process(allowed_proc_names);
        if (rp.found) { proc_name = rp.name; break; }
        sys_tail.poll(); msg_tail.poll(); script_tail.poll();
        Sleep(POLL_INTERVAL_MS);
    }
    if (proc_name.empty()) {
        banner("[info] No RTW process seen in 10 minutes. Exiting.");
        return 0;
    }
    double started_at = g_replay.on ? g_replay.start : now_ts();
    banner("Detected RTW process: " + proc_name);
    banner("Session start: " + ts_fmt(started_at, "%Y-%m-%dT%H:%M:%S"));
    banner("Monitoring... (close the game normally \xE2\x80\x94 report is sent on exit)");
    banner("");

    // never deleted: its destructor waits for the thread without a limit; finish() (180 s at most) ends it
    crvp::VpBattleWatcher* vp_watch = nullptr;
    if (!g_replay.on && !webhook.empty() && truthy(cfg("upload_battle_logs", "true")))
        vp_watch = new crvp::VpBattleWatcher(webhook, tester, started_at, g_dir, APP_VERSION);

    double last_status_print = 0;
    const int EXIT_CONFIRMATIONS = 3;
    int absent_streak = 0;
    std::string smv = lower(strip(cfg("sample_memory", "true")));
    bool sample_mem = !(smv == "false" || smv == "0" || smv == "no" || smv == "off");
    unsigned long long mem_peak_ws = 0, mem_peak_priv = 0, mem_first_ws = 0;
    int mem_samples = 0;
    double last_mem_sample = 0;
    std::vector<std::string> game_modules;
    bool log_dir_pinned = !strip(cfg("log_dir", "")).empty() || g_replay.on;
    bool msg_flowing = false, stale_warned = false;
    double last_dir_check = now_ts(), last_msg_growth = now_ts();
    while (true) {
        std::vector<std::string> new_sys = sys_tail.poll(), new_msg = msg_tail.poll();
        script_tail.poll();
        if (g_replay.on) {   // the whole log, POLL_MAX_BYTES at a time
            while (!sys_tail.poll().empty()) {}
            while (!msg_tail.poll().empty()) {}
            while (!script_tail.poll().empty()) {}
            break;
        }
        double now = now_ts();
        if (!new_msg.empty()) { msg_flowing = true; last_msg_growth = now; }
        for (auto& ln : new_sys) {
            if (is_fatal_line(ln)) banner("[FATAL] " + cut(strip(ln), 200));
            else if (is_error_line(ln)) banner("[err]   " + cut(strip(ln), 200));
        }
        for (auto& ln : new_msg)
            if (is_fatal_line(ln)) banner("[FATAL/msg] " + cut(strip(ln), 200));
        if (!msg_flowing && !log_dir_pinned && now - last_dir_check > 30) {
            last_dir_check = now;
            for (auto& cand : crenv::auto_detect_log_dirs()) {
                double mt = 0;
                bool fresh = fstat(cand + L"\\message_log.txt", nullptr, &mt) && mt >= started_at;
                if (!fresh) continue;
                if (_wcsicmp(cand.c_str(), log_dir.c_str()) != 0) {
                    banner("[watch] " + u8(message_log) + " is silent but " + u8(cand) +
                           " is being written \xE2\x80\x94 switching to it (game is logging to a different campaign dir).");
                    log_dir = cand;
                    message_log = cand + L"\\message_log.txt";
                    scripting_log = cand + L"\\scripting_log.txt";
                    error_log = error_log_in(cand);
                    sys_tail = LogTail(error_log);
                    msg_tail = LogTail(message_log);
                    msg_tail.capture = 1;
                    script_tail = LogTail(scripting_log);
                    script_tail.capture = 2;
                    msg_flowing = true;
                    last_msg_growth = now;
                }
                break;
            }
        }
        if (!stale_warned && now - last_msg_growth > 180 && now - started_at > 300) {
            stale_warned = true;
            banner("[warn] message_log.txt has not been written for 3+ minutes.");
            banner("       If the game is running normally, RTW-R logging is probably OFF");
            banner("       (an update/reinstall can reset it) \xE2\x80\x94 this session can't be");
            banner("       assessed for crashes until logging is back on.");
        }
        if (sample_mem && now - last_mem_sample > 60) {
            last_mem_sample = now;
            crenv::GameMem gm;
            if (crenv::sample_game_memory(allowed_proc_names, gm)) {
                unsigned long long ws = gm.working_set, peak = gm.peak_working_set, priv = gm.priv;
                if (!mem_first_ws) mem_first_ws = ws;
                mem_peak_ws = (std::max)(mem_peak_ws, peak ? peak : ws);
                mem_peak_priv = (std::max)(mem_peak_priv, priv);
                mem_samples++;
            }
            std::vector<std::string> mods;
            if (crenv::sample_game_modules(allowed_proc_names, mods) && !mods.empty()) {
                for (auto& p : mods) if (std::find(game_modules.begin(), game_modules.end(), p) == game_modules.end()) game_modules.push_back(p);
                if (vp_watch) { std::vector<std::wstring> wm; for (auto& m : mods) wm.push_back(wd(m)); vp_watch->add_modules(wm); }
            }
        }
        if (now - last_status_print > 60) {
            banner(fmt("  ... still running. errors so far: system=%lld (fatal %lld), message=%lld (fatal %lld)",
                       sys_tail.error_count, sys_tail.fatal_count, msg_tail.error_count, msg_tail.fatal_count));
            last_status_print = now;
        }
        crenv::RtwProc rp = crenv::find_rtw_process(allowed_proc_names);
        if (rp.found) absent_streak = 0;
        else if (!rp.check_ok) log_line("[watch] process check failed (transient) \xE2\x80\x94 not treating as game exit");
        else {
            absent_streak++;
            if (absent_streak == 1) banner("Game closed \xE2\x80\x94 making sure it is gone...");
            if (absent_streak >= EXIT_CONFIRMATIONS) {
                log_line(fmt("[watch] RTW absent for %d consecutive checks \xE2\x80\x94 game exited", absent_streak));
                Sleep(POLL_INTERVAL_MS);
                banner("Game closed \xE2\x80\x94 reading the last of the logs...");
                sys_tail.drain(); msg_tail.drain(); script_tail.drain();
                break;
            }
        }
        Sleep(POLL_INTERVAL_MS);
    }
    if (!g_replay.on && g_switches) { g_switches(); log_line("[switches] after the game: set"); }

    double ended_at = g_replay.on ? g_replay.end : now_ts();
    double duration_min = (ended_at - started_at) / 60.0;
    std::vector<std::string> crash_signals;

    double msg_mtime = 0;
    if (!fstat(message_log, nullptr, &msg_mtime)) msg_mtime = 0;
    bool log_stale = msg_mtime != 0 && duration_min >= STALE_LOG_MIN_MINUTES && (ended_at - msg_mtime) > STALE_LOG_SECONDS;
    double stale_min = log_stale ? (ended_at - msg_mtime) / 60.0 : 0.0;

    bool hard_crash = false;
    long long assert_total = sys_tail.assert_count() + msg_tail.assert_count();
    std::vector<std::string> high;
    bool refcount_limit = false;
    Counter combined;
    combined.update(sys_tail.asserts); combined.update(msg_tail.asserts);
    if (assert_total > 0) {
        crash_signals.push_back(fmt("engine asserts: %lld total, %u distinct \xE2\x80\x94 ", assert_total, unsigned(combined.size())) +
                                join(rank_asserts(combined, 5), ", "));
        Counter res;
        ODict src;
        std::map<std::string, std::pair<std::string, int>> full;
        for (LogTail* t : {&sys_tail, &msg_tail}) {
            res.update(t->resolution_failures);
            src.update(t->resolution_source);
            for (auto& kv : t->resolution_fullsrc) full[kv.first] = kv.second;
        }
        if (!res.empty()) {
            std::vector<std::string> items, verdicts;
            for (auto& kn : res.most_common(5)) {
                const std::string& k = kn.first;
                std::string where = src.get(k), note, v;
                if (k.size() >= 3 && k.back() == '\'' && full.count(k)) {   // '([^']+)'$
                    size_t q = k.rfind('\'', k.size() - 2);
                    if (q != std::string::npos && q + 1 < k.size() - 1) {
                        std::string tok = k.substr(q + 1, k.size() - q - 2), detail;
                        v = crenv::check_token_on_disk(tok, full[k].first, full[k].second, detail);
                        if (v == "confirmed") note = " [verified in the on-disk file]";
                        else if (v == "elsewhere") note = " [on disk the token moved to " + detail + " \xE2\x80\x94 file changed since launch]";
                        else if (v == "stale") note = " [NOT in the on-disk file anymore \xE2\x80\x94 the game loaded an older copy]";
                    }
                }
                verdicts.push_back(v);
                items.push_back(k + " x" + std::to_string(kn.second) + (where.empty() ? "" : " at " + where) + note);
            }
            bool all_stale = !verdicts.empty();
            for (auto& v : verdicts) if (v != "stale") all_stale = false;
            if (all_stale)
                crash_signals.push_back(fmt("\xE2\x9A\xA0 the engine could not resolve %u name(s), but NONE of them exist in the "
                    "current on-disk file(s) \xE2\x80\x94 the game loaded a STALE copy (Steam updated the mod during/after launch). "
                    "Not a live data defect; the tester should restart the game to pick up the updated files: ", unsigned(res.size())) +
                    join(items, "; "));
            else
                crash_signals.push_back(fmt("\xE2\x9A\xA0 the engine could not resolve %u name(s) \xE2\x80\x94 this is a DATA defect with a "
                    "named location, fixable without reproducing the crash: ", unsigned(res.size())) + join(items, "; "));
        }
        for (auto& e : combined.order) if (assert_risk(e) > 0) high.push_back(e);
        if (!high.empty()) {
            std::vector<std::string> h = high;
            std::sort(h.begin(), h.end());
            if (h.size() > 4) h.resize(4);
            crash_signals.push_back(fmt("\xE2\x9A\xA0 %u assert type(s) here are associated with CRASHED sessions: sessions carrying them "
                "crash 68%% of the time against a 31%% baseline (2.4x), measured over 486 telemetry sessions: ", unsigned(high.size())) +
                join(h, ", ") + ". The high-volume asserts above them are not merely survivable, they are PROTECTIVE (25% crash "
                "rate, 0.76x) - do not triage by count alone.");
        }
        bool rc = false;
        for (auto& e : combined.order) if (has(e, "uni_char_string") || has(e, "sharing_count")) rc = true;
        if (duration_min >= 90 && rc) {
            refcount_limit = true;
            crash_signals.push_back("\xE2\x9A\xA0 matches the KNOWN engine string-refcount overflow (16-bit sharing_count wraps on "
                "multi-hour sessions \xE2\x80\x94 engine limit, not a mod defect). Mitigation: save & restart the game every ~2 hours.");
        }
        bool t4 = false;
        for (auto& e : combined.order) if (is_4tpy_season_assert(e)) t4 = true;
        if (t4)
            crash_signals.push_back("\xE2\x9A\xA0 the season/date-ordering assert here is a KNOWN 4TPY artifact \xE2\x80\x94 the campaign "
                "script forces the season back to summer to get 4 turns per year, so same-year dates sort out of order and date "
                "comparisons assert. Structural to the 4TPY design, harmless, not a mod defect \xE2\x80\x94 ignore in triage.");
    }
    Counter overflow_ctx;
    overflow_ctx.update(sys_tail.overflow_suffixes); overflow_ctx.update(msg_tail.overflow_suffixes);
    if (!overflow_ctx.empty()) {
        std::vector<std::string> p;
        for (auto& kv : overflow_ctx.most_common(6)) p.push_back(kv.first + times(kv.second));
        crash_signals.push_back("string-overflow UI context (text after the assert): " + join(p, ", "));
    }
    std::vector<std::string> level_ctx = sys_tail.level_ctx;
    level_ctx.insert(level_ctx.end(), msg_tail.level_ctx.begin(), msg_tail.level_ctx.end());
    if (!level_ctx.empty()) crash_signals.push_back("'Uknown settlement level' context: " + cut(level_ctx[0], 240));
    {
        Counter nc, coa;
        for (LogTail* t : {&sys_tail, &msg_tail}) { nc.update(t->noise_counts); coa.update(t->coa_failures); }
        if (!nc.empty()) {
            std::vector<std::string> parts;
            for (auto& kv : nc.most_common()) {
                std::string p = label_of(crt::KNOWN_NOISE_LABEL, kv.first) + times(kv.second);
                if (kv.first == "zero_pos" && !coa.empty()) {
                    std::vector<std::string> c;
                    for (auto& x : coa.most_common(2)) c.push_back(x.first + times(x.second));
                    p += " (" + join(c, ", ") + ")";
                }
                parts.push_back(p);
            }
            crash_signals.push_back("known harmless noise, ignored for triage (raw lines stay in the attached log tails): " + join(parts, "; "));
        }
        Counter snd;
        for (LogTail* t : {&sys_tail, &msg_tail}) snd.update(t->sound_raw);
        if (!snd.empty()) {
            std::vector<std::string> n;
            for (auto& kv : snd.most_common(3)) { size_t s = kv.first.rfind('/'); n.push_back(s == std::string::npos ? kv.first : kv.first.substr(s + 1)); }
            crash_signals.push_back(fmt("\xF0\x9F\x94\x8A sound pack is missing %u file(s) the game asked for (", unsigned(snd.size())) + join(n, ", ") +
                ") - the shipped .dat.feral pack is older than its soundbank/manifest. Rebuild it with the launcher's Advanced Options "
                "snd_compile_sounds (music/sfx/voice) or snd_save_events (events), with the raw files linked into data/sounds, then ship the new pack.");
        }
    }
    Counter asset_fails;
    asset_fails.update(sys_tail.asset_fails); asset_fails.update(msg_tail.asset_fails);
    ODict asset_fail_ctx = sys_tail.asset_fail_ctx;
    asset_fail_ctx.update(msg_tail.asset_fail_ctx);
    long long asset_fail_total = asset_fails.total();
    if (!asset_fails.empty()) {
        std::vector<std::string> p;
        for (auto& kv : asset_fails.most_common(5)) p.push_back(kv.first + times(kv.second));
        crash_signals.push_back(fmt("asset/model load failures: %lld total, %u distinct \xE2\x80\x94 ", asset_fail_total, unsigned(asset_fails.size())) + join(p, "; "));
    }
    Counter script_faults;
    for (auto& ln : script_tail.captured) script_faults.add(cut(sub_word_digits(strip(ln)), 120));
    long long script_fault_total = script_faults.total();
    if (script_fault_total > 0) {
        std::vector<std::string> p;
        for (auto& kv : script_faults.most_common(4)) p.push_back(kv.first + times(kv.second));
        crash_signals.push_back(fmt("script faults (scripting_log): %lld total, %u distinct \xE2\x80\x94 ", script_fault_total, unsigned(script_faults.size())) + join(p, "; "));
    }
    std::vector<std::string> quit_tail = log_stale ? std::vector<std::string>() : last_nonblank_lines(message_log, 20);
    std::vector<std::string> crash_why;
    long long error_total = sys_tail.error_count + msg_tail.error_count + script_fault_total;

    for (const std::wstring* lp : {&message_log, &error_log}) {
        unsigned long long sz = 0;
        if (!cr::exists(*lp) || !fstat(*lp, &sz, nullptr)) continue;
        std::string lb;
        if (read_range(*lp, sz >= 2 ? sz - 2 : 0, size_t(sz >= 2 ? 2 : sz), lb) && !lb.empty() && lb.back() != '\n')
            crash_signals.push_back(name_of(*lp) + " ends mid-line (no trailing newline - the process ended mid-write)");
    }
    bool save_incompat = false;
    if (!log_stale)
        for (auto& ln : last_nonblank_lines(message_log, 120)) if (has(ln, SAVE_INCOMPAT_MARKER)) save_incompat = true;
    if (save_incompat)
        crash_signals.push_back(std::string("engine refused the save: \"") + SAVE_INCOMPAT_MARKER + "\" \xE2\x80\x94 the .sav was made on a "
            "different (usually older) version of the mod's campaign map. Any abnormal-exit signals below are downstream of the failed "
            "load, NOT a gameplay CTD. Tester fix: start a new campaign, or load a save made on the current mod version.");

    SetupIssue setup_issue;
    bool init_failed = false;
    std::vector<std::string> running_mods = crenv::detect_running_mods(message_log);
    if (!log_stale) {
        std::vector<std::string> head = read_log_head(message_log), last = last_nonblank_lines(message_log, 20);
        for (auto& l : last) if (init_fail(l)) init_failed = true;
        std::vector<std::string> scan = script_tail.captured;
        scan.insert(scan.end(), head.begin(), head.end());
        scan.insert(scan.end(), last.begin(), last.end());
        std::string vf_file, sp_id, sp_file;
        bool vf = false, sp = false;
        for (auto& l : scan) if (vanilla_fallback(l, vf_file)) { vf = true; break; }
        for (auto& l : scan) if (submod_parent(l, sp_id, sp_file)) { sp = true; break; }
        bool disp = false, surf = false, marker = false;
        for (auto& l : head) if (has(l, DISPLAY_INIT_FAIL)) disp = true;
        for (auto& l : last) {
            if (has(l, DISPLAY_INIT_FAIL)) disp = true;
            if (has(l, SURFACE_FAIL)) surf = true;
            for (auto m : CLEAN_SHUTDOWN_MARKERS) if (has(l, m)) marker = true;
        }
        std::string ran = running_mods.empty() ? "unknown" : join(running_mods, ", ");
        if (disp) {
            setup_issue = {true, "the game could not start its display on this machine - not a mod crash",
                           "tester: update the graphics driver, try windowed mode, close overlays"};
            crash_signals.push_back(std::string("engine: \"") + DISPLAY_INIT_FAIL + "\" - the session never reached the menu");
        } else if (vf) {
            setup_issue = {true, "a submod ran WITHOUT its base mod - the engine fell back to vanilla files",
                           "tester: enable RIS (RTR: Imperium Surrectum) too, at the BOTTOM of the launcher's mod list, with the submod above it (ran: " + ran + ")"};
            crash_signals.push_back("vanilla ./data/" + vf_file + " loaded against mod text - the base mod was not running (mods that ran: " + ran + ")");
        } else if (sp) {
            std::string need = submod_parent_name(sp_id);
            setup_issue = {true, "a Four Romans submod ran without " + need + " - its own files failed to load",
                           "tester: enable RIS at the bottom, " + need + " above it and the Four Romans submod on top (ran: " + ran + ")"};
            crash_signals.push_back(sp_file + " of the " + need + " Four Romans submod failed to load - " + need +
                                    " was not running under it (mods that ran: " + ran + ")");
        } else if (surf) {
            crash_signals.push_back(std::string("engine: \"") + SURFACE_FAIL +
                                    "\" in the final log lines - the graphics device refused a surface just before the end");
            if (hard_crash || !marker)
                setup_issue = {true, "the graphics device failed (could not create SURFACE) right before the end",
                               "tester: update the graphics driver and close overlays (Discord, Steam)"};
        }
    }
    Shutdown sd{"clean", ""};
    if (!log_stale) {
        sd = classify_shutdown(message_log, duration_min);
        if (sd.verdict == "crash") {
            hard_crash = true;
            if (!sd.signal.empty()) { crash_signals.push_back(sd.signal); crash_why.insert(crash_why.begin(), short_crash_why(sd.signal)); }
        }
    }
    std::string battle_ctx;
    if (!log_stale && sd.verdict == "crash") {
        battle_ctx = summarize_battle(msg_tail.captured);
        if (!battle_ctx.empty()) crash_signals.push_back("last battle before exit: " + battle_ctx);
    }

    std::vector<std::wstring> crash_dumps = crdump::find_crash_dumps(log_dir, started_at - 300);
    std::set<std::wstring> stale_dumps;
    for (auto& cd : crash_dumps) {
        double ct = 0;
        if (!crdump::dump_crash_time(cd, crash_dumps, ct) || ct == 0) ct = started_at;
        if (ct < started_at - 300) stale_dumps.insert(cd);
    }
    banner(fmt("Crash-dump scan: %u found in the session window", unsigned(crash_dumps.size())) +
           (stale_dumps.empty() ? std::string(".") : fmt(" (%u from an earlier session).", unsigned(stale_dumps.size()))));
    {
        std::vector<std::wstring> keep;
        for (auto& cd : crash_dumps) {
            if (!stale_dumps.count(cd) && is_quit_heap_dump(crdump::dump_minidump_summary(cd), quit_tail)) {
                log_line("[dump] " + name_of(cd) + ": HEAP_CORRUPTION in ntdll after the quit teardown - the game closing, not a crash; left out of the report");
                continue;
            }
            keep.push_back(cd);
        }
        crash_dumps = keep;
    }
    std::set<std::pair<bool, std::string>> seen_md;
    std::vector<std::string> md_summaries, md_summaries_prev;
    std::set<std::string> fault_evidence;
    for (LogTail* t : {&sys_tail, &msg_tail}) {
        for (auto& k : t->engine_fails.order) fault_evidence.insert(k);
        for (auto& k : t->noise_counts.order) fault_evidence.insert(k);
    }
    const std::set<std::string> no_evidence;
    for (auto& cd : crash_dumps) {
        bool prev = stale_dumps.count(cd) != 0;
        if (!prev) { hard_crash = true; crash_why.insert(crash_why.begin(), "Feral crash dump " + name_of(cd)); }
        std::string info = crdump::read_crash_dump_info(cd), tag;
        if (prev) {
            double ct = 0;
            crdump::dump_crash_time(cd, crash_dumps, ct);
            tag = " \xE2\x80\x94 written " + ts_fmt(ct, "%Y-%m-%d %H:%M") + ", BEFORE this session started: it belongs to the previous "
                  "session's crash (usually the late XML twin of a .dmp already reported)";
        }
        crash_signals.push_back(std::string("Feral crash dump") + (prev ? " (previous session)" : "") + ": " + name_of(cd) +
                                (info.empty() ? "" : " (" + info + ")") + tag);
        std::string summary = crdump::dump_minidump_summary(cd);
        if (!summary.empty() && !seen_md.count({prev, summary})) {
            seen_md.insert({prev, summary});
            crash_signals.push_back(std::string("\xE2\xAE\x91 minidump") + (prev ? " (previous session)" : "") + ": " + summary);
            (prev ? md_summaries_prev : md_summaries).push_back(summary);
            std::string note = known_fault_note(summary, prev ? no_evidence : fault_evidence);
            if (!note.empty()) crash_signals.push_back("  " + note);
        }
    }
    std::string turbo_note;
    crenv::RrTurboInfo rrt;
    if (!game_modules.empty()) rrt = crenv::rrturbo_info(game_modules);
    bool have_rrt = rrt.found;
    if (have_rrt) {
        ODict tn_fields;
        if (!crenv::turbo_crash_note(rrt.dir, started_at, turbo_note, tn_fields)) turbo_note.clear();
    }
    if (!turbo_note.empty() && is_quit_heap_dump(turbo_note, quit_tail)) {
        log_line("[turbo] last_crash.txt " + turbo_note + " after the quit teardown - the game closing, not a crash; left out of the report");
        turbo_note.clear();
    }
    if (!turbo_note.empty()) {
        hard_crash = true;
        crash_why.insert(crash_why.begin(), "RR Turbo last_crash.txt: " + turbo_note);
        crash_signals.push_back("RR Turbo crash note (last_crash.txt): " + turbo_note);
        if (md_summaries.empty()) {
            md_summaries.push_back(turbo_note);
            std::string note = known_fault_note(turbo_note, fault_evidence);
            if (!note.empty()) crash_signals.push_back("  " + note);
        }
    }
    if (log_stale) {
        bool fresh_dump = false;
        for (auto& cd : crash_dumps) if (!stale_dumps.count(cd)) fresh_dump = true;
        if (fresh_dump)
            crash_signals.insert(crash_signals.begin(), fmt("message_log stopped updating ~%.0f min before the end of this %.0f-min session, "
                "but a crash dump from THIS session exists \xE2\x80\x94 the dump is the authority (the silent window is likely the hang/crash "
                "itself). Log-tail inference was still skipped for safety.", stale_min, duration_min));
        else
            crash_signals.insert(crash_signals.begin(), fmt("message_log not updated for the last ~%.0f min of a %.0f-min session \xE2\x80\x94 "
                "game logging appears OFF/misconfigured, so this session could NOT be assessed for crashes (check RR in-game logging / "
                "verify message_log.txt grows while playing)", stale_min, duration_min));
    }

    bool soft_unstable = assert_total > 0 || error_total >= 5 || asset_fail_total > 0;
    bool clean_unstable = unstable_after_clean_exit(combined, error_total, asset_fail_total);
    std::string report_status = decide_status(hard_crash, sd.verdict, soft_unstable, log_stale, save_incompat, clean_unstable ? 1 : 0);
    std::string why;
    if (report_status == "crash") {
        if (!md_summaries.empty())
            why = std::string(!turbo_note.empty() && md_summaries[0] == turbo_note ? "RR Turbo last_crash.txt" : "crash dump") + ": " +
                  drop_overlays(md_summaries[0]);
        else if (!crash_why.empty()) why = crash_why[0];
    }
    std::string status_label = session_status_label(report_status, why);

    std::vector<std::string> enabled_mods = crenv::detect_active_mods(log_dir);
    std::vector<std::string> active_mods = !running_mods.empty() ? running_mods : enabled_mods;
    std::vector<std::string> not_running;
    for (auto& m : enabled_mods)
        if (!running_mods.empty() && std::find(running_mods.begin(), running_mods.end(), m) == running_mods.end()) not_running.push_back(m);
    std::string mod_name = crenv::header_mod_name(mod_name_cfg, active_mods);
    std::string turns_note = msg_tail.turn_count ? fmt(", %lld end-turns", msg_tail.turn_count) : std::string();
    std::string long_note = long_session_note(duration_min);
    // no GitHub release of the reporter to compare against any more (it ships inside RR Turbo): check_reporter=false
    crenv::Freshness fr = crenv::version_freshness(log_dir, running_mods, APP_VERSION, false);
    std::vector<std::string> gpus = crenv::detect_gpus();
    std::string arrow_mods = active_mods.size() > 1
        ? fmt("Mods active (%u, in load order): ", unsigned(active_mods.size())) + join(active_mods, " \xE2\x86\x92 ") : std::string();
    std::vector<std::string> summary{
        "**" + std::string(APP_NAME) + " v" + APP_VERSION + " (RR Turbo " + g_turbo_version + ")**" + fr.reporter_mark +
            " \xE2\x80\x94 " + tester + " / " + mod_name + fr.beta_mark,
        "Session: " + ts_fmt(started_at, "%Y-%m-%d %H:%M") + " \xE2\x86\x92 " + ts_fmt(ended_at, "%H:%M") +
            fmt(" (%.1f min", duration_min) + turns_note + ")" + long_note,
        "OS: " + crenv::platform_string() + (gpus.empty() ? std::string() : " \xC2\xB7 GPU: " + join(gpus, "; ")),
        fmt("Errors: error_log=%lld (fatal %lld) \xC2\xB7 message_log=%lld (fatal %lld)", sys_tail.error_count, sys_tail.fatal_count,
            msg_tail.error_count, msg_tail.fatal_count),
        fmt("Asserts: %lld (%u distinct) \xC2\xB7 Script faults: %lld (%u distinct)", assert_total,
            unsigned(sys_tail.asserts.size() + msg_tail.asserts.size()), script_fault_total, unsigned(script_faults.size())),
        "Status: " + status_label,
    };
    if (mem_samples) {
        std::vector<std::string> parts{"peak working set " + gb2(mem_peak_ws)};
        if (mem_peak_priv) parts.push_back("peak private " + gb2(mem_peak_priv));
        if (mem_first_ws && mem_peak_ws > mem_first_ws) parts.push_back("trend " + gb2(mem_first_ws) + " \xE2\x86\x92 " + gb2(mem_peak_ws));
        summary.insert(summary.begin() + 3, "Memory: " + join(parts, " \xC2\xB7 ") + fmt(" (%d samples)", mem_samples));
    }
    std::vector<std::string> allowed_subs = crenv::allowed_mod_substrings(cfg("allowed_mod_substrings", ""));
    std::vector<std::string> unapproved = crenv::find_unapproved_mods(active_mods, allowed_subs);
    if (!unapproved.empty())
        summary.push_back("\xF0\x9F\x9A\xAB UNAPPROVED MOD(S) ACTIVE: " + join(unapproved, ", ") + " \xE2\x80\x94 only the RIS beta and its "
            "official submods are allowed while beta testing; this session's results may not reflect the mod");
    std::vector<std::string> triage = triage_block(report_status, !md_summaries.empty() ? md_summaries : md_summaries_prev, high,
        refcount_limit, resolve_script_locations(script_tail.captured), unapproved, !crash_dumps.empty(), setup_issue,
        !md_summaries.empty() ? fault_evidence : no_evidence, init_failed ? 1 : 0);
    if (!triage.empty()) {
        size_t at = summary.size() - 1;
        for (size_t i = 0; i < summary.size(); i++) if (starts(summary[i], "Status: ")) { at = i; break; }
        summary.insert(summary.begin() + at + 1, triage.begin(), triage.end());
    }
    if (!arrow_mods.empty()) summary.push_back(arrow_mods);
    if (!not_running.empty()) summary.push_back("Listed in mod_loading.txt but NOT running: " + join(not_running, ", "));
    summary.insert(summary.end(), fr.details.begin(), fr.details.end());
    std::string ml_text;
    { bool ok = false; ml_text = read_text(log_dir + L"\\mod_loading.txt", &ok); if (!ok) ml_text.clear(); }
    for (auto& l : crenv::mod_build_lines(ml_text)) summary.push_back(l);
    std::vector<std::string> third = game_modules.empty() ? std::vector<std::string>() : crenv::third_party_modules(game_modules);
    if (!third.empty()) {
        std::vector<std::string> s;
        for (auto& p : third) s.push_back(crenv::short_module(p));
        summary.push_back("Third-party DLLs in the game: " + join(s, ", "));
    }
    if (have_rrt)
        summary.push_back("RR Turbo loaded - on: " + (rrt.on.empty() ? std::string("(no module switched on in rtwturbo.ini)") : join(rrt.on, ", ")));
    if (vp_watch && vp_watch->battles())
        summary.push_back(fmt("Virtual player battles so far: %d (each sent as its own message)", vp_watch->battles()));
    std::string efl = crenv::engine_failure_line(msg_tail.engine_fails, msg_tail.engine_fail_first);
    if (!efl.empty()) summary.push_back(efl);
    if (!crash_signals.empty()) {
        summary.push_back("Crash signals:");
        for (auto& cs : crash_signals) summary.push_back("  \xE2\x80\xA2 " + cs);
    }
    std::string summary_text = join(summary, "\n");

    std::vector<std::string> crash_lines;
    for (auto& sm_ : (!md_summaries.empty() ? md_summaries : md_summaries_prev)) {
        FaultSig g = known_fault_signature(sm_, !md_summaries.empty() ? fault_evidence : no_evidence);
        std::string addr = replace_all(drop_overlays(sm_), "Total War ROME REMASTERED.exe", "exe");
        crash_lines.push_back(addr + (g.ok ? " - " + g.label : std::string(" - not a known address yet")) +
                              (!md_summaries.empty() ? "" : " (previous session's dump)"));
    }
    std::vector<std::string> setup;
    if (!unapproved.empty()) setup.push_back("non-RIS mod(s) running: " + join(unapproved, ", "));
    if (!not_running.empty()) setup.push_back("enabled in the launcher but NOT running: " + join(not_running, ", "));
    for (auto& v : fr.details) if (has(v, "\xF0\x9F\x94\xB4")) setup.push_back(v);
    if (setup_issue.on && triage.empty()) setup.push_back(setup_issue.headline);
    size_t derr_n = 0;
    std::vector<crenv::DataErr> derr =
        crenv::collect_data_errors({script_tail.captured, sys_tail.matched_lines, msg_tail.matched_lines}, derr_n);
    std::string gpu_short;
    if (!gpus.empty()) { gpu_short = gpus[0]; size_t p = gpu_short.find(" (driver"); if (p != std::string::npos) gpu_short.resize(p); }
    std::vector<std::string> mach;
    if (!gpu_short.empty()) mach.push_back(gpu_short);
    if (mem_peak_priv) mach.push_back(fmt("peak %.1f GB", double(mem_peak_priv) / 1073741824.0));
    std::string turbo_line;
    if (have_rrt) {
        std::string dll;
        for (auto& m : game_modules) {   // re.search(r"rtwturbo\w*\.dll$", m, re.I)
            std::string l = lower(m);
            for (size_t p = l.find("rtwturbo"); p != std::string::npos && dll.empty(); p = l.find("rtwturbo", p + 1)) {
                size_t i = p + 8;
                while (i < l.size() && wordc((unsigned char)l[i])) i++;
                if (l.compare(i, std::string::npos, ".dll") == 0) dll = m;
            }
            if (!dll.empty()) break;
        }
        turbo_line = replace_all("RR Turbo " + crenv::turbo_build(wd(dll)) + fmt(" (rtwturbo.dll, %u modules on)", unsigned(rrt.on.size())), "  ", " ");
    }
    std::vector<std::string> high_sorted = high;
    std::sort(high_sorted.begin(), high_sorted.end());
    std::string embed_text = build_embed(summary[0], summary[1], "Status: " + status_label, triage, crash_lines,
        report_status == "crash" && md_summaries.empty() ? sd.signal : std::string(), battle_ctx, setup, derr, derr_n, high_sorted,
        arrow_mods, turbo_line, join(mach, " \xC2\xB7 "),
        "Full details (all asserts, errors, OS, DLLs, Turbo settings): session_details file below");
    banner("");
    banner("--- Session summary ---");
    banner(summary_text);
    banner("");
    if (report_status == "savemap") {
        banner("Your save was made on a DIFFERENT version of the mod's campaign map,");
        banner("so the game could not load it. This is NOT a crash bug.");
        banner("Fix: start a NEW campaign, or load a save made on the current version.");
        banner("");
    }
    if (!unapproved.empty()) {
        banner("UNAPPROVED MOD(S) DETECTED: " + join(unapproved, ", "));
        banner("Only the RIS beta and its official submods may be enabled while");
        banner("beta testing \xE2\x80\x94 please disable the mod(s) above for your next session.");
        banner("");
    }
    if (!always_report && report_status == "clean" && sys_tail.error_count == 0 && msg_tail.error_count == 0 && assert_total == 0 &&
        script_fault_total == 0) {
        banner("[info] Clean exit and always_report=false \xE2\x80\x94 not sending a report.");
        if (vp_watch) vp_watch->finish();
        return 0;
    }
    if (webhook.empty() && !g_replay.on) {
        banner("[info] No webhook configured \xE2\x80\x94 skipping upload.");
        return 0;
    }

    const std::string stamp = ts_fmt(ended_at, "%Y%m%d_%H%M%S");
    std::wstring mod_loading_log = log_dir + L"\\mod_loading.txt";
    std::vector<std::string> msp;
    if (!sys_tail.matched_lines.empty())
        msp.push_back(fmt("=== error_log.txt \xE2\x80\x94 %u matched line(s) ===\n", unsigned(sys_tail.matched_lines.size())) +
                      join(sys_tail.matched_lines, "\n"));
    if (!msg_tail.matched_lines.empty())
        msp.push_back(fmt("\n=== message_log.txt \xE2\x80\x94 %u matched line(s) ===\n", unsigned(msg_tail.matched_lines.size())) +
                      join(msg_tail.matched_lines, "\n"));
    std::string matched_blob = join(msp, "\n");
    ODict first_ctx = sys_tail.assert_first_ctx;
    first_ctx.update(msg_tail.assert_first_ctx);
    std::string asserts_blob;
    if (!combined.empty()) {
        std::vector<std::string> ap{fmt("%lld total, %u distinct\n", assert_total, unsigned(combined.size()))};
        for (auto& kv : combined.most_common()) {
            ap.push_back("=== \xC3\x97" + std::to_string(kv.second) + "  " + kv.first);
            std::string c = first_ctx.get(kv.first);
            if (!c.empty()) {
                std::vector<std::string> cl;
                for (auto& l : splitlines(c)) cl.push_back("      " + l);
                ap.push_back("    first-seen context:\n" + join(cl, "\n"));
            }
        }
        asserts_blob = join(ap, "\n");
    }
    banner("Collecting log tails...");
    std::string errlog_tail = tail_bytes(error_log, 200), modload = tail_bytes(mod_loading_log, 10000);
    Files attachments{{"matched_errors_" + stamp + ".txt", matched_blob},
                      {"message_log_tail_" + stamp + ".txt", tail_bytes(message_log, 400)}};
    if (!asserts_blob.empty()) attachments.push_back({"asserts_" + stamp + ".txt", asserts_blob});
    if (have_rrt) {
        if (!rrt.settings.empty()) attachments.push_back({"rrturbo_settings_" + stamp + ".txt", rrt.settings});
        if (!rrt.log_tail.empty()) attachments.push_back({"rrturbo_log_tail_" + stamp + ".txt", rrt.log_tail});
    }
    if (!asset_fails.empty()) {
        std::vector<std::string> af{fmt("%lld total, %u distinct\n", asset_fail_total, unsigned(asset_fails.size()))};
        for (auto& kv : asset_fails.most_common()) {
            af.push_back("=== \xC3\x97" + std::to_string(kv.second) + "  " + kv.first);
            std::string c = asset_fail_ctx.get(kv.first);
            if (!c.empty()) {
                std::vector<std::string> cl;
                for (auto& l : splitlines(c)) cl.push_back("      " + l);
                af.push_back("    context:\n" + join(cl, "\n"));
            }
        }
        attachments.push_back({"asset_failures_" + stamp + ".txt", join(af, "\n")});
    }
    if (script_fault_total > 0) {
        std::vector<std::string> sf;
        for (auto& kv : script_faults.most_common(200)) sf.push_back("\xC3\x97" + std::to_string(kv.second) + "  " + kv.first);
        attachments.push_back({"script_faults_" + stamp + ".txt", join(sf, "\n")});
        attachments.push_back({"scripting_log_tail_" + stamp + ".txt", tail_bytes(scripting_log, 200)});
    }
    {
        std::string se;
        if (crvp::extract_script_errors(scripting_log, se) && !se.empty()) {
            attachments.push_back({"script_errors_verbatim_" + stamp + ".txt", se});
            summary_text += fmt("\nScript errors: %u line(s) captured verbatim for the AI Lab", unsigned(std::count(se.begin(), se.end(), '\n') + 1));
        }
    }
    if (truthy(cfg("upload_ai_log", "true"))) {
        double t_ai = now_ts();
        banner("Compressing the campaign AI log (can take a minute on long sessions)...");
        std::string blob, ai_summary;
        if (crai::extract(log_dir, MAX_REPORT_BYTES, blob, ai_summary)) {
            attachments.push_back({"campaign_ai_extract_" + stamp + ".txt.lzma", blob});
            summary_text += "\nAI log: " + ai_summary + fmt(" (%.0fs)", now_ts() - t_ai);
            log_line("[ailab] " + ai_summary);
        } else {
            summary_text += "\nAI log: not found (the game writes it only with -ai_log on its command line)";
        }
    }
    if (report_status != "savemap" && truthy(cfg("upload_save", "true"))) {
        std::wstring latest_save = crdump::find_latest_save(log_dir);
        if (latest_save.empty()) summary_text += "\nSave: none found";
        else {
            banner("Zipping the latest save...");
            std::string z;
            bool ok = crdump::zip_one(latest_save, z);
            long long limit = (long long)(atof(cfg("max_save_mb", "8").c_str()) * 1024 * 1024);
            unsigned long long ssz = 0;
            fstat(latest_save, &ssz, nullptr);
            if (!ok) summary_text += "\nSave: " + name_of(latest_save) + " (could not read)";
            else if ((long long)z.size() <= limit) {
                attachments.push_back({stem_of(latest_save) + ".zip", z});
                summary_text += "\nSave: " + name_of(latest_save) + fmt(" (%llu MB, %u KB zipped)", ssz / (1024 * 1024), unsigned(z.size() / 1024));
            } else
                summary_text += "\nSave: " + name_of(latest_save) + fmt(" too large to upload (%u MB zipped > %lld MB limit)",
                                                                       unsigned(z.size() / (1024 * 1024)), limit / (1024 * 1024));
        }
    }
    Files dump_attachments;
    bool any_fresh_dump_attached = false;
    for (auto& cd : crash_dumps) {
        std::string z;
        unsigned long long dsz = 0;
        fstat(cd, &dsz, nullptr);
        if (!crdump::zip_one(cd, z)) summary_text += "\nCrash dump: " + name_of(cd) + " (could not read)";
        else if (z.size() <= MAX_REPORT_BYTES) {
            dump_attachments.push_back({stem_of(cd) + ".zip", z});
            any_fresh_dump_attached = any_fresh_dump_attached || !stale_dumps.count(cd);
            summary_text += "\nCrash dump: " + name_of(cd) + fmt(" (%llu KB, %u KB zipped) \xE2\x80\x94 sent below", dsz / 1024, unsigned(z.size() / 1024));
        } else
            summary_text += "\nCrash dump " + name_of(cd) + fmt(" too large to attach (%u MB zipped)", unsigned(z.size() / (1024 * 1024)));
    }
    if (!crash_dumps.empty()) {
        std::vector<std::wstring> fresh;
        for (auto& p : crash_dumps) if (!stale_dumps.count(p)) fresh.push_back(p);
        const std::vector<std::wstring>& pool = fresh.empty() ? crash_dumps : fresh;
        std::wstring newest;
        double best = -1e300;
        for (auto& p : pool) { double mt = 0; fstat(p, nullptr, &mt); if (mt > best) { best = mt; newest = p; } }
        std::vector<std::pair<std::string, std::string>> embedded =
            crdump::extract_dump_logs(newest, {"battle_ai_log.txt", "campaign_ai_log.txt", "message_log.txt"}, 64);
        std::vector<std::string> names;
        for (auto& e : embedded) {
            names.push_back(e.first);
            std::vector<std::string> lines = splitlines(e.second);
            if (lines.size() > 200) lines.erase(lines.begin(), lines.end() - 200);
            std::string tail = join(lines, "\n");
            if (!strip(tail).empty())
                attachments.push_back({"dump_" + replace_all(e.first, ".txt", "") + "_" + stamp + ".txt", tail});
        }
        if (!embedded.empty()) summary_text += "\nCrash-dump logs decoded: " + join(names, ", ");
    }
    for (auto& ln : splitlines(summary_text))
        if ((starts(ln, "Save: ") || starts(ln, "Crash dump")) && !has(embed_text, ln.c_str())) embed_text += "\n" + ln;
    std::string details = summary_text + "\n\n===== error_log.txt (tail) =====\n" + fix_utf8(errlog_tail) +
                          "\n\n===== mod_loading.txt =====\n" + fix_utf8(modload);
    attachments.insert(attachments.begin(), {"session_details_" + stamp + ".txt", details});

    int rc = 0;
    {
        banner("Uploading report to Discord...");
        int http_status = 0;
        PostError err;
        if (upload(webhook, embed_text, attachments, report_status, http_status, err)) {
            banner(fmt("Upload OK (HTTP %d).", http_status));
        } else if (err.code) {
            std::string retry_url = (err.code == 401 || err.code == 404) ? heal_dead_webhook(webhook) : std::string();
            if (!retry_url.empty()) {
                banner(fmt("[warn] That webhook is gone (HTTP %d) \xE2\x80\x94 retrying on the current one...", err.code));
                PostError e2;
                if (upload(retry_url, embed_text, attachments, report_status, http_status, e2)) {
                    webhook = retry_url;
                    banner(fmt("Upload OK (HTTP %d) \xE2\x80\x94 %s updated, so this fixes itself from now on.", http_status, CONFIG_FILENAME));
                } else {
                    banner("[error] Retry on the current webhook failed too: " + post_error_text(e2));
                    rc = 2;
                }
            } else {
                banner(fmt("[error] Discord rejected the report: HTTP %d %s", err.code, err.reason.c_str()));
                if (!err.detail.empty()) banner("        Discord says: " + cut(err.detail, 300));
                if (err.code == 401 || err.code == 404) {
                    banner("        The report channel's webhook has been deleted or revoked, so NO tester");
                    banner("        can upload right now. This is not something you can fix on your end \xE2\x80\x94");
                    banner("        please tell the RIS devs, and keep crash_reporter.log (RR Turbo's folder).");
                } else {
                    banner("        (400 = malformed report \xE2\x80\x94 send crash_reporter.log)");
                }
                rc = 2;
            }
        } else {
            banner("[error] Upload failed: " + post_error_text(err));
            rc = 2;
        }
    }
    if (truthy(cfg("upload_ai_watch", "true")) && !g_replay.on) {
        std::string aw_blob, aw_summary;
        if (crvp::extract_aiwatch(started_at, aw_blob, aw_summary)) {
            banner("Uploading AI watch rounds...");
            int st = 0;
            PostError e;
            if (upload(webhook, "AI watch - " + tester + " / " + mod_name + "\n" + aw_summary, Files{{"ai_watch_" + stamp + ".zip", aw_blob}},
                       "aiwatch", st, e)) {
                log_line("[aiwatch] sent: " + aw_summary);
                banner("AI watch rounds uploaded.");
            } else {
                log_line("[aiwatch] upload failed: " + post_error_text(e));
                banner("[warn] AI watch upload failed: " + post_error_text(e));
            }
        }
    }
    if (vp_watch) vp_watch->finish();
    if (!dump_attachments.empty()) {
        std::string title, st;
        if (any_fresh_dump_attached) {
            title = "\xF0\x9F\x94\xB4 Feral crash dump (CTD) \xE2\x80\x94 " + tester + " / " + mod_name;
            st = "crash";
        } else {
            title = "\xE2\x9A\xAA Feral crash dump from a PREVIOUS session (late XML twin, no new crash) \xE2\x80\x94 " + tester + " / " + mod_name;
            st = "prevdump";
        }
        banner("Uploading crash dump...");
        int hs = 0;
        PostError e;
        if (upload(webhook, title, dump_attachments, st, hs, e)) banner("Crash dump uploaded.");
        else banner("[warn] Crash dump upload failed: " + post_error_text(e));
    }
    if (rc == 2) return 2;
    banner("Report sent.");
    return 0;
}

// ---------------------------------------------------------------- entry points
// RRTurbo.exe --crash-report [--log-dir D --start TS --end TS --out D]  (the last four = offline replay, no upload)
// RRTurbo.exe --crash-report-selftest
static void say_line(const std::string& s) { banner(s); }
// --post-to: plain http to 127.0.0.1 only, no user name or password part (no way to send a replay anywhere else)
static bool loopback_url(const wchar_t* u) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.dwUserNameLength = DWORD(-1);
    uc.dwPasswordLength = DWORD(-1);
    if (!WinHttpCrackUrl(u, 0, 0, &uc)) return false;
    return uc.nScheme == INTERNET_SCHEME_HTTP && uc.dwUserNameLength == 0 && uc.dwPasswordLength == 0 && wcscmp(host, L"127.0.0.1") == 0;
}
static int entry(int argc, wchar_t** argv, const std::wstring& dir, const std::string& turbo_version) {
    g_dir = dir;
    g_turbo_version = turbo_version;
    g_logfile = dir + L"\\" + wd(LOG_FILENAME);
    for (int i = 1; i + 1 < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--log-dir") { g_replay.on = true; g_replay.log_dir = argv[i + 1]; }
        else if (a == L"--out") g_replay.out_dir = argv[i + 1];
        else if (a == L"--start") g_replay.start = _wtof(argv[i + 1]);
        else if (a == L"--end") g_replay.end = _wtof(argv[i + 1]);
        else if (a == L"--post-to" && loopback_url(argv[i + 1])) g_replay.post_to = u8(argv[i + 1]);
    }
    if (g_replay.on) {
        if (g_replay.out_dir.empty()) return 1;
        CreateDirectoryW(g_replay.out_dir.c_str(), nullptr);
        g_logfile = g_replay.out_dir + L"\\crash_reporter.log";
    }
    // the log file: capped like Python's log_line (over 1 MB -> its last 200 KB)
    unsigned long long sz = 0;
    if (fstat(g_logfile, &sz, nullptr) && sz > 1000000) {
        std::string t;
        if (read_range(g_logfile, sz - 200000, 200000, t)) write_file(g_logfile, "...[older log trimmed]...\n" + t);
    }
    crvp::g_say = &say_line;
    crvp::g_log = &log_line;
    int rc = 1;
    try { rc = crash_report_main(); }
    catch (const std::exception& e) { banner(std::string("[FATAL] crash reporter error: ") + e.what()); log_line("[FATAL] " + std::string(e.what())); }
    return rc;
}
}  // namespace crr
