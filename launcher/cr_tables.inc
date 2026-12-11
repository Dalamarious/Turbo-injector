// GENERATED from the RIS Crash Reporter's crash_reporter.py (v0.1.75) by gen_tables.py - do not edit by hand.
// KNOWN_FAULT_SIGNATURES: match kind 0 = literal + not followed by a hex digit; 1/2 = the two match_re entries (crashreport.inc).
namespace crt {
struct Variant { const char* when; const char* scope; const char* action; const char* label; const char* detail; };
struct Sig { const char* match; int kind; const char* scope; const char* action; const char* label; const char* detail; const Variant* var; int nvar; };
static const Variant VAR6[] = {
    {"event_string", "mod", "mod data: add the named event's <EVENT>_TITLE and <EVENT>_BODY keys to text/historic_events.txt (the event name is on the 'historic event text missing' line), or stop scheduling it in descr_events.txt", "a scheduled historic event has no title/body text (mod data)", "The engine fired a historic event whose title/body string is missing and crashed copying the null string. Seen 2026-10-07: 3 of 3 dumps at turn 840 on earthquake_in_iberia, whose text a 2026-06-19 clean-up had removed while descr_events still scheduled it (restored 2026-10-08). Cross-check every descr_events name against historic_events keys"},
    {"zero_pos", "engine", "nothing to fix mod-side - an engine fault (null strings on a character it could not place); report upstream to Feral if it recurs", "the (0,0)-character card CTD (engine)", "8 sessions, 3 testers up to v7.18 (measured 2026-08-31 over 450 sessions); 0 dumps in the v7.20 beta (2026-10-01). The engine creates a coming-of-age character at (0,0) when no tile beside the leader or any settlement of its faction is free, and retries every turn - mainly the hording Parni. Rendering such a character's card crashed here (a null string copy). This session logged (0,0) placements and no missing event text"},
};
static const Sig SIGS[] = {
    {"+0x266FD3", 0, "engine", "an engine fault (UI texture atlas). Mod-side mitigation: keep the UI image working set small. Worth reporting upstream to Feral", "the UI texture-atlas crash (engine) - the most common crash in RIS telemetry", "Engine use-after-free: when the UI texture atlas needs another page, the engine copies its pages and frees the old pages' sub-regions while the copies still point at them; the next UI image cached there crashes. Root-caused 2026-10-01 from 11 v7.20 dumps (4 testers, identical stacks). Mod-side lever: fewer/smaller images on the shared atlas - v7.21 shipped the faction logos at 256 px (7 -> 6 atlas pages at campaign start) and the rate fell from 11 dumps in 132 v7.20 sessions to 1 in 48 v7.21 sessions (small sample). Feral-side fix: clear the moved page's child pointers before destroying the old page, or reserve pages up front. Not caused by mod data files; no save needed to explain it.", nullptr, 0},
    {"+0x128D0", 0, "unknown", "assert-free failure class; a save plus a repro path is what would move it", "second-commonest crash address, and a different failure class", "6 of 54 parsed minidumps (11%), two testers. Distinctive for what is absent: 0% carry !m_current_image, the unit-enum asserts, m_locomotive->tile_path, uni_char_string or a descr_formations_ai script error, against 19-44% among crashes at other addresses. This is not the formation-token family and looking for asserts here is the wrong search. Small sample (n=6) - treat the absence as a lead, not a conclusion.", nullptr, 0},
    {"+0x868C71", 0, "mod", "mod data: the flood event's min_scale must be 2 or more in descr_disasters.txt (and any flood in descr_events.txt). RIS fixed it 2026-10-08; it ships with the next Workshop upload", "the scale-1 flood divide-by-zero (mod data)", "5 of 54 parsed minidumps (9%), two testers, INT_DIVIDE_BY_ZERO, assert-free. Decoded 2026-10-06: a flood of scale 0/1 sets the strat-map weather splash pool to 0 for the rest of the session, and the next weather splash divides by it. RIS had the random flood at min_scale 1 (vanilla 2); fixed in data 2026-10-08. A dump here on a build made after that fix means another flood of scale 0/1 - check descr_disasters and descr_events first.", nullptr, 0},
    {"+0x960260", 0, "local", "tester-side first: disable the Steam overlay and update the graphics driver. Not worth mod-side work until a second machine reproduces it", "seen on ONE tester's machine only", "15 sessions, 1 tester, 1 GPU (Quadro P2200) out of 450 measured sessions - no second machine has ever produced it, and the Steam overlay (gameoverlayrenderer64.dll) is injected in every one. Machine-side until proven otherwise. If a second tester on a different card ever lands here, this entry is wrong and must be rescoped.", nullptr, 0},
    {"+0x1332194", 0, "unknown", "not decoded; seen on 3 machines - the save from just before the crash and what was on screen would move it", "crash address seen on 3 machines, not decoded", "First 7 dumps (v7.17/v7.18, 2026-09-04 .. 09-17) were 1 tester on 1 GPU (RTX 3080 Laptop) and were called machine-side. RIS 0.7.0 (20-21 Nov 2026) added 2 more testers on different cards (RTX 4070 Ti; GTX 1080 Ti / RX 6900 XT), so it is not one machine. Both new dumps read address 0x8 (a missing object) under the same callers. Sessions carried few asserts; an assert-led triage finds nothing here.", nullptr, 0},
    {"+0x807A3A", 1, "engine", "engine limit of 500 campaign-map models: update RR Turbo to the newest build and set culture_growth_rates=off in rtwturbo.ini", "more than 500 campaign-map models - the engine's hard limit", "The campaign/save load crashed adding strat model 501 (the engine holds at most 500). RIS's full faction-flag set needs RR Turbo's model_cap to load. Every dump here (21 Nov 2026: 14 from 6 players) had model_cap NOT armed: Turbo 1.0.0.25 missed loads on a worker thread (fixed in 1.0.0.26), and on 1.0.0.26 culture_growth_rates=on took the breakpoint model_cap needs (fixed in 1.1). The rrturbo log says 'model cap: no free breakpoint - off' in that case.", nullptr, 0},
    {"+0x190C65F", 0, "unknown", "read the log's last lines: \"Couldn't find title string for historic event\" = a missing event text (mod-side); (0,0) heir lines = the engine's character card fault", "null-string CTD with two known causes (missing event text, or a (0,0) character card)", "Two decoded causes share this address. (1) A historic event with no title/body text: 3 of 3 dumps on 2026-10-07 followed \"Couldn't find title string for historic event 'earthquake_in_iberia'\" (text removed 2026-06-19, restored 2026-10-08). (2) The card of a coming-of-age character the engine placed at (0,0): 8 sessions, 3 testers up to v7.18; 0 dumps in the v7.20 beta. This log names neither, so the address alone does not say which.", VAR6, 2},
    {"+0x19103xx/+0x19104xx", 2, "engine", "engine limit (a 16-bit string share count wraps): save and restart every ~2 h. Nothing to fix mod-side", "string-pool overrun after the 16-bit string-refcount wrap (engine limit)", "Decoded 2026-10-08: the engine's string-pool compactor overruns once a string's 16-bit sharing count wraps past 65535 (the sharing_count assert). 17 dumps from 9 testers at 0x19103xx/0x19104xx, 15 of 17 sessions with the assert, sessions 53-307 min. AI-only fast runs reach it sooner. No data-side fix was found; an RR Turbo option (string_guard) that splits heavily shared strings is in local testing, its long-run behaviour not yet confirmed.", nullptr, 0},
    {"+0x190BC7E", 0, "engine", "engine limit (a 16-bit string share count wraps): save and restart every ~2 h. Nothing to fix mod-side", "null string copy after the 16-bit string-refcount wrap (engine limit)", "Same family as +0x19103xx/+0x19104xx: after a string's 16-bit sharing count wraps, live strings point into reused pool space (garbled character names appear in the log first) and a copy then reads a null source. 3 dumps from 3 testers, all with the sharing_count assert.", nullptr, 0},
    {"+0x151213", 0, "engine", "engine fault (a dead re_emergent horde keeps its horde flag without an AI). Mod-side lever: no re_emergent on horde factions", "a dead re_emergent horde faction read by a horde's AI (engine)", "Decoded 2026-10-09 from one dump (local Four Romans AI test, turn 54, in the Parni's turn): the horde AI reads the AI object of every faction flagged as a horde, without a null check, and a re_emergent horde that had died (turn 36) kept the flag after its AI was gone. Data lever: drop re_emergent from horde factions. n=1, not yet confirmed live.", nullptr, 0},
    {"+0x1D6DC5", 0, "engine", "nothing to fix mod-side - the info panel drew a unit that no longer existed; report upstream to Feral if it recurs", "info panel drew a stale army/character's faction icon (engine)", "Decoded 2026-10-09 from one dump (local Four Romans AI turn): the hover/selection info panel refreshed for an army or character that was gone after the AI turn and looked up a garbage faction index with no range check. Not a data defect (map.rwm creator ids checked: 0 differ). n=1.", nullptr, 0},
    {"+0x68E566", 0, "mod", "mod data: every culture in descr_cultures.txt needs its own `banner <culture>` block in descr_banners.txt (copy the parent culture's)", "a culture without a banner block in descr_banners.txt (mod data)", "Decoded 2026-10-08 in the RIS team's own testing: custom battles crash ~10 s after Start Battle when a culture has no `banner` block in descr_banners.txt (the banner renderer indexes per culture with no bounds check). Campaigns keep working, so it shows up in custom battles first. Fixed in RIS data 2026-10-08.", nullptr, 0},
    {"+0x19C5F0C", 0, "mod", "mod data: every re_emergent faction needs an \"emergence\" -> \"settlement units\" list in descr_sm_factions.txt", "a re-emerging faction with no emergence unit list (mod data)", "Decoded 2026-10-05 in the RIS team's own testing: when a faction re-emerges without an emergence settlement-units list, the engine pushes every unit it may own into a fixed 256-entry stack array and overruns it on end turn (STACK_BUFFER_OVERRUN). RIS 'ownership all' alone is 459 units.", nullptr, 0},
};
static const int NSIGS = 13;
struct Risk { const char* needle; int score; const char* note; };
static const Risk ASSERT_RISK[] = {
    {"unit_class != UCL_NUM_CLASSES", 11, "unit type/category enum - tracks descr_formations_ai unit_type tokens"},
    {"m_class != UCL_NUM_CLASSES", 8, "unit type/category enum - same family as the above"},
    {"flee_dx", 9, "rout vector out of range during a battle"},
    {"m_locomotive->tile_path.count()", 7, "empty movement path"},
    {"m_garrison_residence", 7, "garrison with no residence"},
    {"num_frontiers ==", 5, "region frontier count mismatch"},
    {"byte <= buffer_end - buffer_start", 5, "buffer overrun"},
    {"m_status == TEX_MANAGER_DISPLAY_OPEN", -49, "very common; sessions usually survive it"},
    {"index < this->uni_char_string->length", -44, "string ref-count overflow; engine limit, usually survived"},
    {"length_squared > 0", -28, "very common; sessions usually survive it"},
    {"path_handle == -1", -25, "common in battles; usually survived"},
};
struct Cat { const char* key; const char* needle; int rx; };   // rx: 0 none, else a hand matcher id
static const Cat KNOWN_NOISE[] = {
    {"trait", "mismatch between attribute list", 1},
    {"zero_pos", "coming of age character", 2},
    {"zero_pos", "at (0,0)", 3},
    {"zero_pos", "STRATEGY_MAP_POSITION(0,0)", 0},
    {"portrait", "Using a random valid variation instead", 0},
    {"bodyguard", "clamping the number of soldiers in this unit", 0},
    {"toggle", "is undefined! Will default to true!", 0},
    {"cas_chunk", "has invalid chunk!", 0},
    {"ground_rock2", "ground_types/ground_rock2.tga", 0},
    {"font_loop", "Couldn't find a specified font", 0},
    {"font_loop", "Make sure that the descr_font_db.txt contains all valid fonts", 0},
    {"font_loop", "This will crash", 0},
};
struct Label { const char* key; const char* label; };
static const Label KNOWN_NOISE_LABEL[] = {
    {"trait", "trait-display mismatch"},
    {"zero_pos", "(0,0) heir placements"},
    {"portrait", "portrait hair variant"},
    {"bodyguard", "bodyguard size cap"},
    {"toggle", "undefined toggle -> true"},
    {"cas_chunk", "CAS invalid chunk"},
    {"ground_rock2", "base-game ground_rock2.tga"},
    {"font_loop", "RR Turbo 1.0 font lookup (fixed in Turbo 1.1)"},
};
static const Cat ENGINE_FAILURES[] = {
    {"streaming_texture", "Failed to load streaming texture", 0},
    {"unknown_model", "Unknown model", 0},
    {"unit_info_image", "Unit info image", 4},
    {"building_image", "image missing for culture", 0},
    {"captain_art", "Couldn't find captains", 0},
    {"sprite_request", "could not handle sprite render request", 0},
    {"unit_type_string", "Missing unit type string", 0},
    {"long_path", "too many tiles in this path", 0},
    {"region_load", "Error loading region", 0},
    {"event_string", "string for historic event", 0},
};
static const Label ENGINE_FAILURE_LABEL[] = {
    {"streaming_texture", "streaming texture failed"},
    {"unknown_model", "unknown model"},
    {"unit_info_image", "unit info image missing"},
    {"building_image", "building image missing"},
    {"captain_art", "captain card/portrait missing"},
    {"sprite_request", "sprite render request failed"},
    {"unit_type_string", "unit type string missing"},
    {"long_path", "path too long (tiles)"},
    {"region_load", "region load error"},
    {"event_string", "historic event text missing"},
};
static const char* const LONG_SESSION_NOTE = "  \342\232\240 3h+ session \342\200\224 save & restart every ~2 h to avoid the engine's string-refcount CTD";
}  // namespace crt
