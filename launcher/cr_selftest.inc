// cr_selftest.inc - the native crash reporter's selftest: a port of selftest() in RIS-CrashReporter crash_reporter.py
// v0.1.75 (same inputs, same expected values). Run with "RRTurbo.exe --crash-report-selftest"; prints one line per vector,
// "selftest: N passed, M failed" last, returns 0 only if everything passed. No network, no game, no webhook post: the
// file-based vectors use a folder under %TEMP% that is deleted afterwards.
// Left out on purpose (the native port dropped the feature, or the vector only tests Python itself): frozen/PyInstaller
// banner, ai_log_patterns importable (the filter is built in), the lzma/zipfile/ctypes/urllib.request module imports,
// the "title-parse from page" regex check (workshop_page_title needs the network), the Python-only auto-update/download,
// console/ANSI/window-icon, interactive name prompt and launch_game vectors (the Python selftest has none of those).
// Included after crashreport.inc into RRTurbo.cpp.
#pragma once

namespace crr {
namespace st {

static int g_pass = 0, g_fail = 0;

static void out(const std::string& s) {
    fflush(stdout);
    std::string l = s + "\n";
    DWORD w = 0;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, l.data(), DWORD(l.size()), &w, nullptr);
}
static void out_c(const char* s) { out(s); }

static void chk(const char* label, bool good, const std::string& detail = std::string()) {
    if (good) { g_pass++; out(fmt("  %-26s ok", label)); }
    else { g_fail++; out(fmt("  %-26s FAIL %s", label, detail.c_str())); }
}

// ---- temp folder under %TEMP%, deleted by the destructor
static void rm_tree(const std::wstring& d) {
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = f.cFileName;
            if (n == L"." || n == L"..") continue;
            std::wstring p = d + L"\\" + n;
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) rm_tree(p);
            else { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(p.c_str()); }
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(d.c_str());
}
static void mkdirs(const std::wstring& d) {
    if (d.empty() || is_dir(d)) return;
    size_t s = d.find_last_of(L"\\/");
    if (s != std::wstring::npos && s > 2) mkdirs(d.substr(0, s));
    CreateDirectoryW(d.c_str(), nullptr);
}
struct Tmp {
    std::wstring dir;
    Tmp() {
        static int n = 0;
        wchar_t t[MAX_PATH];
        DWORD l = GetTempPathW(MAX_PATH, t);
        std::wstring base(t, l);
        while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
        dir = base + L"\\crr_selftest_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount()) + L"_" +
              std::to_wstring(n++);
        mkdirs(dir);
    }
    ~Tmp() { if (dir.size() > 20) rm_tree(dir); }
    std::wstring p(const std::wstring& rel) const { return dir + L"\\" + rel; }
};
static bool wbytes(const std::wstring& path, const std::string& d) { mkdirs(parent(path)); return write_file(path, d); }
// Path.write_text on Windows: every "\n" becomes "\r\n"
static bool wtext(const std::wstring& path, const std::string& t) { return wbytes(path, replace_all(t, "\n", "\r\n")); }

static double local_ts(int y, int mo, int d, int h, int mi, int s) {
    tm t{};
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; t.tm_sec = s; t.tm_isdst = -1;
    return (double)_mktime64(&t);
}
static std::string cstr(const char* s) { return s ? s : "(none)"; }
static bool same(const char* a, const char* b) { return (!a && !b) || (a && b && !strcmp(a, b)); }
static bool vin(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
static std::string vjoin(const std::vector<std::string>& v) { return "[" + join(v, " | ") + "]"; }

static std::string H(int n) {   // the virtual player test's battle header line
    return fmt("    0.0  === battle %d, 2026-11-03 18:0%d (counter_charge_delay 0, counter_charge_busy on) ===\r\n", n, n);
}
static const char* const TK = "   42.1  vp alliance 1 taken at battle tick 1 (its AI object alliance +0x90 hidden)\r\n";
static const char* const OV = "  952.3  vp battle over (phase 6): the AI object was hidden in 9980 battle updates\r\n";
static const char* const LN = "   43.1  vp t=1 order roman general#12 move walk prio 40\r\n";

static const char* const S4 = "(year > date.year) || ((year == date.year) && (!(season == SE_SUMMER && date.season == SE_WINTER))) Failed";

}  // namespace st

