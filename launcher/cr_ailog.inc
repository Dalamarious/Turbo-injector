// cr_ailog.inc - campaign_ai_log filter + extract of the RIS crash reporter, ported from Python
// (the RIS Crash Reporter: ai_log_patterns.py, crash_reporter.py extract_ai_log / REAL_AI_LOG_SAMPLES / selftest).
//
// The 31 regexes of ai_log_patterns.AI_LOG_LINE_PATTERNS (re.search on the latin-1 decoded line) are matched by a
// tiny deterministic matcher over literal templates - NO std::regex on the per-line path. Every greedy class below
// is followed by a character the class cannot match, so a greedy scan with no backtracking gives exactly the
// answer Python's backtracking engine gives; the three lazy "(.+?)" tails are looped explicitly, and the
// hand-reasoned patterns (23 mission, 27 production alternatives, 28 err, 29 sudo, 30 char/army) are plain code.
// Python's Unicode classes on a latin-1 str: \w = isalnum() or '_', \d = 0-9 (no other decimal digit below 256),
// \s = str.isspace(). Lines carry no line terminator (so "$" = end of the line, "." matches every char).
//
// Include once into one translation unit (after lzma_enc.inc, which it also includes itself). C++14.
#ifndef CR_AILOG_INC
#define CR_AILOG_INC

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <string>
#include <vector>
#ifdef small
#undef small   // windows.h (rpcndr.h) defines small as char; lzma_enc.inc uses it as a parameter name
#endif
#include "lzma_enc.inc"