static int selftest() {
    using namespace st;
    out(std::string(APP_NAME) + " v" + APP_VERSION + " (native selftest)");

    // ---- the AI-log filter (cr_ailog.inc has its own selftest, the Python 'ai_log_patterns' block)
    chk("ai_log filter (crai)", crai::selftest(out_c) == 0);

    // ---- assert-risk ranking: a rare high-risk assert above a very loud benign one
    {
        Counter m;
        m.add("length_squared > 0", 14314);
        m.add("unit_class != UCL_NUM_CLASSES || unit_category != UC_NUM_CATEGORIES", 14);
        std::vector<std::string> r = rank_asserts(m, 2);
        bool ok = r.size() >= 2 && has(r[0], "unit_class") && has(r[0], "HIGH-RISK") && has(r[1], "length_squared");
        chk("assert-risk ranking", ok, "(loud benign assert outranked a high-risk one)");
    }
    // ---- known fault signature: the dominant address recognised, an unknown one not
    {
        std::set<std::string> none;
        std::string hit = known_fault_note("ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0x266FD3", none);
        std::string miss = known_fault_note("ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0xDEADBEEF", none);
        chk("known fault signature", !hit.empty() && miss.empty(), "(matcher too broad or not matching)");
    }
    // ---- 4TPY season assert
    {
        bool hit = is_4tpy_season_assert(S4), miss = is_4tpy_season_assert("season == SE_SUMMER Failed");
        chk("4TPY season assert", hit && !miss, "(matcher too broad or not matching)");
    }
    // ---- v0.1.69/75: unstable after a clean exit, decide_status
    {
        Counter quiet, risky, storm, survived;
        quiet.add("!m_current_image || image == m_current_image Failed", 7);
        quiet.add(S4, 3);
        quiet.add("obj != m_objects[n] Failed", 1);
        quiet.add("record.m_card_path.is_valid() Failed", 1);
        quiet.add("m_estimated_in Failed", 1);
        risky.add("unit_class != UCL_NUM_CLASSES || unit_category Failed", 1);
        storm.add("some_unknown_assert Failed", UNSTABLE_ASSERT_STORM);
        survived.add("length_squared > 0 Failed", 50000);
        survived.add(S4, 5000);
        Counter empty;
        bool ok = !unstable_after_clean_exit(quiet, 0, 0) && unstable_after_clean_exit(risky, 0, 0) &&
                  unstable_after_clean_exit(storm, 0, 0) && !unstable_after_clean_exit(survived, 0, 0) &&
                  unstable_after_clean_exit(empty, 5, 0) && unstable_after_clean_exit(empty, 0, 1) &&
                  decide_status(false, "clean", true, false, false, 0) == "clean" &&
                  decide_status(false, "clean", true, false, false, 1) == "unstable" &&
                  decide_status(false, "clean", true, false, false, -1) == "unstable" &&
                  decide_status(false, "crash", true, false, false, 0) == "crash";
        chk("unstable after clean exit", ok);
    }
    // ---- v0.1.75: binary crash verdict
    {
        Tmp t;
        wtext(t.p(L"q.txt"), "x\nlibs called display_close().\nsprites_close().....sprites_close()\nTHREAD HWM: 0\n");
        wtext(t.p(L"g.txt"), "x\nSolon(1b0) has gained a new trait(Exheir)\n");
        std::string vq = classify_shutdown(t.p(L"q.txt"), 60.0).verdict, vg = classify_shutdown(t.p(L"g.txt"), 60.0).verdict;
        bool labels = true;
        for (const char* s : {"clean", "unstable", "nolog", "savemap"}) {
            std::string l = replace_all(session_status_label(s), "*", "");
            labels = labels && l.substr(0, l.find(" (")) == "clean exit" && has(session_status_label(s), "NO CRASH");
        }
        std::string cl = replace_all(session_status_label("crash", "x"), "*", "");
        bool ok = vq == "clean" && vg == "crash" && decide_status(false, vq, true, false, false, -1) == "unstable" &&
                  decide_status(false, "clean", false, false, false, -1) == "clean" && labels && cl.substr(0, cl.find(" (")) == "CRASH";
        chk("binary crash verdict", ok, "vq=" + vq + " vg=" + vg);
    }
    // ---- trait-display noise filter
    {
        bool a = is_known_noise_line("Current Trait: Autumn mismatch between attribute list and listed effects");
        bool b = is_known_noise_line("  Current Trait:  In Shape mismatch between attribute list and listed effects ");
        bool c = is_known_noise_line("Current Trait: Autumn gained by Marcus");
        bool d = is_known_noise_line("some other mismatch between attribute list and listed effects");
        chk("trait-noise filter", a && b && !c && !d, "(matcher too broad or not matching)");
    }
    // ---- header mod identity
    {
        using V = std::vector<std::string>;
        bool ok = crenv::header_mod_name("", V{"4 Romans RIS", "[PublicBETA] RIS 0.7.0 v7.14"}) == "4 Romans RIS on [PublicBETA] RIS 0.7.0 v7.14" &&
                  crenv::header_mod_name("", V{"[PublicBETA] RIS 0.7.0 v7.14"}) == "[PublicBETA] RIS 0.7.0 v7.14" &&
                  crenv::header_mod_name("", V{"[PublicBETA] RIS 0.7.0 v7.13", "[PublicBETA] RIS 0.7.0 v7.13"}) == "[PublicBETA] RIS 0.7.0 v7.13" &&
                  crenv::header_mod_name("My Custom Name", V{"4 Romans RIS", "base"}) == "My Custom Name" &&
                  crenv::header_mod_name("", V{}) == "(unspecified mod)";
        chk("header mod identity", ok, "(submod header lost the base mod version)");
    }
    // ---- long-session mark
    chk("long-session mark",
        !long_session_note(LONG_SESSION_MIN).empty() && long_session_note(LONG_SESSION_MIN - 0.1).empty() &&
            long_session_note(0).empty() && has(crt::LONG_SESSION_NOTE, "3h+ session"),
        "(threshold moved or the telemetry token was dropped)");
    // ---- known-noise categories (v0.1.59)
    {
        struct C { const char* line; const char* want; };
        const C cases[] = {
            {"Could not find a suitable place for coming of age character Tiridates(parni)", "zero_pos"},
            {"character Erromon (named character at (0,0)) has no religion, assigning them the "
             "same religion as their faction leader (celtic)", "zero_pos"},
            {"smp_2 != STRATEGY_MAP_POSITION(0,0) Failed", "zero_pos"},
            {"Current Trait: Autumn mismatch between attribute list and listed effects", "trait"},
            {"character Philon (named character of acragas) has a portrait (greek young rogue "
             "portrait 007.tga) that specifies hair style index 0 that doesn't exist in the "
             "model. Using a random valid variation instead.", "portrait"},
            {"clamping the number of soldiers in this unit from 75 to 60", "bodyguard"},
            {"Toggle: \"reorder_unit_group\" is undefined! Will default to true!", "toggle"},
            {"CAS file data/models_strat/symbol_rome.cas has invalid chunk!", "cas_chunk"},
            {"PHYSICAL_GRID failed to open file 'data/models_landscape/ground_types/ground_rock2.tga'", "ground_rock2"},
            {"character Barzapharnes(parni) has come of age", nullptr},
            {"character Gaius Julius (named character at (145,233)) has no religion", nullptr},
            {"PHYSICAL_GRID failed to open file 'data/models_landscape/ground_types/grass9.tga'", nullptr},
            {"Current Trait: Autumn gained by Marcus", nullptr},
        };
        std::vector<std::string> bad;
        for (auto& c : cases) if (!same(known_noise_category(c.line), c.want)) bad.push_back(std::string(c.line).substr(0, 50));
        std::string coa, snd;
        bool m = coa_fail(cases[0].line, &coa);
        bool s = cr::sound_raw("Could not load raw file data/sounds/music/Vlad_Kuryluk_Campaign_Greek_6.opus", snd);
        bool subset = true;
        for (auto& k : crt::KNOWN_NOISE) {
            bool f = false;
            for (auto& l : crt::KNOWN_NOISE_LABEL) if (!strcmp(l.key, k.key)) f = true;
            subset = subset && f;
        }
        bool ok = bad.empty() && m && coa == "Tiridates(parni)" && s && snd == "data/sounds/music/Vlad_Kuryluk_Campaign_Greek_6.opus" && subset;
        chk("known-noise categories", ok, vjoin(bad));
    }
    // ---- noise routing through LogTail
    {
        Tmp t;
        wtext(t.p(L"message_log.txt"),
              "Could not find a suitable place for coming of age character Tiridates(parni)\n"
              "Could not find a suitable place for coming of age character Tiridates(parni)\n"
              "PHYSICAL_GRID failed to open file 'data/models_landscape/ground_types/ground_rock2.tga'\n"
              "smp_2 != STRATEGY_MAP_POSITION(0,0) Failed\n"
              "Conflict Type(FailedAmbush)\n"
              "Could not load raw file data/sounds/music/Vlad_Kuryluk_Campaign_Greek_6.opus\n"
              "could not find named geometry for model fake_model\n");
        LogTail lt(t.p(L"message_log.txt"));
        lt.poll();
        bool ok = lt.noise_counts.get("zero_pos") == 3 && lt.noise_counts.get("ground_rock2") == 1 &&
                  lt.coa_failures.get("Tiridates(parni)") == 2 && lt.asserts.empty() && lt.sound_raw.order.size() == 1 &&
                  lt.sound_raw.order[0] == "data/sounds/music/Vlad_Kuryluk_Campaign_Greek_6.opus" && lt.error_count == 1 &&
                  lt.asset_fails.size() == 1 && has(lt.asset_fails.order[0], "fake_model");
        chk("noise routing (LogTail)", ok, fmt("err=%lld assets=%u", lt.error_count, unsigned(lt.asset_fails.size())));
    }
    // ---- v0.1.61: setup/machine verdicts
    {
        Tmp t;
        wtext(t.p(L"message_log.txt"), "Installed Mods: 5\nActive Mods:\n4 Romans RIS\nMods Enabled: 1\n\n"
                                       "000 triggers tested by event FailedToEndTurn\nms_instance Failed\n");
        LogTail lt(t.p(L"message_log.txt"));
        lt.poll();
        std::vector<std::string> run = crenv::detect_running_mods(t.p(L"message_log.txt"));
        std::string vf, vf2;
        bool has_vf = vanilla_fallback(
            "Error in descr file ./data/descr_sm_factions.txt, line 91::38: \"Could not find "
            "faction name 'ROMANS_BRUTII' in expanded string table\"", vf);
        bool has_vf2 = vanilla_fallback(
            "Error in descr file Q:/Feral/Steam/Workshop/3535851864/data/descr_sm_factions.txt, "
            "line 91::38: \"Could not find faction name 'X' in expanded string table\"", vf2);
        SetupIssue si;
        si.on = true; si.headline = "a submod ran WITHOUT its base mod"; si.action = "enable RIS";
        std::vector<ScriptLoc> locs{ScriptLoc{"./data/descr_sm_factions.txt", 91, false, ""}};
        std::vector<std::string> tri = triage_block("crash", {"ACCESS_VIOLATION in VCRUNTIME140.dll+0x1E770"}, {}, false, locs, {}, true,
                                                    si, {}, -1);
        bool ok = lt.asserts.order == std::vector<std::string>{"ms_instance Failed"} && run == std::vector<std::string>{"4 Romans RIS"} &&
                  has_vf && vf == "descr_sm_factions.txt" && !has_vf2 && !tri.empty() && starts(tri[0], "Triage: **LOCAL**");
        chk("setup/machine verdicts", ok, vjoin(lt.asserts.order) + " " + vjoin(run) + " " + (tri.empty() ? "" : tri[0]));
    }
    // ---- resolution failure (Grimel's "Failed x14")
    {
        std::string what, token, w2, t2;
        bool rf = parse_resolution_failure("Failed to find either a unit class or unit category. Provided: 'pilum_infantry'", what, token);
        bool rf2 = parse_resolution_failure("unit_class != UCL_NUM_CLASSES Failed", w2, t2);   // is_resolution_failure
        std::string real = assert_expr("unit_class != UCL_NUM_CLASSES || unit_category != UC_NUM_CATEGORIES Failed");
        bool ok = rf && token == "pilum_infantry" && !rf2 && !real.empty() && starts(strip(real), "unit_class");
        chk("resolution failure", ok, "(token not recovered, or an assert misfiled)");
    }
    // ---- dump dating (v0.1.42)
    {
        const std::wstring xml = L"2026-07-27_00-52-09_FeralCrashDump 5f3029a342217d7.xml";
        const std::wstring dmp = L"FeralCrashDump 5f3029a342217d7.dmp";
        const std::wstring lone = L"FeralCrashDump 9ba604701f2c33ec.dmp";
        double t = 0, td = 0, tl = 0, old = 0;
        bool a = crdump::dump_crash_time(xml, {}, t);
        bool b = crdump::dump_crash_time(dmp, {xml, dmp}, td);
        bool c = crdump::dump_crash_time(lone, {xml, lone}, tl);
        bool d = crdump::dump_crash_time(L"2026-07-26_19-59-53_FeralCrashDump 71c1837e41dc4df8.xml", {}, old);
        double want = local_ts(2026, 7, 27, 0, 52, 9), start = local_ts(2026, 7, 27, 0, 54, 0);
        bool ok = a && t == want && b && td == want && !c && !(t < start - 300) && d && old < start - 300;
        chk("dump crash-time dating", ok, "(dump would be pinned on the wrong session)");
    }
    // ---- on-disk token verification (v0.1.46)
    {
        Tmp t;
        std::wstring mf = t.p(L"3535851864\\data\\descr_formations_ai.txt");
        wtext(mf, ";\t\t\t\t\t\tpilum_infantry\n\tunit_type\theavy_pilum_infantry 2.0\n\tunit_type\tbare_token_here 1.0\n");
        const std::string ep = "q:/feral/steam/workshop/3535851864/data/descr_formations_ai.txt";
        std::vector<std::wstring> roots{t.dir};
        std::string d1, d2, d3, d4;
        std::string vs = crenv::check_token_on_disk("pilum_infantry", ep, 2, d1, &roots);
        std::string vc = crenv::check_token_on_disk("bare_token_here", ep, 3, d2, &roots);
        std::string ve = crenv::check_token_on_disk("bare_token_here", ep, 1, d3, &roots);
        std::string vn = crenv::check_token_on_disk("x", "q:/feral/steam/workshop/999/data/nope.txt", 1, d4, &roots);
        chk("on-disk token verify", vs == "stale" && vc == "confirmed" && ve == "elsewhere" && vn.empty(),
            "(got " + vs + "/" + vc + "/" + ve + "/" + vn + ")");
    }

    // ---- version-freshness helpers (v0.1.53), pure parts
    {
        Tmp t;
        const std::string ws = R"X(Mod D:\SteamLibrary\steamapps\workshop\content\885970\3535851864 (3535851864, , [PublicBETA] RIS 0.7.0 v7.14.b, Public beta) enabled, load order: 0)X";
        const std::string mm = R"X(Mod C:\Users\x\AppData\Local\Feral Interactive\Total War ROME REMASTERED\Mods\My Mods\RIS (my-mod4, , [OPEN BETA] RTR: Imperium Surrectum 0.7.0, Open beta) enabled, load order: 0)X";
        wtext(t.p(L"mod_loading.txt"), ws + "\n" + mm + "\n");
        auto items = crenv::detect_workshop_items(t.dir);
        chk("workshop id from path",
            items.size() == 1 && items[0].first == "3535851864" && items[0].second == "[PublicBETA] RIS 0.7.0 v7.14.b");
        chk("version token (suffix)", crenv::mod_version_token("[PublicBETA] RIS 0.7.0 v7.14.b") == "v7.14.b");
        chk("version token (plain)", crenv::mod_version_token("[PublicBETA] RIS 0.7.0 v7.15") == "v7.15");
        chk("version ignores 0.7.0", crenv::mod_version_token("4 Romans RIS 0.7.0").empty());
        chk("version none if absent", crenv::mod_version_token("4 Romans RIS").empty());
        chk("stale != latest", std::string("v7.14.b") != std::string("v7.15"));
    }
    // ---- webhook: never a retired one, blank config = the default
    {
        std::string def = default_webhook();
        chk("default not retired", !is_retired_webhook(def));
        // a launcher without its crchannel.dll (built from source, or a loose test folder) has no built-in channel
        if (def.empty()) wprintf(L"  (no built-in channel: crchannel.dll missing or this is not the official launcher)\n");
        else chk("default is a webhook URL", !webhook_id(def).empty());
        SecureZeroMemory(&def[0], def.size());
        chk("retired id recognised", is_retired_webhook("https://discord.com/api/webhooks/1509586141605531688/anytokenatall"));
        chk("live id not flagged", !is_retired_webhook("https://discord.com/api/webhooks/1234567890123456789/tok"));
        Tmp t;
        const std::wstring keep = g_dir;
        g_dir = t.dir;
        wtext(cfg_path(), "[reporter]\nwebhook_url=\n");
        std::string r1, r2;
        std::string blank = resolve_webhook(r1);
        bool blank_default = blank == default_webhook();
        wtext(cfg_path(), "[reporter]\nwebhook_url=none\n");
        std::string off = resolve_webhook(r2);
        g_dir = keep;
        SecureZeroMemory(&blank[0], blank.size());
        chk("blank config -> default", blank_default && r1 == "default" && off.empty(), "(blank ini would stop uploads)");
    }
    // ---- triage verdict (v0.1.56)
    {
        auto tri = [](const char* summary) {
            return triage_block("crash", {summary}, {}, false, {}, {}, true, SetupIssue(), {}, -1);
        };
        auto a = tri("ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0x960260");
        auto b = tri("ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0x128D0");
        auto c = tri("ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0x266FD3");
        bool ok = !a.empty() && has(a[0], "LOCAL") && !b.empty() && has(b[0], "CANNOT PIN DOWN") && !c.empty() && has(c[0], "ENGINE");
        chk("triage verdict", ok, "(verdict table missing or mis-scoped)");
    }
    // ---- allowlist merge (v0.1.63)
    {
        auto s1 = crenv::allowed_mod_substrings("RIS"), s2 = crenv::allowed_mod_substrings("RIS, My Test Mod");
        bool ok = vin(s1, "Imperium Surrectum") && std::count(s1.begin(), s1.end(), std::string("RIS")) == 1 && vin(s2, "My Test Mod") &&
                  crenv::find_unapproved_mods({"RIS_Four_Romans", "[OPEN BETA] RTR: Imperium Surrectum 0.7.0"}, s1).empty() &&
                  crenv::find_unapproved_mods({"Swagger's Blood Mod"}, s1) == std::vector<std::string>{"Swagger's Blood Mod"};
        chk("allowlist merge", ok, vjoin(s1));
    }
    // ---- engine failure counters (v0.1.63)
    {
        struct C { const char* line; const char* want; };
        const C cases[] = {
            {"Failed to load streaming texture data/characters/textures/x.tga", "streaming_texture"},
            {"Unit info image data/ui/unit_info/ingauni/arvernian_noble_cavalry_info.tga missing", "unit_info_image"},
            {"Unit info image loaded fine", nullptr},
            {R"X(Couldn't find captains card Q:\Feral\x\captain_card_romans_julii.tga)X", "captain_art"},
            {"too many tiles in this path - start(322,352):end(296,418)", "long_path"},
            {"Building preconstruction image missing for culture roman", "building_image"},
            {"between turns", nullptr},
        };
        std::vector<std::string> bad;
        for (auto& c : cases) if (!same(engine_failure_category(c.line), c.want)) bad.push_back(std::string(c.line).substr(0, 40));
        Tmp t;
        wtext(t.p(L"message_log.txt"), "too many tiles in this path - start(1,1):end(2,2)\ntoo many tiles in this path - start(3,3):end(4,4)\n"
                                       "Failed to load streaming texture data/a.tga\n");
        LogTail lt(t.p(L"message_log.txt"));
        lt.poll();
        std::string line = crenv::engine_failure_line(lt.engine_fails, lt.engine_fail_first);
        bool subset = true;
        for (auto& k : crt::ENGINE_FAILURES) {
            bool f = false;
            for (auto& l : crt::ENGINE_FAILURE_LABEL) if (!strcmp(l.key, k.key)) f = true;
            subset = subset && f;
        }
        bool ok = bad.empty() && lt.engine_fails.get("long_path") == 2 && lt.engine_fails.get("streaming_texture") == 1 &&
                  starts(line, "Engine load failures (whole log): path too long (tiles) \xC3\x97" "2") && has(line, "start(1,1)") &&
                  lt.buffer.size() == 3 && crenv::engine_failure_line(Counter(), ODict()).empty() && subset;
        chk("engine failure counters", ok, vjoin(bad) + " " + line);
    }
    // ---- third-party module filter + RR Turbo files (v0.1.63)
    {
        Tmp t;
        std::wstring rr = t.p(L"RRTurbo");
        mkdirs(rr);
        wtext(rr + L"\\rtwturbo.ini", "[rtwturbo]\n; comment\nfog_trim=on\nlog_buffer=on\ntoggle_cache=off\nai_gaps=fast\n");
        wbytes(rr + L"\\rtwturbo_dll.log", "installed fogtrim\n");
        const std::string game = R"X(C:\Program Files (x86)\Steam\steamapps\common\Total War ROME REMASTERED)X";
        const std::string rrs = u8(rr);
        std::vector<std::string> paths = {
            game + R"X(\Total War ROME REMASTERED.exe)X",
            game + R"X(\openlibm_dll.dll)X",
            game + R"X(\dxgi.dll)X",
            R"X(C:\Windows\System32\KERNEL32.DLL)X",
            R"X(C:\Windows\System32\DriverStore\FileRepository\nv\nvwgf2umx.dll)X",
            rrs + R"X(\rtwturbo.dll)X",
            R"X(C:\Program Files (x86)\Steam\gameoverlayrenderer64.dll)X",
            R"X(C:\Program Files (x86)\Steam\steamclient64.dll)X",
        };
        auto third = crenv::third_party_modules(paths, R"X(C:\Windows)X");
        auto info = crenv::rrturbo_info(paths);
        auto dev = crenv::rrturbo_info({rrs + R"X(\rtwturbo_live.dll)X"});
        auto none = crenv::rrturbo_info({paths[0]});
        std::vector<std::string> want3 = {game + R"X(\dxgi.dll)X", rrs + R"X(\rtwturbo.dll)X", R"X(C:\Program Files (x86)\Steam\gameoverlayrenderer64.dll)X"};
        std::vector<std::string> on3 = {"fog_trim", "log_buffer", "ai_gaps"};
        bool ok = third == want3 && crenv::short_module(rrs + R"X(\rtwturbo.dll)X") == "rtwturbo.dll (RRTurbo)" && info.found && info.on == on3 &&
                  !has(info.settings, "; comment") && info.log_tail == "installed fogtrim\n" && dev.found && dev.on == info.on && !none.found;
        chk("third-party DLLs/RR Turbo", ok, vjoin(third) + " " + vjoin(info.on));
    }
    // ---- mod folders from mod_loading.txt + git identity from .git files (v0.1.63)
    {
        Tmp t;
        std::wstring repo = t.p(L"repo (x86)");
        mkdirs(repo + L"\\.git\\refs\\heads");
        wtext(repo + L"\\.git\\HEAD", "ref: refs/heads/feature\n");
        wtext(repo + L"\\.git\\refs\\heads\\feature", "0123456789abcdef\n");
        std::wstring mod = repo + L"\\RIS";
        mkdirs(mod + L"\\data");
        std::string ml = "Mod " + u8(mod) + " (my-mod5, , [OPEN BETA] RTR: Imperium Surrectum 0.7.0, Open beta) enabled, load order: 7\n"
                                              "Mod manager shutting down\n";
        auto folders = crenv::mod_folders(ml);
        auto gid = crenv::git_identity(mod);
        std::wstring repo2 = t.p(L"packed");
        mkdirs(repo2 + L"\\.git");
        wtext(repo2 + L"\\.git\\HEAD", "ref: refs/heads/main\n");
        wtext(repo2 + L"\\.git\\packed-refs", "# pack-refs with: peeled\nfedcba9876543210 refs/heads/main\n");
        auto gid2 = crenv::git_identity(repo2);
        auto gnone = crenv::git_identity(t.dir);
        bool ok = folders.size() == 1 && folders[0].first == "[OPEN BETA] RTR: Imperium Surrectum 0.7.0" &&
                  crenv::path_key(folders[0].second) == crenv::path_key(mod) && gid.found && gid.has_branch && gid.branch == "feature" &&
                  gid.sha == "0123456789" && gid2.found && gid2.has_branch && gid2.branch == "main" && gid2.sha == "fedcba9876" && !gnone.found;
        chk("mod build identity", ok, fmt("%u folders, git %d/%d/%d", unsigned(folders.size()), gid.found, gid2.found, gnone.found));
    }
    // ---- GPU detection never raises, returns text labels
    {
        auto g = crenv::detect_gpus();
        bool ok = true;
        for (auto& x : g) ok = ok && !x.empty();
        chk("GPU detection", ok, join(g, "; "));
    }
    // ---- v0.1.65: the game's logging switches merge into Feral's settings. Native: RR Turbo's ensure_switches on a
    // Preferences Data file under a temp %LOCALAPPDATA% (it keeps -nm when asked for, the Python merge never touches it:
    // skip_intro is on exactly in the cases whose line already carries -nm).
    {
        Tmp t;
        wchar_t old[32768];
        DWORD oldn = GetEnvironmentVariableW(L"LOCALAPPDATA", old, 32768);
        SetEnvironmentVariableW(L"LOCALAPPDATA", t.dir.c_str());
        const std::wstring pref = t.dir + L"\\Feral Interactive\\Total War ROME REMASTERED\\Preferences Data";
        auto cfgf = [](const std::string& mid) {
            return std::string("<key name=\"HKEY_CURRENT_USER\">\r\n    <key name=\"Software\">\r\n        <key name=\"MacDoze\">\r\n"
                               "            <key name=\"Config\">\r\n                <value name=\"ClearSavesEnabled\" type=\"integer\">0</value>\r\n") +
                   mid + "            </key>\r\n        </key>\r\n    </key>\r\n</key>\r\n";
        };
        auto L = [](const char* v) { return std::string("                <value name=\"ExtraCommandLine\" type=\"string\">") + v + "</value>\r\n"; };
        auto E = [](const char* v) { return std::string("                <value name=\"ExtraCommandLineEnabled\" type=\"integer\">") + v + "</value>\r\n"; };
        const std::string all = "show_err enable_logging verbose_script_logging";
        struct SC { const char* label; std::string text, line; };
        std::vector<SC> cases = {
            {"switches: all present", cfgf(L("show_err -nm enable_logging verbose_script_logging") + E("1")),
             "show_err -nm enable_logging verbose_script_logging"},
            {"switches: tester's kept", cfgf(L("-nm  -x") + E("0")), "-nm -x " + all},
            {"switches: no on/off value", cfgf(L("show_err")), "show_err enable_logging verbose_script_logging"},
            {"switches: no line", cfgf(""), all},
            {"switches: no MacDoze", "<key name=\"HKEY_CURRENT_USER\">\r\n    <key name=\"Software\">\r\n    </key>\r\n</key>\r\n", all},
        };
        for (auto& c : cases) {
            wbytes(pref, c.text);
            bool nm = has(c.text, "-nm");
            fflush(stdout);
            ensure_switches(nm, true);
            std::string o1, o2;
            read_all(pref, o1);
            ensure_switches(nm, true);
            read_all(pref, o2);
            const std::string tag = "name=\"ExtraCommandLine\" type=\"string\">";
            size_t a = o1.find(tag), e = a == std::string::npos ? a : o1.find('<', a + tag.size());
            std::string got = a == std::string::npos || e == std::string::npos ? std::string() : o1.substr(a + tag.size(), e - a - tag.size());
            bool ok = !o1.empty() && got == c.line && o2 == o1 && has(o1, "ExtraCommandLineEnabled\" type=\"integer\">1<") && has(o1, "\r\n") &&
                      replace_all(o1, "\r\n", "").find('\n') == std::string::npos;
            chk(c.label, ok, "got '" + got + "'");
        }
        if (oldn) SetEnvironmentVariableW(L"LOCALAPPDATA", old); else SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
    }
    // ---- v0.1.70: virtual player battles cut out of battle_ai.log, vplayer read like the DLL, battle_record rows
    {
        crvp::VpLogCutter cut_;
        auto done = cut_.feed({H(1), LN, OV, H(2), TK, LN});   // 1: not the virtual player's
        auto more = cut_.feed({OV, H(3), TK, LN});             // 2 ends across two reads; 3 stays open
        done.insert(done.end(), more.begin(), more.end());
        std::vector<std::string> open;
        bool has_open = cut_.open_battle(open);
        double ts = 0;
        bool hts = crvp::vp_head_ts(H(2), ts);
        bool ok = done.size() == 1 && done[0].first == std::vector<std::string>{H(2), TK, LN, OV} && done[0].second == 2 && has_open &&
                  open == std::vector<std::string>{H(3), TK, LN} && cut_.heads == 3 && hts && ts == local_ts(2026, 11, 3, 18, 2, 0);
        chk("vp battle cut", ok);
    }
    {
        Tmp t;
        const std::wstring ini = t.p(L"rtwturbo.ini");
        const char* bodies[] = {"[rtwturbo]\nvplayer=1\n", "[rtwturbo]\n; vplayer=1\nvplayer=off\n", "[rtwturbo]\nvplayer=\n",
                                "[rtwturbo]\nvplayer=on\n", "[launcher]\nvplayer=1\n[rtwturbo]\n", "\xEF\xBB\xBF[rtwturbo]\r\nvplayer = 0\r\n"};
        std::vector<std::string> vals;   // "" = None
        for (auto b : bodies) {
            wtext(ini, b);
            std::string v;
            vals.push_back(crvp::vplayer_setting(ini, v) ? v : std::string("None"));
        }
        std::string v;
        vals.push_back(crvp::vplayer_setting(t.p(L"missing.ini"), v) ? v : std::string("None"));
        const std::wstring tsv = t.p(L"battle_record.tsv");
        wbytes(tsv, "battle\ttick\tid\n1\t0\t1\n1\t50\t1\nbattle\ttick\tid\n2\t0\t1\n2\t50\t1\n");
        double now = (double)time(nullptr);
        std::string rows = crvp::battle_record_rows(tsv, now), old = crvp::battle_record_rows(tsv, now + 3600);
        std::string rnd(60000, '\0');
        unsigned long long x = 0x9E3779B97F4A7C15ull;   // incompressible filler (os.urandom in Python)
        for (auto& c : rnd) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; c = char(x >> 24); }
        std::vector<std::string> names;
        std::string blob = crvp::vp_bundle("x", {H(1), OV}, std::string(50000, 'r'), rnd, "s", names, 30000);
        std::vector<std::string> want_vals = {"1", "None", "None", "None", "None", "0", "None"};
        bool ok = vals == want_vals && rows == "battle\ttick\tid\n2\t0\t1\n2\t50\t1\n" && old.empty() &&
                  names == std::vector<std::string>{"battle_ai_x.log", "settings.txt"} && blob.size() <= 30000;
        chk("vp settings / rows / zip", ok, vjoin(vals) + fmt(" blob=%u", unsigned(blob.size())));
    }
    {   // only RR Turbo players: without rtwturbo*.dll in the game's modules the watcher starts no thread, reads no file
        Tmp t;
        crvp::VpBattleWatcher w("", "selftest", (double)time(nullptr), t.dir);
        w.add_modules({LR"X(C:\Games\Total War ROME REMASTERED\RomeRemastered.exe)X", LR"X(C:\Windows\System32\d3d11.dll)X",
                       LR"X(C:\Games\Total War ROME REMASTERED\dxgi.dll)X"});
        w.finish();
        chk("vp needs RR Turbo loaded", !w.thread_started() && w.dirs.empty() && w.battles() == 0);
    }

    // ---- v0.1.71: the RR Turbo 1.0 font loop is noise, "This will crash" no longer counts as fatal
    {
        Tmp t;
        wtext(t.p(L"message_log.txt"), "Couldn't find a specified font\nMake sure that the descr_font_db.txt contains all valid "
                                       "fonts\nThis will crash\n");
        LogTail lt(t.p(L"message_log.txt"));
        lt.poll();
        chk("font loop = noise", lt.fatal_count == 0 && lt.error_count == 0 && lt.noise_counts.get("font_loop") == 3);
    }
    // ---- from_end: the previous session's log is skipped, a rewritten log is read from 0 (also when it is longer)
    {
        Tmp t;
        const std::wstring lp = t.p(L"message_log.txt");
        std::string o, n;
        for (int i = 0; i < 50; i++) o += "old session\nFailed to load x\n";
        for (int i = 0; i < 400; i++) n += "==== message log start ===\nnew line\n";
        wtext(lp, o);
        LogTail lt(lp, true);
        bool quiet = lt.poll().empty();
        wtext(lp, n);   // rewritten, bigger
        std::vector<std::string> nw = lt.poll();
        LogTail t2(lp, true);
        append_file(lp, "appended\n");
        std::vector<std::string> app = t2.poll();
        chk("previous-session log skip", quiet && nw.size() == 800 && nw.size() > 1 && nw[1] == "new line" && app == std::vector<std::string>{"appended"},
            fmt("quiet=%d new=%u app=%u", quiet, unsigned(nw.size()), unsigned(app.size())));
    }
    // ---- setup: Light Four Romans without RIS Light; the widened vanilla fallback
    {
        std::string id, f, vf;
        bool a = submod_parent(R"X(Error in descr file Q:\Feral\Steam\Workshop\3842546910/data/descr_sm_factions.txt, line 66::82: "Unknown model x")X", id, f);
        bool b = submod_parent(R"X(Error in descr file Q:\Feral\Steam\Workshop\3842530265/data/descr_sm_factions.txt, line 66::82: "x")X", id, f);
        bool c = vanilla_fallback("Error in descr file ./data/descr_sm_factions.txt, line 75::35: \"Index 45 is greater than the amount of defined faction logos\"", vf);
        chk("RIS setup shapes", a && !b && c);
    }
    // ---- data errors: engine message, short path, max-per-source count
    {
        const std::string l1 = R"X(Script Error in Q:\Feral\Steam\Workshop\3842535548/data/world/maps/campaign/ris_classic/descr_strat.txt, at line 10356, column 66. you have chosen an invalid tile(206, 176) for Kallimedes (athens))X";
        const std::string l2 = R"X(Script Error in Q:\Feral\Steam\Workshop\3842530265/data/world/maps/campaign/ris_light/ris_campaign_script.txt, at line 63, column 16. Couldn't open the script file Q:\Feral\Steam\Workshop\3842530265/data/world/maps/campaign/ris_light/scripts\RIS_id_script.txt)X";
        size_t n = 0;
        auto rows = crenv::collect_data_errors({{l1, l1}, {l1, l2}}, n);
        bool ok = n == 2 && rows.size() == 2 && rows[0].where == "ris_classic/descr_strat.txt:10356" &&
                  rows[0].msg == "you have chosen an invalid tile(206, 176) for Kallimedes (athens)" && rows[0].count == 2 &&
                  rows[1].msg == "Couldn't open the script file world/maps/campaign/ris_light/scripts/RIS_id_script.txt";
        chk("data errors block", ok, rows.empty() ? "" : rows[0].where + " | " + rows[0].msg + (rows.size() > 1 ? " | " + rows[1].msg : ""));
    }
    // ---- triage: a start-up data error is not the cause of a later crash; it is when the game stopped on it
    {
        std::vector<ScriptLoc> loc{ScriptLoc{"x/descr_strat.txt", 7249, false, ""}};
        auto a = triage_block("crash", {}, {}, false, loc, {}, false, SetupIssue(), {}, 0);
        auto b = triage_block("crash", {}, {}, false, loc, {}, false, SetupIssue(), {}, 1);
        auto c = triage_block("unstable", {}, {}, false, loc, {}, false, SetupIssue(), {}, 0);
        chk("data error vs crash cause",
            !a.empty() && !b.empty() && !c.empty() && has(a[0], "CANNOT PIN DOWN") && has(b[0], "MOD-SIDE") && has(c[0], "MOD-SIDE"));
    }
    // ---- RR Turbo's last_crash.txt, only from this session
    {
        Tmp t;
        wtext(t.p(L"last_crash.txt"), "when=2026-11-20 12:00\r\ncode=C0000005\r\nmodule=Total War ROME REMASTERED.exe\r\noffset=11017A9\r\n"
                                      "game_gb=7.10\r\nuptime_s=300\r\n");
        std::string s1, s2;
        ODict kv1, kv2;
        double now = (double)time(nullptr);
        bool n1 = crenv::turbo_crash_note(t.dir, now - 60, s1, kv1);
        bool n2 = crenv::turbo_crash_note(t.dir, now + 60, s2, kv2);
        chk("RR Turbo crash note", n1 && starts(s1, "ACCESS_VIOLATION in Total War ROME REMASTERED.exe+0x11017A9") && !n2, s1);
    }
    // ---- the embed stays well under Discord's 4000 even when every block is full (Python counts characters)
    {
        std::vector<crenv::DataErr> de(4);
        for (auto& d : de) { d.where = std::string(60, 'E'); d.msg = std::string(110, 'F'); d.count = 9; }
        std::string e = build_embed("**RIS Crash Reporter v0.1.71** \xE2\x9C\x85 \xE2\x80\x94 t / m", "Session: x (10.0 min)",
                                    "Status: **CRASH** (where it ended)",
                                    {"Triage: **X** - y", "  \xE2\x86\x92 z  \xE2\x86\x92 z  \xE2\x86\x92 z"},
                                    {std::string(200, 'A'), std::string(200, 'A'), std::string(200, 'A')}, std::string(300, 'B'),
                                    std::string(200, 'C'), std::vector<std::string>(4, std::string(200, 'D')), de, 40,
                                    std::vector<std::string>(3, std::string(80, 'G')),
                                    "Mods active (3, in load order): " + std::string(150, 'H'),
                                    "RR Turbo 1.1 (rtwturbo.dll, 120 modules on)", "GPU \xC2\xB7 peak 9.0 GB",
                                    "Full details: session_details file below");
        chk("embed size", cplen(e) < 3800 && has(e, "Session: x (10.0 min)") && has(e, "rtwturbo"), fmt("%u chars", unsigned(cplen(e))));
    }

    out(fmt("selftest: %d passed, %d failed", g_pass, g_fail));
    return g_fail == 0 ? 0 : 1;
}

}  // namespace crr