namespace crai {

extern const char* const REAL_SAMPLES[];
extern const int REAL_SAMPLE_COUNT;

namespace detail {

// ---- character classes (Python re, str pattern, latin-1 decoded text) ----
inline bool is_w(unsigned char c) {
    if (c < 128) return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    if (c == 0xAA || c == 0xB5 || c == 0xBA) return true;                   // feminine/masculine ordinal, micro
    if (c == 0xB2 || c == 0xB3 || c == 0xB9 || (c >= 0xBC && c <= 0xBE)) return true;   // superscripts, fractions (isnumeric)
    return c >= 0xC0 && c != 0xD7 && c != 0xF7;                             // latin-1 letters
}
inline bool is_s(unsigned char c) {   // str.isspace()
    return (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0;
}
inline bool is_d(unsigned char c) { return c >= '0' && c <= '9'; }
inline bool is_lc(unsigned char c) { return c >= 'a' && c <= 'z'; }

// Template codes (octal escapes: a following digit or hex letter cannot be swallowed).
#define CRAI_NQ   "\001"   // [^']+
#define CRAI_DG   "\002"   // \d+
#define CRAI_SD   "\003"   // -?\d+
#define CRAI_WD   "\004"   // \w+
#define CRAI_NS   "\005"   // \S+
#define CRAI_NDQ  "\006"   // [^"]+
#define CRAI_NPR  "\007"   // [^)]*
#define CRAI_TABS "\010"   // \t*

// Match template t at s[p..]; advances p. Prefix match (no end anchor).
inline bool seq(const unsigned char* s, size_t n, size_t& p, const char* t) {
    for (; *t; ++t) {
        unsigned char c = (unsigned char)*t;
        switch (c) {
        case 1: { size_t q = p; while (q < n && s[q] != '\'') q++; if (q == p) return false; p = q; break; }
        case 2: { size_t q = p; while (q < n && is_d(s[q])) q++; if (q == p) return false; p = q; break; }
        case 3: { size_t q = p; if (q < n && s[q] == '-') q++;
                  size_t d = q; while (q < n && is_d(s[q])) q++; if (q == d) return false; p = q; break; }
        case 4: { size_t q = p; while (q < n && is_w(s[q])) q++; if (q == p) return false; p = q; break; }
        case 5: { size_t q = p; while (q < n && !is_s(s[q])) q++; if (q == p) return false; p = q; break; }
        case 6: { size_t q = p; while (q < n && s[q] != '"') q++; if (q == p) return false; p = q; break; }
        case 7: { while (p < n && s[p] != ')') p++; break; }
        case 8: { while (p < n && s[p] == '\t') p++; break; }
        default: if (p >= n || s[p] != c) return false; p++; break;
        }
    }
    return true;
}

// "(.+?)" followed by template tt: some k > p where tt matches at k.
inline bool lazy_then(const unsigned char* s, size_t n, size_t p, const char* tt) {
    for (size_t k = p + 1; k <= n; k++) {
        size_t q = k;
        if (seq(s, n, q, tt)) return true;
    }
    return false;
}

enum { T_NONE = 0, T_LAZY = 1, T_REST = 2, T_MISSION = 3, T_PRODALT = 4 };
struct Pat { const char* head; int tail; const char* tt; };

// The "^AI: " patterns, head = everything after "AI: ". Index 0 = the faction turn header (is_turn_block).
inline const Pat* pats(int& count) {
    static const Pat P[] = {
        /* 0 */  { CRAI_TABS "start '" CRAI_NQ "' for year " CRAI_SD ", season " CRAI_WD, T_NONE, 0 },
        /* 1 */  { "campaign: mission move nonlocal: char '" CRAI_NQ "' moving towards sett '" CRAI_NQ "', priority " CRAI_DG, T_NONE, 0 },
        /* 2a */ { "named cc: character '" CRAI_NQ "' told to move to '" CRAI_NQ "', priority " CRAI_DG, T_NONE, 0 },
        /* 2b */ { "named cc: army '" CRAI_NQ "' told to move to '" CRAI_NQ "', priority " CRAI_DG, T_NONE, 0 },
        /* 3 */  { "campaign: res for char '" CRAI_NQ "' assigned to reg " CRAI_DG " at priority " CRAI_DG, T_NONE, 0 },
        /* 4 */  { "resource for char '" CRAI_NQ "' released by controller", T_NONE, 0 },
        /* 5 */  { "campaign for region '" CRAI_DG "' aborted because of insufficient available strength", T_NONE, 0 },
        /* 6 */  { "campaign: campaign for '" CRAI_NQ "' (reg " CRAI_DG ", des " CRAI_DG ") using strategy ACS_" CRAI_WD
                   ". required str " CRAI_DG " (ACZ_" CRAI_WD "), allocated str " CRAI_DG, T_NONE, 0 },
        /* 7 */  { "finance: est income " CRAI_SD ", est maintenance " CRAI_SD ", est outgoings " CRAI_SD
                   " -- spending max " CRAI_SD ", spending norm " CRAI_SD "; balance " CRAI_WD ", state AFS_" CRAI_WD, T_NONE, 0 },
        /* 8 */  { "-- building '" CRAI_NQ "' at priority " CRAI_DG, T_NONE, 0 },
        /* 9 */  { "campaign: garrison of settlement '" CRAI_NQ "' told to split, " CRAI_DG " units leaving, priority " CRAI_DG, T_NONE, 0 },
        /* 10 */ { "mildir: " CRAI_NS " attack authorised against '" CRAI_NQ "'", T_NONE, 0 },
        /* 11a */{ CRAI_DG " spies assigned this turn", T_NONE, 0 },
        /* 11b */{ CRAI_DG " assassins assigned this turn", T_NONE, 0 },
        /* 12 */ { "ltgd: army strength " CRAI_DG ", free army strength " CRAI_DG ", navy strength " CRAI_DG, T_NONE, 0 },
        /* 13 */ { "ltgd: '" CRAI_NQ "' invade '" CRAI_NQ "', ", T_LAZY, " >> ALI_" CRAI_WD " (" CRAI_DG ")" },
        /* 14 */ { "ltgd: defend (" CRAI_NPR ") vs fac '" CRAI_NQ "': ", T_LAZY, " >> ALD_" CRAI_WD },
        /* 15 */ { "-- troop type '" CRAI_NQ "' at priority " CRAI_DG, T_NONE, 0 },
        /* 16 */ { "region control: settlement '" CRAI_NQ "', (pop " CRAI_DG ", old order " CRAI_SD "), tax TAX_LEVEL_" CRAI_WD " due to ", T_REST, 0 },
        /* 17 */ { "production: started recruitment of '" CRAI_NQ "' at '" CRAI_NQ "', priority " CRAI_DG ", prod type AI_PROD_" CRAI_WD, T_NONE, 0 },
        /* 18 */ { "production: started '" CRAI_NQ "' at '" CRAI_NQ "', priority " CRAI_DG ", prod type AI_PROD_" CRAI_WD, T_NONE, 0 },
        /* 19 */ { "ltgd: number of invasion targets: " CRAI_DG, T_NONE, 0 },
        /* 20 */ { "number of spies " CRAI_DG ", number of assassins " CRAI_DG, T_NONE, 0 },
        /* 21 */ { "named cc: leader status '" CRAI_NQ "', heir status '" CRAI_NQ "', ungoverned cities " CRAI_DG " / " CRAI_DG
                   ", adoptees " CRAI_DG ", resources " CRAI_DG " (total str " CRAI_DG ")", T_NONE, 0 },
        /* 22 */ { "production: settlement '" CRAI_NQ "' is busy constructing ", T_LAZY, ", considering repairs" },
        /* 23 */ { "campaign: mission ", T_MISSION, 0 },
        /* 24 */ { "worldwide: char '" CRAI_NQ "' assigned (in region " CRAI_DG ") at priority " CRAI_DG, T_NONE, 0 },
        /* 25 */ { "resource for char '" CRAI_NQ "' released by worldwide controller in region " CRAI_DG, T_NONE, 0 },
        /* 26 */ { "Diplomat CC: Character \"" CRAI_NDQ "\" told to move to settlement \"" CRAI_NDQ "\". Task: " CRAI_WD
                   ". Initiate: " CRAI_WD ". Priority " CRAI_DG, T_NONE, 0 },
        /* 27 */ { "production: ", T_PRODALT, 0 },
    };
    count = (int)(sizeof(P) / sizeof(P[0]));
    return P;
}

// ^AI: campaign: mission ([a-z]+(?: \([a-z]+\)| [a-z]+)*):<space>   (p = just after "mission ")
inline bool mission_tail(const unsigned char* s, size_t n, size_t p) {
    size_t q = p; while (q < n && is_lc(s[q])) q++;
    if (q == p) return false;
    p = q;
    for (;;) {
        if (p < n && s[p] == ' ') {
            if (p + 1 < n && s[p + 1] == '(') {
                size_t r = p + 2; while (r < n && is_lc(s[r])) r++;
                if (r == p + 2 || r >= n || s[r] != ')') break;
                p = r + 1; continue;
            }
            size_t r = p + 1; while (r < n && is_lc(s[r])) r++;
            if (r == p + 1) break;
            p = r; continue;
        }
        break;
    }
    return p + 1 < n && s[p] == ':' && s[p + 1] == ' ';
}

// ^AI: production: (sufficient numbers of troops[^.]*|not enough cash[^.]*|no more useful[^.]*)\.?$
inline bool prodalt_tail(const unsigned char* s, size_t n, size_t p) {
    static const char* const L[3] = { "sufficient numbers of troops", "not enough cash", "no more useful" };
    for (int i = 0; i < 3; i++) {
        size_t q = p;
        if (!seq(s, n, q, L[i])) continue;
        while (q < n && s[q] != '.') q++;
        if (q == n) return true;
        if (q == n - 1) return true;     // one trailing '.'
        return false;
    }
    return false;
}

inline bool ai_prefix(const unsigned char* s, size_t n) {
    return n >= 4 && s[0] == 'A' && s[1] == 'I' && s[2] == ':' && s[3] == ' ';
}

inline bool match_ai(const unsigned char* s, size_t n) {
    int cnt; const Pat* P = pats(cnt);
    for (int i = 0; i < cnt; i++) {
        size_t p = 4;
        if (!seq(s, n, p, P[i].head)) continue;
        switch (P[i].tail) {
        case T_NONE: return true;
        case T_LAZY: if (lazy_then(s, n, p, P[i].tt)) return true; break;
        case T_REST: if (p < n) return true; break;                 // "(.+?)\.?$" : any non-empty rest
        case T_MISSION: if (mission_tail(s, n, p)) return true; break;
        case T_PRODALT: if (prodalt_tail(s, n, p)) return true; break;
        }
    }
    return false;
}

// ^\s*err: (.+?)\s*$
inline bool match_err(const unsigned char* s, size_t n) {
    size_t p = 0; while (p < n && is_s(s[p])) p++;
    if (n - p < 6) return false;                                   // "err: " + at least one char
    return memcmp(s + p, "err: ", 5) == 0;
}

// sudo ([a-z_]+)((?: [^\s]+)*)\s*$   (unanchored)
inline bool match_sudo(const unsigned char* s, size_t n) {
    if (n < 6) return false;
    for (size_t i = 0; i + 6 <= n; i++) {
        if (s[i] != 's' || memcmp(s + i, "sudo ", 5) != 0) continue;
        size_t q = i + 5;
        size_t a = q; while (q < n && (is_lc(s[q]) || s[q] == '_')) q++;
        if (q == a) continue;
        for (;;) {                                                  // (?: \S+)*
            if (q + 1 < n && s[q] == ' ' && !is_s(s[q + 1])) {
                q++; while (q < n && !is_s(s[q])) q++;
            } else break;
        }
        while (q < n && is_s(s[q])) q++;                            // \s*$
        if (q == n) return true;
    }
    return false;
}

// char '([^']+)'|character '([^']+)'|army '([^']+)'   (unanchored)
inline bool match_mention(const unsigned char* s, size_t n) {
    // q = index of the opening quote; the name needs one non-quote char and a later quote
    const unsigned char* last = (const unsigned char*)memchr(s, '\'', n);
    if (!last) return false;
    size_t lastq = 0;
    for (size_t i = n; i > 0; i--) if (s[i - 1] == '\'') { lastq = i - 1; break; }
    for (size_t q = (size_t)(last - s); q < n; q++) {
        if (s[q] != '\'' || q < 5 || s[q - 1] != ' ') continue;
        bool lit = memcmp(s + q - 5, "char ", 5) == 0 || memcmp(s + q - 5, "army ", 5) == 0 ||
                   (q >= 10 && memcmp(s + q - 10, "character ", 10) == 0);
        if (!lit) continue;
        size_t j = q + 1;
        if (j < lastq && s[j] != '\'') return true;
    }
    return false;
}

inline bool keep_u(const unsigned char* s, size_t n) {
    if (ai_prefix(s, n) && match_ai(s, n)) return true;
    if (match_err(s, n)) return true;
    if (match_sudo(s, n)) return true;
    return match_mention(s, n);
}

inline bool turn_u(const unsigned char* s, size_t n) {
    if (!ai_prefix(s, n)) return false;
    int cnt; const Pat* P = pats(cnt);
    size_t p = 4;
    return seq(s, n, p, P[0].head);
}

// Python text-mode line iteration (universal newlines: \n, \r\n and lone \r all end a line). f(ptr, len), no terminator.
template <class F>
inline bool for_each_line(const std::wstring& path, F&& f) {
    FILE* fp = _wfopen(path.c_str(), L"rb");
    if (!fp) return false;
    std::vector<char> buf(4u << 20);
    std::string carry;
    bool skip_lf = false;
    for (;;) {
        size_t got = fread(buf.data(), 1, buf.size(), fp);
        if (!got) break;
        const char* b = buf.data();
        size_t i = 0;
        if (skip_lf) { if (b[0] == '\n') i = 1; skip_lf = false; }
        size_t start = i;
        for (; i < got; i++) {
            char c = b[i];
            if (c != '\n' && c != '\r') continue;
            if (carry.empty()) f(b + start, i - start);
            else { carry.append(b + start, i - start); f(carry.data(), carry.size()); carry.clear(); }
            if (c == '\r') { if (i + 1 < got) { if (b[i + 1] == '\n') i++; } else skip_lf = true; }
            start = i + 1;
        }
        if (start < got) carry.append(b + start, got - start);
    }
    if (!carry.empty()) f(carry.data(), carry.size());
    fclose(fp);
    return true;
}

inline std::string with_commas(unsigned long long v) {
    std::string d = std::to_string(v), r;
    int c = 0;
    for (size_t i = d.size(); i > 0; i--) {
        r.insert(r.begin(), d[i - 1]);
        if (++c % 3 == 0 && i > 1) r.insert(r.begin(), ',');
    }
    return r;
}

struct Sweep { std::string blob; unsigned long long kept, total, blocks; bool ok; };

// One pass over the log. skip_blocks == 0 keeps everything (the preamble before the first header too).
inline Sweep sweep(const std::wstring& path, unsigned long long skip_blocks) {
    Sweep r; r.kept = r.total = r.blocks = 0; r.ok = false;
    lzenc::Encoder enc(1u << 23);
    std::string hdr;
    hdr.push_back((char)enc.props_byte());
    uint32_t d = enc.dict();
    for (int i = 0; i < 4; i++) hdr.push_back((char)(d >> (8 * i)));
    for (int i = 0; i < 8; i++) hdr.push_back((char)0xFF);
    std::string ob; ob.reserve((1u << 20) + 4096);
    unsigned long long seen = 0;
    r.ok = for_each_line(path, [&](const char* line, size_t n) {
        r.total++;
        const unsigned char* s = (const unsigned char*)line;
        bool is_block = turn_u(s, n);
        if (is_block) seen++;
        if (skip_blocks && seen <= skip_blocks) return;
        if (!is_block && !keep_u(s, n)) return;
        if (is_block) r.blocks++;
        r.kept++;
        ob.append(line, n);
        ob.push_back('\n');
        if (ob.size() >= (1u << 20)) { enc.write(ob.data(), ob.size()); ob.clear(); }
    });
    if (!ob.empty()) enc.write(ob.data(), ob.size());
    enc.finish();
    r.blob = hdr + enc.out();
    return r;
}

}  // namespace detail

inline bool keep_line(const char* s, size_t n) { return detail::keep_u((const unsigned char*)s, n); }
inline bool is_turn_block(const char* s, size_t n) { return detail::turn_u((const unsigned char*)s, n); }

// extract_ai_log(log_dir, max_bytes): false = None. blob = LZMA "alone" bytes, summary = the Python summary string.
inline bool extract(const std::wstring& log_dir, size_t max_bytes, std::string& blob, std::string& summary) {
    std::wstring path = log_dir;
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/') path += L'\\';
    path += L"campaign_ai_log.txt";
    long long src_bytes = 0;
    {
        FILE* f = _wfopen(path.c_str(), L"rb");
        if (!f) return false;
        _fseeki64(f, 0, SEEK_END);
        src_bytes = _ftelli64(f);
        fclose(f);
    }
    if (src_bytes <= 0) return false;

    detail::Sweep sw = detail::sweep(path, 0);
    if (!sw.ok) return false;
    unsigned long long total_blocks = sw.blocks, retained = total_blocks, dropped = 0;
    int guard = 0;
    // Halve the retained block count against the FIRST sweep's total, 15% slack, strictly decreasing (as Python).
    while (sw.blob.size() > max_bytes && retained > 1 && guard < 24) {
        guard++;
        double est = (double)((long long)retained * (long long)max_bytes) * 0.85 / (double)sw.blob.size();
        unsigned long long e = (unsigned long long)est;
        unsigned long long m = retained - 1 < e ? retained - 1 : e;
        retained = m > 1 ? m : 1;
        dropped = total_blocks - retained;
        sw = detail::sweep(path, dropped);
        if (!sw.ok) return false;
    }
    if (sw.kept == 0) return false;

    summary = "campaign_ai_log: " + std::to_string((unsigned long long)(src_bytes / (1024 * 1024))) + " MB / " +
              detail::with_commas(sw.total) + " lines -> " + detail::with_commas(sw.kept) + " analysed lines, " +
              std::to_string((unsigned long long)(sw.blob.size() / 1024)) + " KB lzma, " +
              std::to_string(sw.blocks) + " turn blocks";
    if (dropped) summary += " (oldest " + std::to_string(dropped) + " blocks dropped to fit)";
    blob.swap(sw.blob);
    return true;
}

// REAL_AI_LOG_SAMPLES, verbatim: one real line per pattern.
const char* const REAL_SAMPLES[] = {
    "AI: \t\t\t\tstart 'dummies' for year -270, season summer",
    "AI: campaign: mission move nonlocal: char 'Captain Proteus' moving towards sett 'Pella', priority 400.",
    "AI: named cc: army 'Bellovesus' told to move to 'Decetia', priority 100.",
    "AI: campaign: res for char 'Captain Nabag' assigned to reg 1017 at priority 1.",
    "AI: resource for char 'Captain Bodmelqart' released by controller",
    "AI: campaign for region '1040' aborted because of insufficient available strength.",
    "AI: campaign: campaign for 'Armenian Rebels Settlement' (reg 1306, des 129) using strategy ACS_DEFEND_BORDER. required str 0 (ACZ_STAY_AT_HOME), allocated str 0; num res 0.",
    "AI: finance: est income 101, est maintenance 378, est outgoings 378 -- spending max 0, spending norm -277; balance AFB_EARN_MINUTE, state AFS_PAUPER",
    "AI: -- building 'Small Treasury' at priority 171.",
    "AI: campaign: garrison of settlement 'Carthage' told to split, 10 units leaving, priority 650.",
    "AI: mildir: invade_<other> attack authorised against 'slave'.",
    "AI: 0 spies assigned this turn",
    "AI: ltgd: army strength 2125, free army strength 2125, navy strength 0.",
    "AI: ltgd: 'carthage' invade 'corsi', not at war, good production against strongest neighbour >> ALI_START_PLAN (200).",
    "AI: ltgd: defend (frontline .000132, free 9.486274, product 21.18303) vs fac 'acragas': not at war, bad frontline, decent free strength >> ALD_DEFEND_DEEP.",
    "AI: -- troop type 'Caetrati Infantry' at priority 40.",
    "AI: region control: settlement 'Roman Rebels 1 Settlement', (pop 400, old order 0), tax TAX_LEVEL_LOW due to enough money",
    "AI: production: started recruitment of 'hyrkanian foot archers' at 'Parnon Taphai', priority 25, prod type AI_PROD_TYPE_BALANCED.",
    "AI: production: started 'building new, garrison' at 'Sexi', priority 6496, prod type AI_PROD_TYPE_MILITARY.",
    "AI: ltgd: number of invasion targets: 0",
    "AI: number of spies 0, number of assassins 0.",
    "AI: named cc: leader status 'free', heir status 'free', ungoverned cities 0 / 1, adoptees 0, resources 0 (total str 0).",
    "AI: production: settlement 'Iol' is busy constructing building upgrade, military_industrial_complex to level 1, considering repairs.",
    "AI: campaign: mission move: char 'Admiral Baalshafot' moving towards tile (123, 356) in region (0), priority 924 (move towards a position to take on a passenger).",
    "AI: worldwide: char 'Ptolemaios' assigned (in region 1256) at priority 0.",
    "AI: resource for char 'Ptolemaios' released by worldwide controller in region 1252.",
    "AI: Diplomat CC: Character \"Cassivellaunus\" told to move to settlement \"Vesontio\". Task: DIPLOMACY. Initiate: Yes. Priority 1000",
    "AI: production: sufficient numbers of troops but enough cash for more, so continuing to recruit.",
    "err: no building of this type in settlement",
    "AI: campaign: campaign for 'Armenian Rebels Settlement' (reg 1306, des 129) using strategy ACS_DEFEND_BORDER. required str 0 (ACZ_STAY_AT_HOME), allocated str 0; num res 0.sudo set_building_health local hinterland_region",
    "AI: naval controller: ARMY resource for char 'Admiral Yahua' assigned for reg 0.",
};
const int REAL_SAMPLE_COUNT = (int)(sizeof(REAL_SAMPLES) / sizeof(REAL_SAMPLES[0]));

// The AI-log part of the Python selftest(). Returns 0 = ok, 1 = fail. print() gets one line at a time.
inline int selftest(void (*print)(const char*)) {
    const int kPatternCount = 31;   // len(ai_log_patterns.AI_LOG_LINE_PATTERNS)
    char b[512];
    bool ok = true;
    print("ai_log filter built in: True");
    const char* header = "AI: \t\t\t\tstart 'dummies' for year -270, season summer";
    struct Chk { const char* label; bool got; bool want; } checks[] = {
        { "faction turn header", keep_line(header, strlen(header)), true },
        { "is_turn_block on it", is_turn_block(header, strlen(header)), true },
        { "unanchored char mention", keep_line("AI: ltgd: army 'Ulkos' considered", strlen("AI: ltgd: army 'Ulkos' considered")), true },
        { "unrelated line dropped", keep_line("AI: ltgd: considering invade of epirus", strlen("AI: ltgd: considering invade of epirus")), false },
    };
    for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        bool good = (checks[i].got == checks[i].want);
        snprintf(b, sizeof(b), "  %-26s %-5s %s", checks[i].label, checks[i].got ? "True" : "False",
                 good ? "ok" : (checks[i].want ? "FAIL (expected True)" : "FAIL (expected False)"));
        print(b);
        if (!good) ok = false;
    }
    int dropped = 0;
    std::vector<const char*> dropped_lines;
    for (int i = 0; i < REAL_SAMPLE_COUNT; i++)
        if (!keep_line(REAL_SAMPLES[i], strlen(REAL_SAMPLES[i]))) { dropped++; dropped_lines.push_back(REAL_SAMPLES[i]); }
    snprintf(b, sizeof(b), "  %-26s %d patterns, %d/%d real lines kept", "pattern coverage", kPatternCount,
             REAL_SAMPLE_COUNT - dropped, REAL_SAMPLE_COUNT);
    print(b);
    if (dropped) {
        ok = false;
        for (size_t i = 0; i < dropped_lines.size() && i < 6; i++) {
            snprintf(b, sizeof(b), "      DROPPED: %.88s", dropped_lines[i]);
            print(b);
        }
        print("      This build is behind Provincia's ai_log_patterns.");
    }
    if (kPatternCount != REAL_SAMPLE_COUNT) {
        snprintf(b, sizeof(b), "      note: %d patterns vs %d samples; re-harvest the fixture.", kPatternCount, REAL_SAMPLE_COUNT);
        print(b);
    }
    return ok ? 0 : 1;
}

#undef CRAI_NQ
#undef CRAI_DG
#undef CRAI_SD
#undef CRAI_WD
#undef CRAI_NS
#undef CRAI_NDQ
#undef CRAI_NPR
#undef CRAI_TABS

}  // namespace crai

#endif  // CR_AILOG_INC
