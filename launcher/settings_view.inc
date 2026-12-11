// --- settings window, drawn (29 Oct 2026) -----------------------------------------------------------------------------
// Styled like Provincia's launcher (its App.css and WelcomeScreen.css): its marble texture (public/menu_marble_frame.webp, here marble.jpg, resource 2)
// darkened behind translucent rounded panels, gold #dca64a for what is on / chosen / primary, pill tabs and buttons,
// Palatino headings over a sans body, dark or light as Windows is set (AppsUseLightTheme). Everything is drawn with
// Direct2D / DirectWrite; the two text boxes (search, a value being typed) are EDIT controls on top of drawn frames.
// It opens small: the brand, PLAY and "Modder settings" (user: "the settings needs to be semi hidden under a modder
// button"); that button grows the window into the settings view, "‹ Back" shrinks it again. [launcher]
// modder_settings=off (Speedo's package, user 29 Oct 2026: "so nobody can alter the settings right now") = no button,
// PLAY only; --set / --unset refuse too (settings_cli).
// Settings view: brand + target pills (my settings / each mod) + search on top; the groups on the left (click = jump there);
// the settings in one scrolling list (key, description, a switch / choice pills / value box, ↺ when changed); a tip
// card with the hovered or selected setting; Reset / Open folder / Guide, "Show this window at start", the status,
// Save and PLAY at the bottom. Questions (unsaved changes, reset all) are cards drawn over the window.
// After PLAY the card becomes the session view (paint_session): the start's steps and the hidden crash reporter -
// watching, then the report sent; the launcher card asks for the tester's RIS Discord name when the reporter has none.
// Keys: Up/Down select, Space / Enter toggle or edit, Left/Right change a choice, Delete = shipped value, Ctrl+F search,
// Ctrl+S save, Ctrl+Tab / Ctrl+Shift+Tab next / previous target.
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <functional>
#include <cmath>
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dwmapi.lib")

namespace ui {

// ---- state of the window
enum Mark { M_NONE, M_YOURS, M_MOD, M_LOCKED, M_SET };
enum { ID_SEARCH = 102, ID_EDITOR = 111, ID_NAME = 113, T_SEARCH = 1, T_GAME, T_NOTE, T_ANIM, T_TAIL, T_SPIN, T_AUTOCLOSE,
       WM_ENDEDIT = WM_APP + 1, WM_LINE, WM_STEP, WM_LAUNCHED, WM_UPD_FOUND, WM_UPD_PROG, WM_UPD_DONE, WM_UPD_NONE, WM_RS_DONE, WM_RS_PROG, WM_RS_LATEST, WM_RIS_LATEST, WM_DOCTOR };
enum HitKind { H_NONE, H_TARGET, H_MORE, H_GROUP, H_ROW, H_TOGGLE, H_PILL, H_VALUE, H_RESET, H_BTN, H_SHOWSTART,
               H_THUMB, H_TRACK, H_MODAL, H_SEARCH, H_LIST, H_TIP, H_SLIDER };
enum { B_RESET = 1, B_FOLDER, B_GUIDE, B_SAVE, B_PLAY, B_MODDER, B_BACK, B_LOG, B_CLOSE, B_NAME, B_NEWS, B_FILES, B_UNINSTALL,
       B_NEWS_CLOSE, B_UPD_GET, B_UPD_LATER, B_UPD_NEWS, B_UPD_CHECK, B_DIAG, B_SPEEDO, B_ABOUT, B_DLSS5, B_RESHADE, B_TR_MAKE, B_TR_ADD, B_TR_SHARE };

struct Hit { D2D1_RECT_F r; int kind, idx, sub; };
struct Row { bool header; int idx; float y, h; };   // header: idx = group; else idx = setting
struct Modal {
    bool on = false;
    std::wstring title, text;
    std::vector<std::wstring> buttons;   // [0] = the gold one; the last = Esc
    std::function<void(int)> done;
    bool heart = false;                  // the About card: a big red heart and "Slava Ukraini!" under the text
    // switches like the settings' own, under the text (the ReShade card: ReShade and the RIS graphics on / off);
    // flip runs with the wanted state when one is clicked
    struct Switch { std::wstring label; bool on; std::function<void(bool)> flip; };
    std::vector<Switch> switches;
    // a grid of languages to pick from (the Make a translation card): chip_sel = the picked one, -1 = none yet
    std::vector<std::wstring> chips;
    int chip_sel = -1;
};

struct Pal {
    D2D1_COLOR_F veil, panel, raised, hover, line, text, muted, faint, gold, gold_text, gold_soft, on_gold, track, knob,
        input, bad, good, shadow, mod, mod_text;   // mod = value set by a mod you play (blue, away from gold)
    COLORREF input_rgb, text_rgb;
};

struct State {
    std::wstring dir, ini, local_ini, title, brand;
    bool speed = false, speedo = false, light = false, shot = false, test = false;   // test: --offscreen
    bool full = false;   // the settings view (Modder settings); false = the small launcher
    bool modders = true;  // [launcher] modder_settings: false = no way into the settings view
    // the session view
    bool session = false, worker = false, close_when_done = false, dry = false, show_log = false, speed_arg = false;
    bool wait_game = false, min_for_game = false;   // the session view stays up (minimised) while the game runs
    int game_misses = 0, rep_check = 0;   // T_GAME: checks in a row without the game; ticks since the session began
    struct StepState { int state = -1; std::wstring text; } steps[STEP_COUNT];
    struct LogLine { std::wstring text; bool rep; };
    std::vector<LogLine> log;
    ULONGLONG autoclose_at = 0;
    bool rep_hidden = false, rep_done = false;
    long long rep_pos = 0;
    std::string rep_part;
    int rep_phase = 0, rep_errors = 0, rep_verdict_kind = 0;
    std::wstring rep_text, rep_verdict;
    // the reporter's name, asked on the launcher card
    bool crash_on = true, rep_present = false, rep_named = false, editing_name = false;
    bool diag_asked = false;   // [launcher] diagnostics_asked: the first start's "send diagnostics?" card was answered
    // Speedo mode (RR Turbo only, [launcher] mode=speedo in rtwturbo_local.ini): PLAY starts the speed-ups-only mode
    // with Speedo's values for g_speedo_preset; speed_name = the exe's own mode (RRTurbo Speed.exe / --speed)
    bool speedo_mode = false, speed_name = false;
    std::wstring rep_name;
    HWND name_edit = nullptr;
    D2D1_RECT_F name_r{};
    // the updater (update.inc): 0 nothing, 1 offered, 2 downloading, 3 installed (restarting), 4 failed
    int upd_state = 0;
    UpdateInfo upd;
    unsigned long long upd_got = 0, upd_total = 0;
    std::wstring upd_err;
    // What's New
    bool news_on = false, news_auto = false, news_upd = false;
    int news_count = 0;
    float news_scroll = 0, news_max = 0;
    D2D1_RECT_F news_r{};
    std::vector<Target> targets;
    int target = 0;
    HWND wnd = nullptr, search = nullptr, editor = nullptr;
    int edit_idx = -1, dpi = 96;
    HFONT edit_font = nullptr, mono_font = nullptr;
    HBRUSH input_brush = nullptr;
    std::wstring note;
    bool note_bad = false, game = false, show_start = true, search_focus = false;
    int result = 0, hidden = 0;
    // list
    std::vector<Row> rows;
    float content_h = 0, scroll = 0, scroll_to = 0;
    D2D1_RECT_F list_r{}, side_r{}, value_r{};
    int sel = -1;                 // setting index
    int hover_kind = H_NONE, hover_idx = -1, hover_sub = -1;
    bool dragging = false;
    float drag_dy = 0;
    int slider_idx = -1;          // a "range" row's slider being dragged (paint_row: track rect in slider_r)
    D2D1_RECT_F slider_r{};
    std::vector<Hit> hits;
    std::vector<int> more_targets;   // targets that did not fit as pills
    Modal modal;
    std::wstring last_query;
    // drawing
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dw = nullptr;
    IWICImagingFactory* wic = nullptr;
    IWICFormatConverter* marble_src = nullptr;
    ID2D1RenderTarget* rt = nullptr;      // the window's (an ID2D1HwndRenderTarget) or a picture's
    ID2D1HwndRenderTarget* hwnd_rt = nullptr;
    ID2D1SolidColorBrush* br = nullptr;
    ID2D1BitmapBrush* marble = nullptr;
    IDWriteTextFormat *f_brand = nullptr, *f_head = nullptr, *f_side = nullptr, *f_key = nullptr, *f_body = nullptr,
                      *f_wrap = nullptr, *f_small = nullptr, *f_small_wrap = nullptr, *f_btn = nullptr, *f_pill = nullptr,
                      *f_mono = nullptr, *f_glyph = nullptr, *f_title = nullptr, *f_hero = nullptr, *f_play = nullptr,
                      *f_hero2 = nullptr, *f_mono_small = nullptr, *f_badge = nullptr, *f_body_wrap = nullptr;
    // a row grows to show its whole description: its height for (list width, shown value, ↺ shown), per setting
    struct Fit { float lw = -1; std::wstring v; bool rs = false; float h = 0; };
    std::vector<Fit> fit;
    // the tip card scrolls when the text is longer than the card
    D2D1_RECT_F tip_r{};
    int tip_idx = -2;
    float tip_scroll = 0, tip_max = 0;
    Pal p;
};
static State g;

static bool mod_mode() { return g.targets[g.target].mod; }

static std::wstring target_file() {
    const Target& t = g.targets[g.target];
    return t.mod ? t.root + L"\\rtwturbo_mod.ini" : g.ini;
}

static bool hidden_row(const Setting& s) {
    if (s.section == L"launcher" && s.key == L"window") return true;   // the "Show this window at start" switch
    if (s.section == L"launcher" && s.key == L"modder_settings") return true;   // the package's lock, not a player's
    return mod_mode() && s.player_only;
}

static std::wstring raw(const Setting& s) {   // the target file's value with the unsaved edit; shipped when it has none
    if (s.pending) return s.pend_remove ? s.shipped : s.pend;
    return s.in_file ? s.file : s.shipped;
}
static bool set_in_target(const Setting& s) { return s.pending ? !s.pend_remove : s.in_file; }

static std::wstring shown(const Setting& s, Mark* m) {
    if (mod_mode()) { *m = set_in_target(s) ? M_SET : M_NONE; return raw(s); }
    if (g.speed && s.speed_forced) { *m = M_LOCKED; return s.speed; }
    std::wstring v = raw(s);
    if (!s.mod_name.empty() && ieq(v, s.shipped)) { *m = M_MOD; return s.mod_val; }
    *m = ieq(v, s.shipped) ? M_NONE : M_YOURS;
    return v;
}
static bool editable(const Setting& s) { return mod_mode() ? !s.player_only : !(g.speed && s.speed_forced); }
static bool checked(const Setting& s) { Mark m; return s.kind == L"bool" && ieq(shown(s, &m), s.choices[0]); }
static bool changed(const Setting& s) { Mark m; shown(s, &m); return m == M_YOURS || m == M_SET; }

static int pending_count() { int n = 0; for (auto& s : g_set) n += s.pending; return n; }

static void load_target() {
    IniText f;
    f.load(target_file(), mod_mode());
    IniText local;
    local.load(g.local_ini);
    for (auto& s : g_set) {
        s.pending = s.pend_remove = false;
        s.in_file = f.get(s.section, s.key, s.file);
        s.mod_val.clear(); s.mod_name.clear(); s.local_val.clear();
        local.get(s.section, s.key, s.local_val);
    }
    if (!mod_mode())   // what the enabled mods set, lowest load order first (modini.cpp)
        for (size_t i = 1; i < g.targets.size(); i++) {
            const Target& t = g.targets[i];
            if (!t.enabled) continue;
            IniText m;
            if (!m.load(t.root + L"\\rtwturbo_mod.ini", true)) continue;
            for (auto& kv : m.keys(L"rtwturbo")) {
                Setting* s = by_key(kv.first);
                if (s && s->section == L"rtwturbo" && !s->player_only && s->mod_name.empty()) { s->mod_val = kv.second; s->mod_name = t.name; }
            }
        }
    g.hidden = 0;
    for (auto& s : g_set) if (mod_mode() && s.player_only) g.hidden++;
}

static void set_value(Setting& s, const std::wstring& v) {
    if ((s.in_file && v == s.file) || (!s.in_file && ieq(v, s.shipped))) { s.pending = false; return; }
    s.pending = true; s.pend_remove = false; s.pend = v;
}
static void reset_row(Setting& s) {
    if (mod_mode()) { if (s.in_file) { s.pending = true; s.pend_remove = true; } else s.pending = false; }
    else set_value(s, s.shipped);
}

static bool save_target(std::wstring& err) {
    IniText f;
    bool had = f.load(target_file(), mod_mode());
    if (!had && mod_mode()) {
        f.lines = {"; Turbo settings this mod chooses for its players (MODDING_GUIDE.html, \"Mod settings\"). A player's own",
                   "; change in their rtwturbo.ini wins; machine and speed settings are only ever the player's.",
                   "[rtwturbo]"};
    }
    std::wstring rep;   // the crash_reporter row changed (the player's own file): its new value
    std::wstring lang;  // the language row changed: its new value ("auto" when put back)
    for (auto& s : g_set) {
        if (!s.pending) continue;
        if (!mod_mode() && ieq(s.key, L"language")) lang = s.pend_remove ? L"auto" : s.pend;
        if (s.pend_remove) f.remove(s.section, s.key);
        else f.set(s.section, s.key, s.pend);
        if (!mod_mode() && ieq(s.key, L"crash_reporter")) rep = s.pend_remove ? L"on" : s.pend;
    }
    DWORD e = 0;
    if (!f.save(&e)) {
        wchar_t b[64];
        _snwprintf_s(b, _TRUNCATE, TR(L" (error %lu)"), e);
        err = TR(L"Could not write ") + target_file() + b;
        return false;
    }
    // The row and "Diagnostics" under PLAY are one switch: the launcher reads rtwturbo_local.ini first (launcher_key),
    // where the Diagnostics card writes, so a row turned on over an earlier "Don't send" stayed off (players turned it
    // on and got no reporter). The row's value goes there too, and the link under PLAY shows it.
    if (!rep.empty()) {
        IniText l;
        l.load(g.local_ini);
        l.set(L"launcher", L"crash_reporter", ieq(rep, L"off") ? L"off" : L"on");
        l.set(L"launcher", L"diagnostics_asked", L"yes");
        if (!l.save(&e)) { err = TR(L"Could not write ") + g.local_ini; return false; }
        g.crash_on = !ieq(rep, L"off");
        g.diag_asked = true;
    }
    if (!lang.empty()) {   // l10n.h: the new texts at once (the window's title and the search box's hint with them)
        l10n::reload(g.dir, lang);
        g.title = g.brand + (g.speedo_mode ? TR(L" (Speedo mode)") : g.speed ? TR(L" (speed-ups only)") : L"") + TR(L" \x2014 settings");
        if (g.wnd) SetWindowTextW(g.wnd, g.title.c_str());
        if (g.search) SendMessageW(g.search, EM_SETCUEBANNER, TRUE, LPARAM(TR(L"Search settings (Ctrl+F)")));
        if (g.name_edit) SendMessageW(g.name_edit, EM_SETCUEBANNER, TRUE, LPARAM(TR(L"Your RIS Discord name")));
        g.fit.clear();   // row heights: the texts' length changed
    }
    load_target();
    return true;
}

// ---- palette (Provincia's, App.css / WelcomeScreen.css)
static D2D1_COLOR_F col(UINT32 rgb, float a = 1.f) {
    return D2D1::ColorF(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a);
}
static D2D1_COLOR_F fade(D2D1_COLOR_F c, float k) { c.a *= k; return c; }

static int g_theme = -1;   // --light / --dark (pictures); -1 = as Windows is set
static void make_palette() {
    DWORD v = 0, n = sizeof v;
    g.light = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                           L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS && v == 1;
    if (g_theme >= 0) g.light = g_theme == 1;
    Pal& p = g.p;
    if (!g.light) {
        p.veil = col(0x000000, 0.52f);  p.panel = col(0x1c1e20, 0.90f); p.raised = col(0x26292c, 0.96f);
        p.hover = col(0xffffff, 0.045f); p.line = col(0xdca64a, 0.20f); p.text = col(0xe6e6e6);
        p.muted = col(0xb8b0a0);        p.faint = col(0x8a847a);        p.gold = col(0xdca64a);
        p.gold_text = col(0xe8c873);    p.gold_soft = col(0xdca64a, 0.13f); p.on_gold = col(0x1a1a1a);
        p.track = col(0xffffff, 0.14f); p.knob = col(0xe6e6e6);         p.input = col(0x23262a);
        p.bad = col(0xef7a62);          p.good = col(0x8fd18f);         p.shadow = col(0x000000, 0.35f);
        p.mod = col(0x6fa8dc);          p.mod_text = col(0x9cc4ea);
        p.input_rgb = RGB(0x23, 0x26, 0x2a); p.text_rgb = RGB(0xe6, 0xe6, 0xe6);
    } else {
        p.veil = col(0x000000, 0.12f);  p.panel = col(0xf4ecda, 0.88f); p.raised = col(0xf8f2e4, 0.98f);
        p.hover = col(0x000000, 0.04f); p.line = col(0x5a4530, 0.22f); p.text = col(0x221f1a);
        p.muted = col(0x4a3a20);        p.faint = col(0x6e5e44);        p.gold = col(0xdca64a);
        p.gold_text = col(0x7a5a1a);    p.gold_soft = col(0xdca64a, 0.18f); p.on_gold = col(0x1a1a1a);
        p.track = col(0x000000, 0.16f); p.knob = col(0xffffff);         p.input = col(0xfffcf0);
        p.bad = col(0xb3402a);          p.good = col(0x2e7d32);         p.shadow = col(0x000000, 0.18f);
        p.mod = col(0x2f6a9e);          p.mod_text = col(0x24557f);
        p.input_rgb = RGB(0xff, 0xfc, 0xf0); p.text_rgb = RGB(0x22, 0x1f, 0x1a);
    }
}

// ---- text
static IDWriteTextFormat* fmt(const wchar_t* family, float size, DWRITE_FONT_WEIGHT w, bool wrap,
                              DWRITE_FONT_STYLE st = DWRITE_FONT_STYLE_NORMAL) {
    IDWriteTextFormat* f = nullptr;
    g.dw->CreateTextFormat(family, nullptr, w, st, DWRITE_FONT_STRETCH_NORMAL, size, L"en-gb", &f);
    if (!f) return nullptr;
    if (!wrap) {
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        IDWriteInlineObject* dots = nullptr;
        g.dw->CreateEllipsisTrimmingSign(f, &dots);
        f->SetTrimming(&t, dots);
        if (dots) dots->Release();
    }
    return f;
}

static void make_formats() {
    const wchar_t* disp = L"Palatino Linotype";
    const wchar_t* sans = L"Segoe UI";
    g.f_brand = fmt(disp, 23, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_hero = fmt(disp, 40, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_hero2 = fmt(disp, 30, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_badge = fmt(sans, 9.5f, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_mono_small = fmt(L"Consolas", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    g.f_play = fmt(sans, 18, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_title = fmt(disp, 19, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_head = fmt(disp, 16, DWRITE_FONT_WEIGHT_BOLD, false);
    g.f_side = fmt(sans, 13, DWRITE_FONT_WEIGHT_NORMAL, false);
    g.f_key = fmt(sans, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    g.f_body = fmt(sans, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    g.f_body_wrap = fmt(sans, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
    g.f_wrap = fmt(sans, 13, DWRITE_FONT_WEIGHT_NORMAL, true);
    g.f_small = fmt(sans, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    g.f_small_wrap = fmt(sans, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, true);
    g.f_btn = fmt(sans, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    g.f_pill = fmt(sans, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
    g.f_mono = fmt(L"Consolas", 13, DWRITE_FONT_WEIGHT_NORMAL, false);
    g.f_glyph = fmt(L"Segoe UI Symbol", 14, DWRITE_FONT_WEIGHT_NORMAL, false);
}

static float text_w(IDWriteTextFormat* f, const std::wstring& s) {
    IDWriteTextLayout* l = nullptr;
    if (FAILED(g.dw->CreateTextLayout(s.c_str(), UINT32(s.size()), f, 4000, 100, &l)) || !l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}
static float text_h(IDWriteTextFormat* f, const std::wstring& s, float width) {
    IDWriteTextLayout* l = nullptr;
    if (FAILED(g.dw->CreateTextLayout(s.c_str(), UINT32(s.size()), f, width, 4000, &l)) || !l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.height;
}

static void draw_text(IDWriteTextFormat* f, const std::wstring& s, D2D1_RECT_F r, D2D1_COLOR_F c,
                      DWRITE_TEXT_ALIGNMENT a = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!f || s.empty()) return;
    f->SetTextAlignment(a);
    g.br->SetColor(c);
    g.rt->DrawText(s.c_str(), UINT32(s.size()), f, r, g.br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static void fill_rr(D2D1_RECT_F r, float rad, D2D1_COLOR_F c) {
    g.br->SetColor(c);
    g.rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.br);
}
static void stroke_rr(D2D1_RECT_F r, float rad, D2D1_COLOR_F c, float w = 1.f) {
    g.br->SetColor(c);
    D2D1_RECT_F h = {r.left + w / 2, r.top + w / 2, r.right - w / 2, r.bottom - w / 2};
    g.rt->DrawRoundedRectangle(D2D1::RoundedRect(h, rad, rad), g.br, w);
}
static void fill_r(D2D1_RECT_F r, D2D1_COLOR_F c) { g.br->SetColor(c); g.rt->FillRectangle(r, g.br); }

static const D2D1_RECT_F* g_hit_clip = nullptr;   // while the list draws: hits only where its rows show
static void hit(D2D1_RECT_F r, int kind, int idx = -1, int sub = -1) {
    if (g_hit_clip) {
        r.left = (std::max)(r.left, g_hit_clip->left); r.right = (std::min)(r.right, g_hit_clip->right);
        r.top = (std::max)(r.top, g_hit_clip->top); r.bottom = (std::min)(r.bottom, g_hit_clip->bottom);
        if (r.left >= r.right || r.top >= r.bottom) return;
    }
    g.hits.push_back({r, kind, idx, sub});
}
static bool hot(int kind, int idx = -1, int sub = -1) {
    return g.hover_kind == kind && (idx < 0 || g.hover_idx == idx) && (sub < 0 || g.hover_sub == sub);
}
static bool inside(D2D1_RECT_F r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// ---- the marble (Provincia's background), from resource 2
static void load_marble_source() {
    HRSRC rs = FindResourceW(nullptr, MAKEINTRESOURCEW(2), RT_RCDATA);
    HGLOBAL h = rs ? LoadResource(nullptr, rs) : nullptr;
    void* data = h ? LockResource(h) : nullptr;
    DWORD size = rs ? SizeofResource(nullptr, rs) : 0;
    if (!data || !size || !g.wic) return;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    if (SUCCEEDED(g.wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory(static_cast<BYTE*>(data), size)) &&
        SUCCEEDED(g.wic->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(g.wic->CreateFormatConverter(&g.marble_src)))
        g.marble_src->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
}

static void target_resources() {   // the brushes of the current render target
    if (g.br) { g.br->Release(); g.br = nullptr; }
    if (g.marble) { g.marble->Release(); g.marble = nullptr; }
    g.rt->CreateSolidColorBrush(g.p.text, &g.br);
    if (g.marble_src) {
        ID2D1Bitmap* bm = nullptr;
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        if (SUCCEEDED(g.rt->CreateBitmapFromWicBitmap(g.marble_src, &bp, &bm))) {
            g.rt->CreateBitmapBrush(bm, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP), &g.marble);
            bm->Release();
        }
    }
}

// ---- the list
static bool matches(const Setting& s, const std::wstring& q) {
    if (q.empty()) return true;
    for (auto* t : {&s.key, &s.what})   // not the long ini notes: "start" would find half the list
        if (lower(*t).find(q) != std::wstring::npos || lower(TR(*t)).find(q) != std::wstring::npos) return true;
    return false;
}

static const float ROW_H = 54, HEAD_H = 50, SLIDER_W = 170;   // SLIDER_W: a "range" row's track
static void relayout(float lw);

static void fill() {
    wchar_t qb[256] = {};
    if (g.search) GetWindowTextW(g.search, qb, 256);
    std::wstring q = lower(trim(qb));
    g.last_query = q;
    g.rows.clear();
    float y = 0;
    bool sel_seen = false;
    for (size_t gi = 0; gi < g_groups.size(); gi++) {
        bool any = false;
        for (size_t i = 0; i < g_set.size(); i++) {
            const Setting& s = g_set[i];
            if (s.group != g_groups[gi].id || hidden_row(s) || !matches(s, q)) continue;
            if (!any) { g.rows.push_back({true, int(gi), y, HEAD_H}); y += HEAD_H; any = true; }
            g.rows.push_back({false, int(i), y, ROW_H});
            y += ROW_H;
            if (int(i) == g.sel) sel_seen = true;
        }
    }
    g.content_h = y + 12;
    if (!sel_seen) g.sel = -1;
    if (g.list_r.right > g.list_r.left) relayout(g.list_r.right - g.list_r.left);
}

static float max_scroll() {
    float view = g.list_r.bottom - g.list_r.top;
    return g.content_h > view ? g.content_h - view : 0;
}
static void clamp_scroll() {
    float m = max_scroll();
    if (g.scroll_to > m) g.scroll_to = m;
    if (g.scroll_to < 0) g.scroll_to = 0;
    if (g.scroll > m) g.scroll = m;
    if (g.scroll < 0) g.scroll = 0;
}
static void scroll_by(float d, bool animate = true) {
    g.scroll_to += d;
    clamp_scroll();
    if (!animate) g.scroll = g.scroll_to;
    SetTimer(g.wnd, T_ANIM, 15, nullptr);
    InvalidateRect(g.wnd, nullptr, FALSE);
}
static void scroll_into_view(int idx) {
    for (auto& r : g.rows)
        if (!r.header && r.idx == idx) {
            float view = g.list_r.bottom - g.list_r.top;
            if (r.y < g.scroll_to) g.scroll_to = r.y - (r.y < HEAD_H * 1.5f ? r.y : 0);
            else if (r.y + r.h > g.scroll_to + view) g.scroll_to = r.y + r.h - view + 4;
            clamp_scroll();
            SetTimer(g.wnd, T_ANIM, 15, nullptr);
        }
}

// the control's width on the right of a row (paint_row draws it): switch, choice pills or value box
static float ctl_w(const Setting& s, const std::wstring& v) {
    if (s.kind == L"bool") return 40;
    if (s.kind == L"range") return SLIDER_W + 62;
    if (s.kind == L"choice") {
        float total = 4;
        for (size_t k = 0; k < s.choices.size(); k++) total += text_w(g.f_pill, choice_label(s, k)) + 22;
        return total;
    }
    float w = text_w(g.f_mono, v.empty() ? TR(L"(empty)") : v) + 26;
    return w < 84 ? 84 : w > 300 ? 300 : w;
}

// rows as tall as their wrapped description, measured again only when the list width or the shown value changes
static void relayout(float lw) {
    if (g.fit.size() != g_set.size()) g.fit.assign(g_set.size(), {});
    float y = 0;
    for (auto& row : g.rows) {
        row.y = y;
        if (!row.header) {
            const Setting& s = g_set[row.idx];
            Mark m;
            std::wstring v = shown(s, &m);
            bool rs = (m == M_YOURS || m == M_SET) && editable(s);
            auto& f = g.fit[row.idx];
            if (f.lw != lw || f.rs != rs || f.v != v) {
                // paint_row: text from rr.left + 16 to the control's left - 20 (- 34 with ↺); rr = lr inset 8 / 16
                float dw = lw - 74 - ctl_w(s, v) - (rs ? 34 : 0);
                float dh = s.what.empty() || dw < 40 ? 0 : text_h(g.f_body_wrap, TR(s.what), dw);
                // the language row has its translation buttons under the description (paint_row)
                f = {lw, v, rs, (std::max)(ROW_H, dh + 36) + (!mod_mode() && ieq(s.key, L"language") ? 40.f : 0.f)};
            }
            row.h = f.h;
        }
        y += row.h;
    }
    g.content_h = y + 12;
}

static void note(const std::wstring& text, bool bad = false) {
    g.note = text; g.note_bad = bad;
    if (g.wnd) { SetTimer(g.wnd, T_NOTE, bad ? 6000 : 3000, nullptr); InvalidateRect(g.wnd, nullptr, FALSE); }
}

// ---- painting
static void draw_toggle(D2D1_RECT_F r, bool on, bool is_hot, float alpha) {
    float h = r.bottom - r.top;
    fill_rr(r, h / 2, fade(on ? g.p.gold : g.p.track, alpha * (is_hot && !on ? 1.4f : 1.f)));
    float kx = on ? r.right - h / 2 : r.left + h / 2;
    g.br->SetColor(fade(on ? col(0xfff8e8) : g.p.knob, alpha * (on ? 1.f : 0.9f)));
    g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, (r.top + r.bottom) / 2), h / 2 - 3, h / 2 - 3), g.br);
}

static float draw_button(float x, float y, const std::wstring& label, int id, bool primary, bool right_aligned = false) {
    float w = text_w(g.f_btn, label) + (primary ? 44 : 28), h = 34;
    if (right_aligned) x -= w;
    D2D1_RECT_F r = {x, y, x + w, y + h};
    bool h_ = hot(H_BTN, id);
    if (primary) fill_rr(r, 8, h_ ? col(0xe8b65a) : g.p.gold);
    else fill_rr(r, 8, h_ ? fade(g.p.text, 0.16f) : fade(g.p.text, 0.09f));
    draw_text(g.f_btn, label, r, primary ? g.p.on_gold : g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(r, H_BTN, id);
    return w;
}

// a small button inside a row (the language row's translation tools); returns its width
static float draw_row_button(float x, float y, const std::wstring& label, int id) {
    float w = text_w(g.f_pill, label) + 24;
    D2D1_RECT_F r = {x, y, x + w, y + 28};
    bool h_ = hot(H_BTN, id);
    fill_rr(r, 8, fade(g.p.text, h_ ? 0.16f : 0.09f));
    draw_text(g.f_pill, label, r, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(r, H_BTN, id);
    return w;
}
static std::wstring tr_selected_code();

static void draw_magnifier(float x, float y, D2D1_COLOR_F c) {
    g.br->SetColor(c);
    g.rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x + 5.5f, y + 5.5f), 4.5f, 4.5f), g.br, 1.6f);
    g.rt->DrawLine(D2D1::Point2F(x + 9, y + 9), D2D1::Point2F(x + 13, y + 13), g.br, 1.8f);
}

static void group_counts(int gi, int& on, int& bools, int& rows, int& chg) {
    on = bools = rows = chg = 0;
    for (auto& s : g_set) {
        if (s.group != g_groups[gi].id || hidden_row(s) || !matches(s, g.last_query)) continue;
        rows++;
        if (s.kind == L"bool") { bools++; on += checked(s); }
        chg += changed(s);
    }
}

static int top_group() {   // the group at the top of the list now
    int gtop = -1;
    for (auto& r : g.rows) {
        if (r.y > g.scroll + 8) break;
        if (r.header) gtop = r.idx;
    }
    if (gtop < 0) for (auto& r : g.rows) if (r.header) { gtop = r.idx; break; }
    return gtop;
}

static void paint_header(float W) {
    float x = 22, y = 16;
    {
        D2D1_RECT_F b = {x, y + 3, x + 64, y + 31};
        fill_rr(b, 8, hot(H_BTN, B_BACK) ? fade(g.p.text, 0.16f) : fade(g.p.text, 0.08f));
        draw_text(g.f_pill, std::wstring(L"\x2039  ") + TR(L"Back"), b, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(b, H_BTN, B_BACK);
        x += 78;
    }
    draw_text(g.f_brand, g.brand, {x, y, x + 200, y + 34}, g.p.text);
    x += text_w(g.f_brand, g.brand) + 10;
    if (g.speed) {   // RRTurbo Speed.exe, Speedo mode
        std::wstring t = g.speedo_mode ? TR(L"Speedo mode") : TR(L"speed-ups only");
        float w = text_w(g.f_small, t) + 16;
        D2D1_RECT_F r = {x, y + 7, x + w, y + 27};
        stroke_rr(r, 10, fade(g.p.gold, 0.6f));
        draw_text(g.f_small, t, r, g.p.gold_text, DWRITE_TEXT_ALIGNMENT_CENTER);
        x += w + 10;
    }
    x += 8;
    // the target pills (Provincia's slot tabs: the chosen one gold)
    float search_w = 270, limit = W - 22 - search_w - 16;
    g.more_targets.clear();
    std::vector<std::pair<int, std::wstring>> pills;
    for (size_t i = 0; i < g.targets.size(); i++) pills.push_back({int(i), i == 0 ? TR(L"My settings") : g.targets[i].name});
    pills.push_back({int(g.targets.size()), TR(L"+ Mod folder\x2026")});
    bool mods_label = false;
    for (size_t k = 0; k < pills.size(); k++) {
        int t = pills[k].first;
        if (t >= 1 && !mods_label) {   // "Mods" before the first mod pill
            std::wstring lab = TR(L"MODS");
            float lw = text_w(g.f_small, lab);
            if (x + lw + 12 < limit) { draw_text(g.f_small, lab, {x + 6, y + 4, x + 6 + lw + 2, y + 30}, g.p.muted); x += lw + 18; }
            mods_label = true;
        }
        float w = text_w(g.f_pill, pills[k].second) + 26;
        if (w > 200) w = 200;
        float more_w = 70;
        bool last = k + 1 == pills.size();
        if (x + w > limit - (last ? 0 : more_w)) {   // the rest in a "More" pill
            for (size_t j = k; j < pills.size(); j++) g.more_targets.push_back(pills[j].first);
            D2D1_RECT_F r = {x, y + 3, x + 62, y + 31};
            fill_rr(r, 8, hot(H_MORE) ? fade(g.p.text, 0.16f) : fade(g.p.text, 0.08f));
            bool sel_more = false;
            for (int m : g.more_targets) sel_more |= m == g.target;
            if (sel_more) stroke_rr(r, 8, g.p.gold, 1.5f);
            draw_text(g.f_pill, std::wstring(TR(L"More")) + L" \x25BE", r, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            hit(r, H_MORE);
            break;
        }
        D2D1_RECT_F r = {x, y + 3, x + w, y + 31};
        bool on = t == g.target;
        if (on) fill_rr(r, 8, g.p.gold);
        else fill_rr(r, 8, hot(H_TARGET, t) ? fade(g.p.text, 0.16f) : fade(g.p.text, 0.08f));
        D2D1_RECT_F tr = {r.left + 13, r.top, r.right - 13, r.bottom};
        draw_text(g.f_pill, pills[k].second, tr, on ? g.p.on_gold : (last ? g.p.muted : g.p.text), DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(r, H_TARGET, t);
        x += w + 8;
    }
    // search (the EDIT sits inside this frame)
    D2D1_RECT_F sr = {W - 22 - search_w, y + 1, W - 22, y + 33};
    fill_rr(sr, 9, g.p.input);
    stroke_rr(sr, 9, g.search_focus ? g.p.gold : g.p.line, g.search_focus ? 1.5f : 1.f);
    draw_magnifier(sr.left + 11, sr.top + 9, g.p.faint);
    hit(sr, H_SEARCH);
    if (g.shot && g.search) {   // a picture has no EDIT: its text drawn here
        wchar_t qb[256] = {};
        GetWindowTextW(g.search, qb, 256);
        draw_text(g.f_body, qb[0] ? qb : TR(L"Search settings (Ctrl+F)"), {sr.left + 32, sr.top, sr.right - 10, sr.bottom},
                  qb[0] ? g.p.text : g.p.faint);
    }
}

static void paint_sidebar(D2D1_RECT_F r) {
    fill_rr(r, 12, g.p.panel);
    float x = r.left + 10, y = r.top + 14, w = r.right - r.left - 20;
    draw_text(g.f_head, TR(L"Groups"), {x + 8, y, x + w, y + 24}, g.p.text);
    y += 34;
    int top = top_group(), shown_groups = 0;
    for (size_t gi = 0; gi < g_groups.size(); gi++) {
        int on, bools, rows, chg;
        group_counts(int(gi), on, bools, rows, chg);
        shown_groups += rows > 0;
    }
    int legend_n = mod_mode() ? 1 + (g.hidden > 0) : 2 + g.speed;
    float legend_top = r.bottom - 22.f * legend_n - 24;
    float step = shown_groups ? (legend_top - 12 - y) / shown_groups : 32;
    if (step > 32) step = 32;
    float ih = step - 2 < 30 ? step - 2 : 30;
    for (size_t gi = 0; gi < g_groups.size(); gi++) {
        int on, bools, rows, chg;
        group_counts(int(gi), on, bools, rows, chg);
        if (!rows) continue;
        D2D1_RECT_F ir = {x, y, x + w, y + ih};
        bool act = int(gi) == top;
        if (act) fill_rr(ir, 7, g.p.gold_soft);
        else if (hot(H_GROUP, int(gi))) fill_rr(ir, 7, g.p.hover);
        if (act) fill_rr({ir.left, ir.top + 7, ir.left + 3, ir.bottom - 7}, 1.5f, g.p.gold);
        wchar_t cnt[32];
        if (bools) swprintf_s(cnt, L"%d/%d", on, bools);
        else swprintf_s(cnt, L"%d", rows);
        float cw = text_w(g.f_small, cnt);
        float right = ir.right - 10;
        draw_text(g.f_small, cnt, {right - cw - 2, ir.top, right, ir.bottom}, g.p.faint, DWRITE_TEXT_ALIGNMENT_TRAILING);
        right -= cw + 8;
        if (chg) {   // Provincia's count badge (OVERLAYS 1)
            wchar_t b[16];
            swprintf_s(b, L"%d", chg);
            float bw = text_w(g.f_small, b) + 12;
            float bc = (ir.top + ir.bottom) / 2;
            D2D1_RECT_F br = {right - bw, bc - 8, right, bc + 8};
            fill_rr(br, 8, g.p.gold);
            draw_text(g.f_small, b, br, g.p.on_gold, DWRITE_TEXT_ALIGNMENT_CENTER);
            right -= bw + 6;
        }
        std::wstring t = g_groups[gi].title;
        size_t paren = t.find(L" (player only)");
        if (paren != std::wstring::npos) t = t.substr(0, paren);
        t = TR(t);
        draw_text(g.f_side, t, {ir.left + 12, ir.top, right - 4, ir.bottom}, act ? g.p.gold_text : g.p.text);
        hit(ir, H_GROUP, int(gi));
        y += step;
    }
    // the legend
    float ly = legend_top + 10;
    g.br->SetColor(g.p.line);
    g.rt->DrawLine(D2D1::Point2F(r.left + 18, ly - 8), D2D1::Point2F(r.right - 18, ly - 8), g.br, 1);
    struct L { D2D1_COLOR_F c; const wchar_t* t; };
    std::vector<L> items;
    if (mod_mode()) items = {{g.p.gold, TRN(L"set by this mod")}};
    else items = {{g.p.gold, TRN(L"changed by you")}, {g.p.mod, TRN(L"set by a mod you play")}};
    if (g.speed && !mod_mode()) items.push_back({g.p.faint, TRN(L"off in speed-ups only")});
    if (mod_mode() && g.hidden) items.push_back({g.p.faint, TRN(L"player-only settings hidden")});
    for (auto& it : items) {
        fill_rr({r.left + 20, ly + 6, r.left + 28, ly + 14}, 4, it.c);
        draw_text(g.f_small, TR(it.t), {r.left + 36, ly, r.right - 12, ly + 20}, g.p.muted);
        ly += 22;
    }
}

static void paint_row(const Row& row, float top, D2D1_RECT_F lr) {
    float y = top;
    if (row.header) {
        const Group& gr = g_groups[row.idx];
        float x = lr.left + 18;
        const std::wstring title = TR(gr.title);
        draw_text(g.f_head, title, {x, y + 16, lr.right - 20, y + 40}, g.p.gold_text);
        float tw = text_w(g.f_head, title);
        draw_text(g.f_small, TR(gr.intro), {x + tw + 14, y + 18, lr.right - 24, y + 40}, g.p.faint);
        g.br->SetColor(g.p.line);
        g.rt->DrawLine(D2D1::Point2F(x, y + HEAD_H - 4), D2D1::Point2F(lr.right - 24, y + HEAD_H - 4), g.br, 1);
        return;
    }
    int i = row.idx;
    const Setting& s = g_set[i];
    Mark m;
    std::wstring v = shown(s, &m);
    bool ed = editable(s);
    float a = ed ? 1.f : 0.45f;
    D2D1_RECT_F rr = {lr.left + 8, y + 3, lr.right - 16, y + row.h - 3};
    bool is_sel = i == g.sel, is_hot = g.hover_idx == i && g.hover_kind >= H_ROW && g.hover_kind <= H_RESET;
    if (is_sel) { fill_rr(rr, 9, g.p.gold_soft); stroke_rr(rr, 9, fade(g.p.gold, 0.35f)); }
    else if (is_hot) fill_rr(rr, 9, g.p.hover);
    hit(rr, H_ROW, i);
    if (m == M_YOURS || m == M_SET) fill_rr({rr.left + 1, rr.top + 10, rr.left + 4, rr.bottom - 10}, 1.5f, g.p.gold);
    if (m == M_MOD) fill_rr({rr.left + 1, rr.top + 10, rr.left + 4, rr.bottom - 10}, 1.5f, g.p.mod);
    // the control on the right
    float cx = rr.right - 14, cy = rr.top + (ROW_H - 6) / 2;   // level with the name when the description wraps
    D2D1_RECT_F ctl{};
    if (s.kind == L"bool") {
        ctl = {cx - 40, cy - 11, cx, cy + 11};
        draw_toggle(ctl, ieq(v, s.choices[0]), ed && hot(H_TOGGLE, i), a);
        if (ed) hit({ctl.left - 6, ctl.top - 6, ctl.right + 4, ctl.bottom + 6}, H_TOGGLE, i);
    } else if (s.kind == L"range" && s.choices.size() >= 3) {
        // a slider (24 Nov 2026): the value on the right, the track to its left; drag or click to set, snapped to step
        const float lo = float(_wtof(s.choices[0].c_str())), hi = float(_wtof(s.choices[1].c_str()));
        float cur = float(_wtof(v.c_str()));
        if (cur < lo) cur = lo;
        if (cur > hi) cur = hi;
        ctl = {cx - SLIDER_W - 62, cy - 14, cx, cy + 14};
        D2D1_RECT_F vb = {cx - 52, cy - 14, cx, cy + 14};
        fill_rr(vb, 7, fade(g.p.input, a));
        bool yours = m == M_YOURS || m == M_SET;
        stroke_rr(vb, 7, yours ? fade(g.p.gold, 0.8f) : m == M_MOD ? fade(g.p.mod, 0.8f) : g.p.line);
        if (g.edit_idx != i)
            draw_text(g.f_mono, v, vb, fade(yours ? g.p.gold_text : m == M_MOD ? g.p.mod_text : g.p.text, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        if (ed) hit(vb, H_VALUE, i);
        if (g.edit_idx == i) g.value_r = vb;
        D2D1_RECT_F tr = {cx - SLIDER_W - 62 + 8, cy - 2, cx - 62, cy + 2};
        const float f = hi > lo ? (cur - lo) / (hi - lo) : 0.f;
        const float tx = tr.left + (tr.right - tr.left) * f;
        fill_rr(tr, 2, fade(g.p.text, 0.15f * a));
        fill_rr({tr.left, tr.top, tx, tr.bottom}, 2, fade(g.p.gold, a));
        const bool hs = ed && (hot(H_SLIDER, i) || g.slider_idx == i);
        g.br->SetColor(fade(g.p.gold, a));
        g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, cy), hs ? 8.f : 7.f, hs ? 8.f : 7.f), g.br);
        if (ed) hit({tr.left - 8, cy - 12, tr.right + 8, cy + 12}, H_SLIDER, i);
        if (g.slider_idx == i) g.slider_r = tr;
    } else if (s.kind == L"choice") {
        float total = 4;
        std::vector<float> ws;
        for (size_t k = 0; k < s.choices.size(); k++) { ws.push_back(text_w(g.f_pill, choice_label(s, k)) + 22); total += ws.back(); }
        ctl = {cx - total, cy - 14, cx, cy + 14};
        fill_rr(ctl, 9, fade(g.p.text, 0.07f * a));
        float px = ctl.left + 2;
        for (size_t k = 0; k < s.choices.size(); k++) {
            D2D1_RECT_F pr = {px, ctl.top + 2, px + ws[k], ctl.bottom - 2};
            bool on = ieq(v, s.choices[k]);
            if (on) fill_rr(pr, 7, fade(g.p.gold, a));
            else if (ed && hot(H_PILL, i, int(k))) fill_rr(pr, 7, fade(g.p.text, 0.10f));
            draw_text(g.f_pill, choice_label(s, k), pr, fade(on ? g.p.on_gold : g.p.muted, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            if (ed) hit(pr, H_PILL, i, int(k));
            px += ws[k];
        }
    } else {
        std::wstring t = v.empty() ? TR(L"(empty)") : v;
        float w = text_w(g.f_mono, t) + 26;
        if (w < 84) w = 84;
        if (w > 300) w = 300;
        ctl = {cx - w, cy - 14, cx, cy + 14};
        fill_rr(ctl, 7, fade(g.p.input, a));
        bool h_ = ed && hot(H_VALUE, i);
        bool yours = m == M_YOURS || m == M_SET;
        stroke_rr(ctl, 7, yours ? fade(g.p.gold, 0.8f) : m == M_MOD ? fade(g.p.mod, 0.8f) : (h_ ? fade(g.p.gold, 0.6f) : g.p.line));
        if (g.edit_idx != i)
            draw_text(g.f_mono, t, {ctl.left + 12, ctl.top, ctl.right - 12, ctl.bottom},
                      fade(v.empty() ? g.p.faint : (yours ? g.p.gold_text : m == M_MOD ? g.p.mod_text : g.p.text), a));
        if (ed) hit(ctl, H_VALUE, i);
        if (g.edit_idx == i) g.value_r = ctl;
    }
    float left_of_ctl = ctl.left - 12;
    // ↺ back to the shipped value (or out of the mod's file)
    if ((m == M_YOURS || m == M_SET) && ed) {
        D2D1_RECT_F b = {left_of_ctl - 26, cy - 13, left_of_ctl, cy + 13};
        bool h_ = hot(H_RESET, i);
        g.br->SetColor(h_ ? g.p.gold_soft : fade(g.p.text, 0.0f));
        g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F((b.left + b.right) / 2, cy), 13, 13), g.br);
        draw_text(g.f_glyph, L"\x21BA", b, h_ ? g.p.gold_text : g.p.faint, DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(b, H_RESET, i);
        left_of_ctl -= 34;
    }
    // name, tags, description
    float x = rr.left + 16;
    float kw = text_w(g.f_key, s.key);
    float key_right = left_of_ctl - 8;
    draw_text(g.f_key, s.key, {x, rr.top + 6, key_right, rr.top + 26}, fade(g.p.text, a));
    float tx = x + kw + 10;
    auto tag = [&](const std::wstring& t, D2D1_COLOR_F c, bool filled) {
        float w = text_w(g.f_small, t) + 14;
        if (tx + w > key_right) return;
        D2D1_RECT_F r = {tx, rr.top + 7, tx + w, rr.top + 25};
        if (filled) fill_rr(r, 9, fade(c, 0.18f));
        stroke_rr(r, 9, fade(c, 0.55f));
        draw_text(g.f_small, t, r, c, DWRITE_TEXT_ALIGNMENT_CENTER);
        tx += w + 6;
    };
    if (m == M_MOD) tag(s.mod_name + L": " + s.mod_val, col(0xd99a4a), true);
    if (m == M_LOCKED) tag(TR(L"speed-ups only"), g.p.faint, false);
    if (s.pending) tag(TR(L"not saved"), g.p.gold_text, false);
    draw_text(g.f_body_wrap, TR(s.what), {x, rr.top + 26, key_right, rr.bottom}, fade(g.p.muted, a));
    if (!mod_mode() && ed && ieq(s.key, L"language")) {   // community translations: make, add, share
        float bx = x, by = rr.bottom - 38;
        bx += draw_row_button(bx, by, TR(L"Make a translation..."), B_TR_MAKE) + 8;
        bx += draw_row_button(bx, by, TR(L"Add a translation..."), B_TR_ADD) + 8;
        if (!tr_selected_code().empty()) draw_row_button(bx, by, TR(L"Share"), B_TR_SHARE);
    }
}

static void paint_list(D2D1_RECT_F r) {
    fill_rr(r, 12, g.p.panel);
    D2D1_RECT_F lr = {r.left, r.top + 4, r.right, r.bottom - 4};
    g.list_r = lr;
    relayout(lr.right - lr.left);
    clamp_scroll();
    hit(lr, H_LIST);
    g.rt->PushAxisAlignedClip(lr, D2D1_ANTIALIAS_MODE_ALIASED);
    g_hit_clip = &lr;
    for (auto& row : g.rows) {
        float top = lr.top + row.y - g.scroll;
        if (top + row.h < lr.top || top > lr.bottom) continue;
        paint_row(row, top, lr);
    }
    if (g.rows.empty())
        draw_text(g.f_wrap, TR(L"No setting matches the search."), {lr.left + 24, lr.top + 24, lr.right - 24, lr.top + 60}, g.p.faint);
    g_hit_clip = nullptr;
    g.rt->PopAxisAlignedClip();
    // the scrollbar (Provincia: thin, gold)
    float view = lr.bottom - lr.top;
    if (g.content_h > view) {
        D2D1_RECT_F tr = {r.right - 11, lr.top + 6, r.right - 5, lr.bottom - 6};
        fill_rr(tr, 3, fade(g.p.text, 0.05f));
        float th = (tr.bottom - tr.top) * view / g.content_h;
        if (th < 36) th = 36;
        float ty = tr.top + (tr.bottom - tr.top - th) * (g.scroll / max_scroll());
        D2D1_RECT_F thumb = {tr.left, ty, tr.right, ty + th};
        fill_rr(thumb, 3, fade(col(0xb7893a), hot(H_THUMB) || g.dragging ? 0.95f : 0.6f));
        hit({tr.left - 4, tr.top, tr.right + 4, tr.bottom}, H_TRACK);
        hit({thumb.left - 4, thumb.top, thumb.right + 4, thumb.bottom}, H_THUMB);
    }
}

static float paint_tip_setting(int idx, float x, float y, float w, bool draw = true);
static std::wstring tip_intro() {
    return mod_mode()
        ? TR(L"Settings for a mod: what you switch or type here goes into rtwturbo_mod.ini in the mod's folder, and every "
             L"player of the mod gets it unless they changed that setting themselves. Gold rows are the ones this mod sets; "
             L"\x21BA takes one out again. Machine and speed settings stay each player's own and are not shown.")
        : TR(L"Switch a feature on or off, click a choice, or click a value to type a new one. \x21BA puts a setting back to the "
             L"value it ships with. Changes are written on Save or PLAY and apply at the next game start.");
}
// the card's height for its longest text at this width (measured again when the width or the target changes), so
// it does not change size while the mouse moves over the rows; texts longer than the cap scroll in it
static float tip_need(float card_w) {
    static float last_w = -1, need = 0;
    static int last_target = -1;
    if (card_w == last_w && g.target == last_target) return need;
    last_w = card_w; last_target = g.target;
    float w = card_w - 40;
    need = 12 + 26 + text_h(g.f_wrap, tip_intro(), w) + 12;
    for (size_t i = 0; i < g_set.size(); i++)
        if (!hidden_row(g_set[i])) need = (std::max)(need, paint_tip_setting(int(i), 0, 12, w, false) + 12);
    return need;
}
static void paint_tip(D2D1_RECT_F r) {
    // Provincia's ws-tip: gold wash, gold bar on the left
    fill_rr(r, 10, g.p.panel);
    fill_rr(r, 10, g.p.gold_soft);
    fill_rr({r.left, r.top + 10, r.left + 3, r.bottom - 10}, 1.5f, g.p.gold);
    g.tip_r = r;
    hit(r, H_TIP);
    int idx = (g.hover_idx >= 0 && g.hover_kind >= H_ROW && g.hover_kind <= H_RESET) ? g.hover_idx : g.sel;
    if (g.hover_kind == H_TIP && g.tip_idx != -2) idx = g.tip_idx;   // the mouse on the card keeps what it shows
    if (idx != g.tip_idx) { g.tip_idx = idx; g.tip_scroll = 0; }
    // longer than the card: the wheel over the card scrolls it (WM_MOUSEWHEEL), a thin gold bar shows where
    D2D1_RECT_F clip = {r.left + 4, r.top + 4, r.right - 4, r.bottom - 4};
    g.rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    float x = r.left + 20, w = r.right - r.left - 40, y = r.top + 12 - g.tip_scroll, end = y;
    if (idx < 0) {
        std::wstring t = tip_intro();
        draw_text(g.f_head, mod_mode() ? TR(L"Mod settings") : TR(L"Your settings"), {x, y, x + w, y + 22}, g.p.gold_text);
        g.f_wrap->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        float th = text_h(g.f_wrap, t, w);
        draw_text(g.f_wrap, t, {x, y + 26, x + w, y + 26 + th + 2}, g.p.text);
        end = y + 26 + th;
    } else end = paint_tip_setting(idx, x, y, w);
    g.rt->PopAxisAlignedClip();
    float total = end + g.tip_scroll - r.top + 12, view = r.bottom - r.top;
    g.tip_max = total > view ? total - view : 0;
    if (g.tip_scroll > g.tip_max) g.tip_scroll = g.tip_max;
    if (g.tip_max > 0) {
        D2D1_RECT_F tr = {r.right - 9, r.top + 8, r.right - 5, r.bottom - 8};
        fill_rr(tr, 2, fade(g.p.text, 0.06f));
        float th = (std::max)(24.f, (tr.bottom - tr.top) * view / total);
        float ty = tr.top + (tr.bottom - tr.top - th) * (g.tip_scroll / g.tip_max);
        fill_rr({tr.left, ty, tr.right, ty + th}, 2, fade(col(0xb7893a), 0.75f));
    }
}

// the hovered or selected setting in the tip card; returns where its text ends (draw = false: only measures)
static float paint_tip_setting(int idx, float x, float y, float w, bool draw) {
    const Setting& s = g_set[idx];
    Mark m;
    std::wstring v = shown(s, &m), gt;
    for (auto& gr : g_groups) if (gr.id == s.group) gt = TR(gr.title);
    if (draw) draw_text(g.f_key, s.key, {x, y, x + w, y + 20}, g.p.gold_text);
    if (draw) draw_text(g.f_small, gt, {x + text_w(g.f_key, s.key) + 12, y, x + w, y + 20}, g.p.faint);
    const std::wstring dot = L"   \x00b7   ";
    std::wstring meta = TRF(L"Values: {1}", TR(s.values)) + dot + TRF(L"Shipped: {1}", s.shipped.empty() ? TR(L"(empty)") : s.shipped.c_str());
    if (mod_mode()) meta += dot + (set_in_target(s) ? TRF(L"This mod: {1}", raw(s)) : std::wstring(TR(L"not set by this mod")));
    else if (m == M_YOURS) meta += dot + TRF(L"Yours: {1}", v);
    if (m == M_MOD) meta += dot + TRF(L"{1} sets {2} (your own value wins when it differs from the shipped one)", s.mod_name, s.mod_val);
    if (m == M_LOCKED) meta += dot + TRF(L"the speed-ups-only mode uses {1} here", s.speed);
    if (!mod_mode() && s.player_only && s.section == L"rtwturbo") meta += dot + TR(L"only your own settings set this");
    if (!s.local_val.empty() && !mod_mode()) meta += dot + TRF(L"rtwturbo_local.ini on this PC: {1}", s.local_val);
    std::wstring body = TR(s.what);
    float bh = text_h(g.f_wrap, body, w);
    if (draw) draw_text(g.f_wrap, body, {x, y + 24, x + w, y + 24 + bh + 2}, g.p.text);
    float my = y + 28 + bh;
    float mh = text_h(g.f_small_wrap, meta, w);
    if (draw) draw_text(g.f_small_wrap, meta, {x, my, x + w, my + mh + 2}, g.p.muted);
    float end = my + mh;
    if (!s.note.empty() && s.note != s.what) {
        const std::wstring note = TR(s.note);
        float nh = text_h(g.f_small_wrap, note, w);
        if (draw) draw_text(g.f_small_wrap, note, {x, end + 6, x + w, end + 6 + nh + 2}, g.p.faint);
        end += 6 + nh;
    }
    return end;
}

static std::wstring status_text(D2D1_COLOR_F& c, bool with_path) {
    std::wstring st;
    c = g.p.faint;
    int n = pending_count();
    if (!g.note.empty()) { st = g.note; c = g.note_bad ? g.p.bad : g.p.good; }
    else if (n) {
        wchar_t b[96];
        if (n == 1) wcsncpy_s(b, with_path ? TR(L"1 change not saved yet") : TR(L"1 change not saved yet - PLAY saves them"), _TRUNCATE);
        else _snwprintf_s(b, _TRUNCATE, with_path ? TR(L"%d changes not saved yet") : TR(L"%d changes not saved yet - PLAY saves them"), n);
        st = b; c = g.p.gold_text;
    }
    else if (g.game) { st = TR(L"The game is running: changes apply at its next start"); c = g.p.muted; }
    else if (with_path) st = exists(target_file()) ? target_file() : target_file() + TR(L"  (new file on Save)");
    return st;
}

static bool dlss5_on();   // below, with the DLSS 5 card
static void paint_footer(float W, float H) {
    float y = H - 52, x = 22;
    x += draw_button(x, y, mod_mode() ? TR(L"Clear this mod") : TR(L"Reset all"), B_RESET, false) + 8;
    x += draw_button(x, y, TR(L"Open folder"), B_FOLDER, false) + 8;
    // DLSS 5 (user 21 Nov 2026: "toggle DLSS 5 on and off with the dlss button"; 22 Nov: keep the way to the DLL): shows
    // on / off and opens the DLSS 5 card - its switch turns DLSS 5 on and off, its buttons add NVIDIA's DLL
    x += draw_button(x, y, dlss5_on() ? TR(L"DLSS 5: on") : TR(L"DLSS 5: off"), B_DLSS5, false) + 8;
    x += draw_button(x, y, g_rs_footer_new || g_ris_footer_new ? TR(L"ReShade: update") : L"ReShade", B_RESHADE, false) + 8;      // reshade.inc: ReShade in the game folder, on and off
    if (exists(g.dir + L"\\MODDING_GUIDE.html")) x += draw_button(x, y, TR(L"Modding guide"), B_GUIDE, false) + 8;
    x += 10;
    D2D1_RECT_F tg = {x, y + 7, x + 38, y + 27};
    draw_toggle(tg, g.show_start, hot(H_SHOWSTART), 1.f);
    std::wstring lab = TR(L"Show this window at start");
    float lw = text_w(g.f_side, lab);
    draw_text(g.f_side, lab, {tg.right + 10, y, tg.right + 10 + lw + 4, y + 34}, g.p.muted);
    hit({tg.left - 4, y, tg.right + 14 + lw, y + 34}, H_SHOWSTART);
    float sx = tg.right + 24 + lw;
    // right: PLAY, Save, the status between
    float px = W - 22;
    px -= draw_button(px, y, TR(L"PLAY"), B_PLAY, true, true) + 8;
    px -= draw_button(px, y, TR(L"Save"), B_SAVE, false, true) + 14;
    D2D1_COLOR_F c;
    std::wstring st = status_text(c, true);
    draw_text(g.f_small, st, {sx, y, px, y + 34}, c, DWRITE_TEXT_ALIGNMENT_TRAILING);
}

static int px(float d);
static float dip(int px);

// ---- the session view: after PLAY the card shows the start's steps and the crash reporter (RRTurbo.cpp launch,
// start_reporter_hidden). The reporter's lines come from its output file (g_rep_log), read every half second.
enum RepPhase { RP_NONE, RP_START, RP_UPDATE, RP_WAIT, RP_WATCH, RP_CLOSED, RP_SEND, RP_SENT, RP_NOREPORT, RP_FAIL, RP_STOPPED };

static void post_line(const std::wstring& t) { if (g.wnd) PostMessageW(g.wnd, WM_LINE, 0, LPARAM(new std::wstring(t))); }
static void post_step(int s, int st, const std::wstring& t) {
    if (g.wnd) PostMessageW(g.wnd, WM_STEP, MAKEWPARAM(s, st), LPARAM(new std::wstring(t)));
}

static void add_log(const std::wstring& t, bool rep) {
    g.log.push_back({t, rep});
    if (g.log.size() > 2000) g.log.erase(g.log.begin(), g.log.begin() + 500);
}

static void rep_line(const std::wstring& l) {   // what a reporter line says about where it is
    auto has = [&](const wchar_t* t) { return l.find(t) != std::wstring::npos; };
    auto starts = [&](const wchar_t* t) { return l.compare(0, wcslen(t), t) == 0; };
    if (starts(L"Checking for updates")) { g.rep_phase = RP_START; g.rep_text = TR(L"Checking for updates"); }
    else if (starts(L"Update v") && has(L"found")) { g.rep_phase = RP_UPDATE; g.rep_text = TR(L"Downloading an update"); }
    else if (starts(L"Installing v")) { g.rep_phase = RP_UPDATE; g.rep_text = TR(L"Updating \x2014 it reopens in its own window"); }
    else if (starts(L"Waiting for RTW Remastered")) { g.rep_phase = RP_WAIT; g.rep_text = TR(L"Waiting for the game"); }
    else if (starts(L"Detected RTW process")) { g.rep_phase = RP_WATCH; g.rep_text = TR(L"Watching the game"); }
    else if (starts(L"[FATAL") || starts(L"[err]")) g.rep_errors++;
    else if (starts(L"Game closed")) { g.rep_phase = RP_CLOSED; g.rep_text = TR(L"Game closed \x2014 reading the logs"); }
    else if (starts(L"Status: ")) {
        std::wstring v = l.substr(8), out;
        for (wchar_t c : v) if (c != L'*') out += c;
        size_t cut = out.find(L" (");
        if (cut == std::wstring::npos) cut = out.find(L" \x2014");
        if (cut != std::wstring::npos) out = out.substr(0, cut);
        g.rep_verdict = out;
        g.rep_verdict_kind = ieq(out, L"clean exit") ? 0 : out.find(L"CRASH") != std::wstring::npos ? 2 : 1;
    }
    else if (starts(L"Collecting log tails")) { g.rep_phase = RP_SEND; g.rep_text = TR(L"Preparing the report"); }
    else if (starts(L"Uploading report")) { g.rep_phase = RP_SEND; g.rep_text = TR(L"Sending the report"); }
    else if (starts(L"Upload OK")) { g.rep_phase = RP_SENT; g.rep_text = TR(L"Report sent"); }
    else if (has(L"always_report=false")) { g.rep_phase = RP_NOREPORT; g.rep_text = L"Clean exit \x2014 no report needed"; }
    else if (has(L"No RTW process seen")) { g.rep_phase = RP_STOPPED; g.rep_text = TR(L"Stopped: the game did not start in 10 minutes"); }
    else if (starts(L"[error]") && g.rep_phase != RP_SENT) {
        g.rep_phase = RP_FAIL;
        g.rep_text = trim(l.substr(7));
        if (!g.rep_text.empty()) g.rep_text[0] = towupper(g.rep_text[0]);
    }
}

static void tail_reporter() {
    if (!g.rep_hidden || g_rep_log.empty()) return;
    HANDLE f = CreateFileW(g_rep_log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER pos;
        pos.QuadPart = g.rep_pos;
        SetFilePointerEx(f, pos, nullptr, FILE_BEGIN);
        char buf[65536];
        DWORD n = 0;
        while (ReadFile(f, buf, sizeof buf, &n, nullptr) && n) { g.rep_part.append(buf, n); g.rep_pos += n; }
        CloseHandle(f);
    }
    size_t nl;
    while ((nl = g.rep_part.find('\n')) != std::string::npos) {
        std::string raw = g.rep_part.substr(0, nl), clean;
        g.rep_part.erase(0, nl + 1);
        for (size_t i = 0; i < raw.size(); i++) {   // no colour codes, no \r
            if (raw[i] == '\x1b') { while (i < raw.size() && !isalpha(static_cast<unsigned char>(raw[i]))) i++; continue; }
            if (raw[i] != '\r') clean += raw[i];
        }
        std::wstring w = wide(clean);
        add_log(w, true);
        rep_line(trim(w));
    }
    // 27 Nov 2026 (user: "the launcher should quit after the crash report is sent ... like the 1.1.2 release"): 3 s after the
    // report went out (or none was needed), not after the reporter exits - it uploads the AI watch rounds after the report
    // (9 s in the user's run), and it is a process of its own that finishes them with the window gone
    if (!g.autoclose_at && !g.worker && (g.rep_phase == RP_SENT || g.rep_phase == RP_NOREPORT) && !find_game()) {
        g.autoclose_at = GetTickCount64() + 3000;
        SetTimer(g.wnd, T_AUTOCLOSE, 3000, nullptr);
    }
    if (g_rep_proc && WaitForSingleObject(g_rep_proc, 0) == WAIT_OBJECT_0 && !g.rep_done) {
        DWORD code = 0;
        GetExitCodeProcess(g_rep_proc, &code);
        g.rep_done = true;
        if (g.rep_phase != RP_SENT && g.rep_phase != RP_NOREPORT && g.rep_phase != RP_UPDATE && g.rep_phase != RP_FAIL &&
            g.rep_phase != RP_STOPPED) {
            g.rep_phase = RP_STOPPED;
            g.rep_text = code ? TR(L"The crash reporter stopped (see its log)") : TR(L"The crash reporter finished");
        }
        add_log(L"(the crash reporter exited)", true);
        // 21 Nov 2026 (user: "the turbo windows never close after I quit the game. It should send the logs and
        // close"): WM_LAUNCHED only arms the auto-close when no hidden reporter runs, so with one the window waited
        // for a click forever. Once the report went out (or none was needed) and the game is gone, it counts down
        // and closes like the reporter's own window did; a failed report keeps the window open to read why.
        const bool ok = g.rep_phase == RP_SENT || g.rep_phase == RP_NOREPORT || (g.rep_phase == RP_STOPPED && code == 0);
        if (ok && !g.worker && !g.autoclose_at && !find_game()) {
            // 3 s after the report (user 22 Nov 2026: "close 3 seconds after the crash report is sent, not 8")
            g.autoclose_at = GetTickCount64() + 3000;
            SetTimer(g.wnd, T_AUTOCLOSE, 3000, nullptr);
        }
    }
}

static bool anything_moving() {
    for (auto& s : g.steps) if (s.state == ST_BUSY) return true;
    return g.rep_hidden && !g.rep_done;
}

static void resize_to(float wd, float hd) {
    RECT wr;
    GetWindowRect(g.wnd, &wr);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTONEAREST), &mi);
    RECT wa = mi.rcWork;
    int w = px(wd), h = px(hd);
    if (w > wa.right - wa.left) w = wa.right - wa.left;
    if (h > wa.bottom - wa.top) h = wa.bottom - wa.top;
    int x = (wr.left + wr.right) / 2 - w / 2, y = (wr.top + wr.bottom) / 2 - h / 2;
    if (!g.test) {
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
        if (x + w > wa.right) x = wa.right - w;
        if (y + h > wa.bottom) y = wa.bottom - h;
    }
    SetWindowPos(g.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g.wnd, nullptr, FALSE);
}
static void session_size() { resize_to(600, g.show_log ? 820.f : 560.f); }

// --dry-run (tests): the session view without Steam or the game - the steps pass by themselves, the reporter is
// started hidden for real, it waits for a game that never comes
static int dry_launch() {
    if (reporter_named(g.dir) && start_reporter_hidden(g.dir)) post_step(STEP_REPORTER, ST_OK, TR(L"Crash reporter started"));
    else post_step(STEP_REPORTER, ST_INFO, TR(L"Crash reporter not started (dry run)"));
    post_line(L"dry run: no Steam, no game");
    post_step(STEP_STEAM, ST_BUSY, TR(L"Starting the game through Steam (press Play if CA's launcher opens)"));
    Sleep(1500);
    post_step(STEP_STEAM, ST_OK, TR(L"Game started through Steam"));
    post_step(STEP_FERAL, ST_BUSY, TR(L"Waiting for Feral's window"));
    Sleep(1500);
    post_step(STEP_FERAL, ST_OK, TR(L"Feral's window is up"));
    post_step(STEP_LOAD, ST_BUSY, TRF(L"Loading {1}", g.brand));
    Sleep(800);
    post_step(STEP_LOAD, ST_OK, TRF(L"{1} loaded", g.brand));
    return 0;
}

static DWORD WINAPI launch_thread(void*) {
    int code = g.dry ? dry_launch() : launch(g.dir, g.speed_arg);
    if (g.wnd) PostMessageW(g.wnd, WM_LAUNCHED, WPARAM(code), 0);
    return 0;
}

// manual (Check for updates): "none" and errors are said too; at start they stay quiet
static DWORD WINAPI update_check_thread(void* manual) {
    auto* u = new UpdateInfo;
    std::wstring err;
    if (check_update(g_product, g_version, g.brand == L"Speedo" ? L"Speedo.exe" : L"RRTurbo.exe", *u, err) && g.wnd)
        PostMessageW(g.wnd, WM_UPD_FOUND, 0, LPARAM(u));
    else {
        delete u;
        if (manual && g.wnd) PostMessageW(g.wnd, WM_UPD_NONE, 0, LPARAM(new std::wstring(err)));
    }
    return 0;
}
static DWORD WINAPI update_install_thread(void*) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    auto* err = new std::wstring;
    ULONGLONG last = 0;
    bool ok = install_update(g.upd, self, [&](unsigned long long got, unsigned long long total) {
        ULONGLONG now = GetTickCount64();
        if (now - last > 100 || got == total) { last = now; PostMessageW(g.wnd, WM_UPD_PROG, WPARAM(got >> 10), LPARAM(total >> 10)); }
    }, *err);
    PostMessageW(g.wnd, WM_UPD_DONE, ok, LPARAM(err));
    return 0;
}
static void start_update_check() {
    if (g_version.empty() || g_product.empty()) return;   // a loose folder or an exe without a version: never
    HANDLE t = CreateThread(nullptr, 0, update_check_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

static void start_session() {
    g.session = true;
    g.full = false;
    g.worker = true;
    g_line = post_line;
    g_step = post_step;
    if (g.name_edit) ShowWindow(g.name_edit, SW_HIDE);
    session_size();
    SetTimer(g.wnd, T_TAIL, 500, nullptr);
    SetTimer(g.wnd, T_SPIN, 40, nullptr);
    HANDLE t = CreateThread(nullptr, 0, launch_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    else { g.worker = false; note(TR(L"Could not start"), true); }
}

// ---- icons of the session view
static void draw_check(float cx, float cy, D2D1_COLOR_F c) {
    g.br->SetColor(c);
    g.rt->DrawLine(D2D1::Point2F(cx - 5, cy), D2D1::Point2F(cx - 1.5f, cy + 4), g.br, 2.2f);
    g.rt->DrawLine(D2D1::Point2F(cx - 1.5f, cy + 4), D2D1::Point2F(cx + 6, cy - 5), g.br, 2.2f);
}
static void draw_cross(float cx, float cy, D2D1_COLOR_F c) {
    g.br->SetColor(c);
    g.rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), g.br, 2.2f);
    g.rt->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), g.br, 2.2f);
}
static void draw_spinner(float cx, float cy) {
    float t = g.shot ? 0.f : float(GetTickCount64() % 1000) / 1000.f;
    for (int i = 0; i < 8; i++) {
        float a = 6.2831853f * i / 8, k = std::fmod(1.f + float(i) / 8 - t, 1.f);
        g.br->SetColor(fade(g.p.gold, 0.15f + 0.85f * k));
        g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 6.5f * std::cos(a), cy + 6.5f * std::sin(a)), 1.7f, 1.7f), g.br);
    }
}
static void draw_pulse(float cx, float cy) {
    float t = g.shot ? 0.25f : float(GetTickCount64() % 1600) / 1600.f;
    float k = 0.5f + 0.5f * std::sin(t * 6.2831853f);
    g.br->SetColor(fade(g.p.gold, 0.18f + 0.22f * k));
    g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7.5f + 2.f * k, 7.5f + 2.f * k), g.br);
    g.br->SetColor(g.p.gold);
    g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.5f, 4.5f), g.br);
}
static void draw_state_icon(float cx, float cy, int st) {
    if (st == ST_BUSY) draw_spinner(cx, cy);
    else if (st == ST_OK) draw_check(cx, cy, g.p.gold);
    else if (st == ST_FAIL) draw_cross(cx, cy, g.p.bad);
    else { g.br->SetColor(g.p.faint); g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.f, 3.f), g.br); }
}

static void paint_session(float W, float H) {
    float cw = 480;
    std::vector<int> shown_steps;   // in the order they happen
    for (int s : {STEP_REPORTER, STEP_STEAM, STEP_FERAL, STEP_UPSCALER, STEP_LOAD}) if (g.steps[s].state >= 0) shown_steps.push_back(s);
    bool rep = g.rep_hidden;
    float ch = 92 + 30.f * shown_steps.size() + (rep ? 124 : 0) + 72;
    float x = (W - cw) / 2, y = g.show_log ? 22.f : (H - ch) / 2 - 16;
    D2D1_RECT_F card = {x, y, x + cw, y + ch};
    fill_rr({card.left, card.top + 6, card.right, card.bottom + 10}, 16, g.p.shadow);
    fill_rr(card, 16, g.p.panel);
    draw_text(g.f_hero2, g.brand, {x, y + 20, x + cw, y + 64}, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    float cy = y + 82;
    for (int s : shown_steps) {
        const auto& st = g.steps[s];
        draw_state_icon(x + 46, cy + 14, st.state);
        draw_text(g.f_side, st.text, {x + 66, cy, x + cw - 28, cy + 28},
                  st.state == ST_FAIL ? g.p.bad : st.state == ST_INFO ? g.p.muted : g.p.text);
        cy += 30;
    }
    if (rep) {
        cy += 8;
        g.br->SetColor(g.p.line);
        g.rt->DrawLine(D2D1::Point2F(x + 32, cy), D2D1::Point2F(x + cw - 32, cy), g.br, 1);
        cy += 14;
        draw_text(g.f_head, TR(L"Crash reporter"), {x + 34, cy, x + cw - 30, cy + 24}, g.p.gold_text);
        if (!g.rep_name.empty())
            draw_text(g.f_small, TRF(L"reports as {1}", g.rep_name), {x + 34, cy, x + cw - 32, cy + 24}, g.p.faint, DWRITE_TEXT_ALIGNMENT_TRAILING);
        cy += 32;
        int ph = g.rep_phase;
        float ix = x + 46, iy = cy + 13;
        if (ph == RP_WATCH) draw_pulse(ix, iy);
        else if (ph == RP_SENT || ph == RP_NOREPORT) draw_check(ix, iy, g.p.good);
        else if (ph == RP_FAIL) draw_cross(ix, iy, g.p.bad);
        else if (ph == RP_STOPPED || ph == RP_UPDATE) draw_state_icon(ix, iy, ST_INFO);
        else draw_spinner(ix, iy);
        std::wstring t = g.rep_text.empty() ? TR(L"Starting") : g.rep_text;
        draw_text(g.f_key, t, {x + 66, cy, x + cw - 28, cy + 26}, ph == RP_FAIL ? g.p.bad : g.p.text);
        cy += 28;
        std::wstring detail;
        D2D1_COLOR_F dc = g.p.muted;
        if (!g.rep_verdict.empty()) {
            detail = TRF(L"This session: {1}", g.rep_verdict);
            dc = g.rep_verdict_kind == 0 ? g.p.good : g.rep_verdict_kind == 2 ? g.p.bad : g.p.gold_text;
        } else if (ph == RP_WATCH) {
            wchar_t b[96];
            detail = TR(L"The report is sent when the game closes");
            if (g.rep_errors) { swprintf_s(b, L"   \x00b7   %d error line%s so far", g.rep_errors, g.rep_errors == 1 ? L"" : L"s"); detail += b; }
        } else if (ph == RP_WAIT) detail = TR(L"It reads the game's logs while you play");
        draw_text(g.f_small, detail, {x + 66, cy, x + cw - 28, cy + 22}, dc);
    }
    // buttons
    float by = card.bottom - 54, mid = x + cw / 2;
    std::wstring lb = g.show_log ? TR(L"Hide log") : TR(L"Show log");
    float w1 = text_w(g.f_btn, lb) + 28, w2 = text_w(g.f_btn, TR(L"Close")) + 40;
    float bx = mid - (w1 + 10 + w2) / 2;
    D2D1_RECT_F b1 = {bx, by, bx + w1, by + 34}, b2 = {bx + w1 + 10, by, bx + w1 + 10 + w2, by + 34};
    fill_rr(b1, 8, fade(g.p.text, hot(H_BTN, B_LOG) ? 0.16f : 0.08f));
    draw_text(g.f_btn, lb, b1, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(b1, H_BTN, B_LOG);
    fill_rr(b2, 8, fade(g.p.text, hot(H_BTN, B_CLOSE) ? 0.16f : 0.08f));
    draw_text(g.f_btn, TR(L"Close"), b2, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(b2, H_BTN, B_CLOSE);
    // under the card
    std::wstring under;
    if (g.autoclose_at) {
        int left = int((g.autoclose_at - GetTickCount64() + 999) / 1000);
        if (left < 0) left = 0;
        wchar_t b[96];
        _snwprintf_s(b, _TRUNCATE, TR(L"This window closes by itself in %d s"), left);
        under = b;
    } else if (rep && !g.rep_done && g.rep_phase < RP_SENT) under = TR(L"Closing this window leaves the crash reporter watching in the background");
    draw_text(g.f_small, under, {x, card.bottom + 18, x + cw, card.bottom + 40}, g.light ? g.p.muted : col(0xd0cabe), DWRITE_TEXT_ALIGNMENT_CENTER);
    // the log
    if (g.show_log) {
        D2D1_RECT_F lr = {22, card.bottom + 50, W - 22, H - 22};
        fill_rr(lr, 12, g.p.panel);
        D2D1_RECT_F in = {lr.left + 16, lr.top + 12, lr.right - 16, lr.bottom - 12};
        g.rt->PushAxisAlignedClip(in, D2D1_ANTIALIAS_MODE_ALIASED);
        float ly = in.bottom - 17;
        for (size_t k = g.log.size(); k-- > 0 && ly > in.top - 17;) {
            draw_text(g.f_mono_small, g.log[k].text, {in.left, ly, in.right, ly + 17}, g.log[k].rep ? g.p.text : g.p.gold_text);
            ly -= 17;
        }
        if (g.log.empty()) draw_text(g.f_small, TR(L"Nothing yet"), {in.left, in.top, in.right, in.top + 20}, g.p.faint);
        g.rt->PopAxisAlignedClip();
    }
}

// the small launcher: one card on the marble - the brand, PLAY, "Modder settings", the crash reporter's name; the
// start switch under it
static bool name_asked() { return g.crash_on && g.rep_present && (!g.rep_named || g.editing_name); }

static void paint_update_banner(float W) {
    if (!g.upd_state) return;
    float bw = W - 40 > 560 ? 560 : W - 40, x = (W - bw) / 2, y = 14;
    const float bh = g.upd_state == 4 ? 66.f : 46.f;   // failed: room for three lines of why (update.inc write_err)
    D2D1_RECT_F r = {x, y, x + bw, y + bh};
    fill_rr(r, 8, col(0x14281e, 0.95f));
    stroke_rr(r, 8, col(0x4a8a5a));
    D2D1_COLOR_F tc = col(0xd6f2e0);
    float right = r.right - 10;
    auto button = [&](const wchar_t* t, int id, bool green) {
        float w = text_w(g.f_btn, t) + 24;
        D2D1_RECT_F b = {right - w, y + 8, right, y + 38};
        bool h = hot(H_BTN, id);
        if (green) fill_rr(b, 5, h ? col(0x5a9e6b) : col(0x4a8a5a));
        else stroke_rr(b, 5, h ? col(0x888888) : col(0x555555));
        draw_text(g.f_btn, t, b, green ? col(0xffffff) : col(0xaaaaaa), DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(b, H_BTN, id);
        right -= w + 8;
    };
    std::wstring text;
    if (g.upd_state == 1) {
        button(TR(L"Later"), B_UPD_LATER, false);
        button(TR(L"Download & install"), B_UPD_GET, true);
        text = TRF(L"{1} is available", g.upd.name);
        float nw = text_w(g.f_small, TR(L"What's new"));
        D2D1_RECT_F nr = {right - nw - 6, y, right - 2, y + 46};
        draw_text(g.f_small, TR(L"What's new"), nr, hot(H_BTN, B_UPD_NEWS) ? col(0xffffff) : col(0x9fd4b0), DWRITE_TEXT_ALIGNMENT_TRAILING);
        hit(nr, H_BTN, B_UPD_NEWS);
        right -= nw + 16;
    } else if (g.upd_state == 2) {
        int pct = g.upd_total ? int(g.upd_got * 100 / g.upd_total) : 0;
        text = TRF(L"Downloading {1}\x2026  {2} %", g.upd.name, pct);
        D2D1_RECT_F bar = {r.left + 14, r.bottom - 9, r.right - 14, r.bottom - 5};
        fill_rr(bar, 2, col(0xffffff, 0.12f));
        fill_rr({bar.left, bar.top, bar.left + (bar.right - bar.left) * pct / 100.f, bar.bottom}, 2, col(0x7acb90));
    } else if (g.upd_state == 3) text = g.upd.name + L" is installed \x2014 starting it";
    else { button(TR(L"Later"), B_UPD_LATER, false); text = TRF(L"Update failed: {1}", g.upd_err); }
    draw_text(g.f_side, text, {r.left + 16, y, right - 4, y + (g.upd_state == 2 ? 40.f : bh)}, tc);
}

static void paint_simple(float W, float H) {
    bool name_row = g.crash_on && g.rep_present, asking = name_asked();
    float cw = 420, ch = 208 + (g.modders ? 46.f : 8.f) + (name_row ? (asking ? 70.f : 28.f) : 0.f) + 46;
    float x = (W - cw) / 2, y = (H - ch - 114) / 2;  // the card, the start switch, the links and About centred as one
    if (g.upd_state && y < 72) y = 72;               // under the update banner
    paint_update_banner(W);
    D2D1_RECT_F card = {x, y, x + cw, y + ch};
    fill_rr({card.left, card.top + 6, card.right, card.bottom + 10}, 16, g.p.shadow);
    fill_rr(card, 16, g.p.panel);
    float mid = x + cw / 2;
    if (!g_version.empty())   // Provincia's version tag: top right, quiet
        draw_text(g.f_small, L"v" + shown_version(g_version), {x + cw - 90, y + 10, x + cw - 14, y + 28}, fade(g.p.text, 0.35f), DWRITE_TEXT_ALIGNMENT_TRAILING);
    draw_text(g.f_hero, g.brand, {x, y + 30, x + cw, y + 84}, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    std::wstring tag = g.speedo ? TR(L"Faster AI turns, loading and saves")
                     : g.speedo_mode ? TR(L"Speedo mode: faster AI turns, loading and saves")
                     : g.speed ? TR(L"Speed-ups only") : TR(L"Speed-ups, fixes and AI changes");
    draw_text(g.f_side, tag, {x, y + 86, x + cw, y + 108}, g.p.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    fill_rr({mid - 22, y + 120, mid + 22, y + 122}, 1, fade(g.p.gold, 0.85f));
    D2D1_RECT_F pr = {mid - 115, y + 142, mid + 115, y + 194};
    fill_rr(pr, 11, hot(H_BTN, B_PLAY) ? col(0xe8b65a) : g.p.gold);
    draw_text(g.f_play, TR(L"PLAY"), pr, g.p.on_gold, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(pr, H_BTN, B_PLAY);
    float cy = y + 208;
    if (g.modders) {
        std::wstring ml = TR(L"Modder settings");
        float mw = text_w(g.f_btn, ml) + 32;
        D2D1_RECT_F mr = {mid - mw / 2, cy, mid + mw / 2, cy + 32};
        fill_rr(mr, 8, fade(g.p.text, hot(H_BTN, B_MODDER) ? 0.16f : 0.08f));
        draw_text(g.f_btn, ml, mr, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(mr, H_BTN, B_MODDER);
        cy += 46;
    } else cy += 8;
    if (name_row && asking) {   // the reporter has no name yet: asked here, saved in its own crash_reporter.ini
        draw_text(g.f_small, TR(L"Your name on the RIS Discord server, for crash reports"), {x + 20, cy, x + cw - 20, cy + 18},
                  g.p.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        g.name_r = {x + 60, cy + 24, x + cw - 60, cy + 56};
        fill_rr(g.name_r, 9, g.p.input);
        stroke_rr(g.name_r, 9, GetFocus() == g.name_edit ? g.p.gold : fade(g.p.gold, 0.45f), GetFocus() == g.name_edit ? 1.5f : 1.f);
        if (g.shot) draw_text(g.f_body, TR(L"Enter = save"), {g.name_r.left + 14, g.name_r.top, g.name_r.right - 12, g.name_r.bottom}, g.p.faint);
        cy += 70;
    } else if (name_row) {
        std::wstring a1 = TR(L"Crash reports as "), a2 = g.rep_name, a3 = TR(L"   change");
        float w1 = text_w(g.f_small, a1), w2 = text_w(g.f_small, a2), w3 = text_w(g.f_small, a3);
        float sx = mid - (w1 + w2 + w3) / 2;
        draw_text(g.f_small, a1, {sx, cy, sx + w1 + 2, cy + 22}, g.p.muted);
        draw_text(g.f_small, a2, {sx + w1, cy, sx + w1 + w2 + 2, cy + 22}, g.p.text);
        D2D1_RECT_F cr = {sx + w1 + w2, cy, sx + w1 + w2 + w3 + 2, cy + 22};
        draw_text(g.f_small, a3, cr, hot(H_BTN, B_NAME) ? g.p.gold : g.p.gold_text);
        hit(cr, H_BTN, B_NAME);
        cy += 28;
    }
    D2D1_COLOR_F c;
    std::wstring st = status_text(c, false);
    draw_text(g.f_small, st, {x + 16, cy + 2, x + cw - 16, cy + 26}, c, DWRITE_TEXT_ALIGNMENT_CENTER);
    // "Show this window at start" under the card
    std::wstring lab = TR(L"Show this window at start");
    float lw = text_w(g.f_side, lab), tw = 38 + 10 + lw, tx = mid - tw / 2, ty = card.bottom + 22;
    D2D1_RECT_F tg = {tx, ty, tx + 38, ty + 20};
    draw_toggle(tg, g.show_start, hot(H_SHOWSTART), 1.f);
    draw_text(g.f_side, lab, {tg.right + 10, ty - 7, tg.right + 14 + lw, ty + 27}, g.light ? g.p.text : col(0xd8d2c6));
    hit({tg.left - 4, ty - 7, tg.right + 14 + lw, ty + 27}, H_SHOWSTART);
    // small links: what changed, the folder with the settings and logs (only without Modder settings - Speedo's
    // package; else their Open folder is it, user 3 Nov 2026), uninstall (the packed exe only)
    struct Link { const wchar_t* t; int id; };
    std::vector<Link> links = {{TRN(L"What's new"), B_NEWS}};
    if (!g.modders) links.push_back({TRN(L"Files and logs"), B_FILES});
    if (g.rep_present) links.push_back({g.crash_on ? TRN(L"Diagnostics: on") : TRN(L"Diagnostics: off"), B_DIAG});
    if (!g.speedo) links.push_back({g.speedo_mode ? TRN(L"Speedo: on") : L"Speedo", B_SPEEDO});   // about_speedo
    if (!g_version.empty()) links.push_back({TRN(L"Check for updates"), B_UPD_CHECK});   // a version = an update channel
    if (g_packed) links.push_back({TRN(L"Uninstall"), B_UNINSTALL});
    float total = 0, gap = 26;
    for (auto& l : links) total += text_w(g.f_small, l.t);
    total += gap * (links.size() - 1);
    float lx = mid - total / 2, ly = ty + 34;
    for (size_t k = 0; k < links.size(); k++) {
        float w = text_w(g.f_small, TR(links[k].t));
        D2D1_RECT_F r = {lx, ly, lx + w + 2, ly + 20};
        D2D1_COLOR_F c = hot(H_BTN, links[k].id) ? g.p.gold : (g.light ? g.p.muted : col(0xbdb6a8));
        draw_text(g.f_small, TR(links[k].t), r, c);
        hit({r.left - 4, r.top - 2, r.right + 4, r.bottom + 2}, H_BTN, links[k].id);
        if (k + 1 < links.size())
            draw_text(g.f_small, L"\x00b7", {lx + w, ly, lx + w + gap, ly + 20}, g.light ? g.p.faint : col(0x8f897d), DWRITE_TEXT_ALIGNMENT_CENTER);
        lx += w + gap;
    }
    // About, centred in a row of its own under the links (user 3 Nov 2026)
    std::wstring ab = TR(L"About");
    float aw = text_w(g.f_small, ab);
    D2D1_RECT_F ar = {mid - aw / 2 - 1, ly + 26, mid + aw / 2 + 1, ly + 46};
    draw_text(g.f_small, ab, ar, hot(H_BTN, B_ABOUT) ? g.p.gold : (g.light ? g.p.muted : col(0xbdb6a8)), DWRITE_TEXT_ALIGNMENT_CENTER);
    hit({ar.left - 6, ar.top - 2, ar.right + 6, ar.bottom + 2}, H_BTN, B_ABOUT);
}

// ---- What's New (Provincia's card: src/WelcomeScreen.js WhatsNew + WelcomeScreen.css .ws-entry / .ws-badge) from
// CHANGELOG.txt in the data folder: one block per zip ("29 Oct 2026, 23:00  (title)"), its "  Added - / New - /
// Changed - / Fixed - / Removed - / Improved - " items (4-space lines continue them) and "  - " notes. Opened by "What's
// new" under PLAY, and by itself once after an update: the entries above the one whats_new_seen.txt names.
struct NewsItem { int type; std::wstring text; };   // 0 note, 1 new, 2 fix, 3 changed, 4 removed, 5 improved
struct NewsEntry { std::wstring when, title; std::vector<NewsItem> items; };
static std::vector<NewsEntry> g_news, g_upd_news;

static std::vector<NewsEntry> parse_news(const std::wstring& text) {
    std::vector<NewsEntry> g_news;   // (the name the parser was written with)
    static const struct { const wchar_t* lead; int type; } LEADS[] = {
        {L"Added - ", 1}, {L"New - ", 1}, {L"Fixed - ", 2}, {L"Changed - ", 3}, {L"Removed - ", 4}, {L"Improved - ", 5}, {L"- ", 0}};
    for (auto l : split(text, L'\n')) {
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        if (l.empty()) continue;
        if (iswdigit(l[0]) && l.find(L" 20") != std::wstring::npos) {   // "29 Oct 2026, 23:00  (title)"
            NewsEntry e;
            size_t p = l.find(L"  (");
            e.when = trim(p == std::wstring::npos ? l : l.substr(0, p));
            if (p != std::wstring::npos) {
                e.title = l.substr(p + 3);
                if (!e.title.empty() && e.title.back() == L')') e.title.pop_back();
            }
            g_news.push_back(e);
            continue;
        }
        if (g_news.empty()) continue;   // the file's own heading
        auto& items = g_news.back().items;
        if (l.compare(0, 4, L"    ") == 0 && !items.empty()) { items.back().text += L" " + trim(l); continue; }
        if (l.compare(0, 2, L"  ") != 0) continue;
        std::wstring t = trim(l);
        NewsItem it{0, t};
        for (auto& ld : LEADS)
            if (t.compare(0, wcslen(ld.lead), ld.lead) == 0) { it.type = ld.type; it.text = t.substr(wcslen(ld.lead)); break; }
        if (!it.text.empty()) it.text[0] = towupper(it.text[0]);
        items.push_back(it);
    }
    return g_news;
}

static void load_news() {
    g_news.clear();
    std::string raw;
    const l10n::Table* lt = l10n::current();
    if (!(lt && read_bytes(lt->dir + L"\\CHANGELOG.txt", raw)) && !read_bytes(g.dir + L"\\CHANGELOG.txt", raw)) return;
    if (raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw = raw.substr(3);
    g_news = parse_news(wide(raw));
    if (!g_version.empty()) {   // a versioned package (Speedo) shows its versions only: "29 Oct 2026, 23:55  (v0.1)"
        std::vector<NewsEntry> v;
        for (auto& e : g_news) if (e.title.size() > 1 && e.title[0] == L'v' && iswdigit(e.title[1])) v.push_back(e);
        g_news = v;
    }
}

static std::wstring news_key(const NewsEntry& e) { return e.when + L"  " + e.title; }

static void open_news(int count, bool auto_, bool upd = false) {
    const auto& list = upd ? g_upd_news : g_news;
    if (list.empty()) { note(upd ? TR(L"This update has no notes") : TRF(L"No CHANGELOG.txt in {1}", g.dir), true); return; }
    g.news_on = true;
    g.news_auto = auto_;
    g.news_upd = upd;
    g.news_count = count < 1 ? 1 : count > int(list.size()) ? int(list.size()) : count;
    g.news_scroll = 0;
    InvalidateRect(g.wnd, nullptr, FALSE);
}

// once after an update: what is new since the last start (nothing on the very first start)
static void news_after_update() {
    if (g_news.empty()) return;
    std::wstring path = g.dir + L"\\whats_new_seen.txt", top = news_key(g_news[0]);
    std::string seen;
    bool had = read_bytes(path, seen);
    std::wstring s = trim(wide(seen));
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n')) s.pop_back();
    if (!had || s != top) {
        std::string out = narrow(top) + "\r\n";
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) { fwrite(out.data(), 1, out.size(), f); fclose(f); }
    }
    if (!had || s == top) return;
    int k = 0;
    while (k < int(g_news.size()) && news_key(g_news[k]) != s) k++;
    open_news(k < int(g_news.size()) ? (k > 6 ? 6 : k) : 3, true);
}

// text with every [setting] in gold and semibold; returns the height it takes
static float rich_text(const std::wstring& t, float x, float y, float w, D2D1_COLOR_F c, bool draw) {
    IDWriteTextLayout* l = nullptr;
    if (FAILED(g.dw->CreateTextLayout(t.c_str(), UINT32(t.size()), g.f_wrap, w, 4000, &l)) || !l) return 18;
    ID2D1SolidColorBrush* accent = nullptr;
    if (draw) g.rt->CreateSolidColorBrush(g.p.gold_text, &accent);
    for (size_t a = t.find(L'['); a != std::wstring::npos; a = t.find(L'[', a + 1)) {
        size_t b = t.find(L']', a);
        if (b == std::wstring::npos) break;
        DWRITE_TEXT_RANGE r{UINT32(a), UINT32(b - a + 1)};
        l->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, r);
        if (accent) l->SetDrawingEffect(accent, r);
    }
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    if (draw) {
        g.br->SetColor(c);
        g.rt->DrawTextLayout(D2D1::Point2F(x, y), l, g.br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    if (accent) accent->Release();
    l->Release();
    return m.height;
}

static void paint_news(float W, float H) {
    const auto& g_news = g.news_upd ? g_upd_news : ::ui::g_news;   // the changelog, or the offered update's notes
    fill_r({0, 0, W, H}, col(0x000000, g.light ? 0.25f : 0.5f));
    float cw = W - 40 > 640 ? 640 : W - 40, x = (W - cw) / 2;
    D2D1_RECT_F card = {x, 20, x + cw, H - 20};
    fill_rr({card.left, card.top + 6, card.right, card.bottom + 10}, 14, g.p.shadow);
    fill_rr(card, 14, g.light ? col(0xf8f2e4) : col(0x26292c));   // solid: nothing shows through
    stroke_rr(card, 14, fade(g.p.text, 0.06f));
    draw_text(g.f_title, TR(L"What's New"), {x + 28, card.top + 22, x + cw - 28, card.top + 52}, g.p.text);
    std::wstring sub = g.news_upd ? TRF(L"In the update: {1}", g.upd.name)
                     : g.news_auto ? TRF(L"Updated \x2014 {1}", g_news[0].when)
                     : !g_version.empty() ? TRF(L"You have {1} {2}", g.brand, shown_version(g_version)) : std::wstring(TR(L"The latest builds"));
    draw_text(g.f_small, sub, {x + 28, card.top + 52, x + cw - 28, card.top + 72}, fade(g.p.text, 0.6f));
    D2D1_RECT_F body = {x + 28, card.top + 84, x + cw - 24, card.bottom - 70};
    g.news_r = body;
    g.rt->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_ALIASED);
    static const struct { const wchar_t* t; UINT32 c; } BADGE[] = {
        {L"", 0}, {TRN(L"NEW"), 0x44aa99}, {TRN(L"FIX"), 0xcc6666}, {TRN(L"CHANGED"), 0xbbaa66}, {TRN(L"REMOVED"), 0x888888}, {TRN(L"IMPROVED"), 0x66aacc}};
    float col_w = 0;   // the badges' column: every text starts at the same place
    for (auto& bd : BADGE) col_w = (std::max)(col_w, text_w(g.f_badge, TR(bd.t)) + 22);
    float y = body.top - g.news_scroll, tw = body.right - 14 - (body.left + col_w);
    for (int k = 0; k < g.news_count; k++) {
        const NewsEntry& e = g_news[k];
        bool vis = y < body.bottom && y + 40 > body.top;
        if (vis) {
            float ww = text_w(g.f_head, e.when);
            draw_text(g.f_head, e.when, {body.left, y, body.left + ww + 4, y + 24}, g.p.text);
            draw_text(g.f_small, e.title, {body.left + ww + 12, y + 2, body.right - 10, y + 24}, fade(g.p.text, 0.45f));
        }
        y += 30;
        for (auto& it : e.items) {
            float tx = body.left + col_w, top = y;
            bool on = y < body.bottom && y + 200 > body.top;
            float h = rich_text(it.text, tx, y, tw, it.type ? g.p.text : g.p.muted, on);
            if (on && it.type) {
                float bw = text_w(g.f_badge, TR(BADGE[it.type].t)) + 14;
                D2D1_RECT_F b = {body.left, top + 2, body.left + bw, top + 19};
                fill_rr(b, 4, col(BADGE[it.type].c));
                draw_text(g.f_badge, TR(BADGE[it.type].t), b, col(0xffffff), DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (on) {
                g.br->SetColor(g.p.faint);
                g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(body.left + col_w - 12, top + 10), 2.f, 2.f), g.br);
            }
            y += (h > 19 ? h : 19) + 7;
        }
        y += 16;
    }
    float content = y + g.news_scroll - body.top;
    g.news_max = content > body.bottom - body.top ? content - (body.bottom - body.top) : 0;
    g.rt->PopAxisAlignedClip();
    if (g.news_max > 0) {   // Provincia's thin gold scrollbar
        float view = body.bottom - body.top, th = view * view / content;
        if (th < 30) th = 30;
        float ty = body.top + (view - th) * (g.news_scroll / g.news_max);
        fill_rr({body.right + 6, body.top, body.right + 10, body.bottom}, 2, fade(g.p.text, 0.05f));
        fill_rr({body.right + 6, ty, body.right + 10, ty + th}, 2, fade(col(0xb7893a), 0.75f));
    }
    std::wstring lb = TR(L"Continue");
    float bw = text_w(g.f_btn, lb) + 44;
    D2D1_RECT_F b = {card.right - 24 - bw, card.bottom - 54, card.right - 24, card.bottom - 20};
    fill_rr(b, 8, hot(H_BTN, B_NEWS_CLOSE) ? col(0xe8b65a) : g.p.gold);
    draw_text(g.f_btn, lb, b, g.p.on_gold, DWRITE_TEXT_ALIGNMENT_CENTER);
    hit(b, H_BTN, B_NEWS_CLOSE);
}

// A big red heart (the About card), size s wide with its top at top, then "Slava Ukraini!" under it. Drawn as a
// path - an emoji would need a colour-font device context and comes out grey in WIC pictures.
static void draw_heart(float cx, float top, float s, float left, float right) {
    ID2D1PathGeometry* geo = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(g.d2d->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
        float k = s / 100.f, x0 = cx - s / 2, y0 = top - 6 * k;   // the curves start ~6 % below the box top
        auto P = [&](float x, float y) { return D2D1::Point2F(x0 + x * k, y0 + y * k); };
        sink->BeginFigure(P(50, 30), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(D2D1::BezierSegment(P(50, 0), P(0, 0), P(0, 30)));
        sink->AddBezier(D2D1::BezierSegment(P(0, 60), P(50, 80), P(50, 100)));
        sink->AddBezier(D2D1::BezierSegment(P(50, 80), P(100, 60), P(100, 30)));
        sink->AddBezier(D2D1::BezierSegment(P(100, 0), P(50, 0), P(50, 30)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        g.br->SetColor(col(0xe0303a));   // flat: one red, no shadow or shine (user 3 Nov 2026)
        g.rt->FillGeometry(geo, g.br);
    }
    if (sink) sink->Release();
    if (geo) geo->Release();
    draw_text(g.f_title, L"Slava Ukraini!", {left, top + s + 8, right, top + s + 38}, g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void paint_modal(float W, float H) {
    fill_r({0, 0, W, H}, col(0x000000, g.light ? 0.25f : 0.5f));
    float cw = g.modal.chips.empty() ? 460.f : 580.f, x = (W - cw) / 2;
    float th = text_h(g.f_wrap, g.modal.text, cw - 56);
    const int chip_cols = 3, chip_rows = (int(g.modal.chips.size()) + chip_cols - 1) / chip_cols;
    const float chips_h = g.modal.chips.empty() ? 0.f : 12.f + 34.f * chip_rows;
    float hh = g.modal.heart ? 136.f : 0.f;   // the heart and its line
    const float sw_h = g.modal.switches.empty() ? 0.f : 10.f + 38.f * g.modal.switches.size();   // the switches' rows
    float ch = 70 + th + hh + sw_h + chips_h + 74, y = (H - ch) / 2;
    D2D1_RECT_F card = {x, y, x + cw, y + ch};
    fill_rr({card.left, card.top + 6, card.right, card.bottom + 10}, 14, g.p.shadow);
    fill_rr(card, 14, g.p.raised);
    stroke_rr(card, 14, fade(g.p.text, 0.06f));
    draw_text(g.f_title, g.modal.title, {x + 28, y + 22, x + cw - 28, y + 50}, g.p.text);
    draw_text(g.f_wrap, g.modal.text, {x + 28, y + 58, x + cw - 28, y + 60 + th}, g.p.muted);
    if (g.modal.heart) draw_heart(x + cw / 2, y + 60 + th + 14, 80, x, x + cw);
    for (size_t k = 0; k < g.modal.switches.size(); k++) {   // a switch and its label per row, as in the settings list
        const float ry = y + 60 + th + hh + 10 + 38.f * k;
        D2D1_RECT_F tg = {x + 28, ry + 7, x + 28 + 38, ry + 27};
        const bool h_ = hot(H_MODAL, 1, int(k));
        draw_toggle(tg, g.modal.switches[k].on, h_, 1.f);
        draw_text(g.f_side, g.modal.switches[k].label, {tg.right + 12, ry, x + cw - 28, ry + 34}, g.p.text);
        hit({tg.left - 4, ry, x + cw - 28, ry + 34}, H_MODAL, 1, int(k));
    }
    if (!g.modal.chips.empty()) {   // the languages: three to a row, the picked one gold
        const float cwid = (cw - 56 - 8.f * (chip_cols - 1)) / chip_cols, top = y + 60 + th + hh + sw_h + 12;
        for (size_t k = 0; k < g.modal.chips.size(); k++) {
            const float cx0 = x + 28 + (cwid + 8) * float(k % chip_cols), cy0 = top + 34.f * float(k / chip_cols);
            D2D1_RECT_F c = {cx0, cy0, cx0 + cwid, cy0 + 28};
            const bool on = int(k) == g.modal.chip_sel;
            if (on) fill_rr(c, 8, g.p.gold);
            else fill_rr(c, 8, fade(g.p.text, hot(H_MODAL, 2, int(k)) ? 0.16f : 0.07f));
            draw_text(g.f_pill, g.modal.chips[k], c, on ? g.p.on_gold : g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            hit(c, H_MODAL, 2, int(k));
        }
    }
    float bx = x + cw - 24, by = card.bottom - 56;
    for (size_t k = 0; k < g.modal.buttons.size(); k++) {
        bool prim = k == 0;
        float w = text_w(g.f_btn, g.modal.buttons[k]) + (prim ? 44 : 28);
        D2D1_RECT_F b = {bx - w, by, bx, by + 34};
        bool h_ = hot(H_MODAL, -1, int(k));
        if (prim) fill_rr(b, 8, h_ ? col(0xe8b65a) : g.p.gold);
        else fill_rr(b, 8, fade(g.p.text, h_ ? 0.16f : 0.09f));
        draw_text(g.f_btn, g.modal.buttons[k], b, prim ? g.p.on_gold : g.p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        hit(b, H_MODAL, -1, int(k));
        bx -= w + 8;
    }
}

static void paint_all() {
    D2D1_SIZE_F sz = g.rt->GetSize();
    float W = sz.width, H = sz.height;
    g.hits.clear();
    g.rt->BeginDraw();
    g.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g.rt->Clear(g.light ? col(0xd8cfb8) : col(0x181a1b));
    if (g.marble) { g.rt->FillRectangle(D2D1::RectF(0, 0, W, H), g.marble); fill_r({0, 0, W, H}, g.p.veil); }
    if (g.session) paint_session(W, H);
    else if (!g.full) paint_simple(W, H);
    else {
        paint_header(W);
        float top = 66, bottom = H - 66;
        D2D1_RECT_F side = {22, top, 22 + 236, bottom};
        g.side_r = side;
        paint_sidebar(side);
        float tip_h = (std::min)((bottom - top) * 0.4f, (std::max)(118.f, tip_need(W - 22 - side.right - 14)));
        D2D1_RECT_F list = {side.right + 14, top, W - 22, bottom - tip_h - 12};
        paint_list(list);
        paint_tip({list.left, bottom - tip_h, list.right, bottom});
        paint_footer(W, H);
    }
    if (g.news_on) { g.hits.clear(); paint_news(W, H); }
    if (g.modal.on) { g.hits.clear(); paint_modal(W, H); }
    HRESULT hr = g.rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET && g.hwnd_rt) {
        g.hwnd_rt->Release(); g.hwnd_rt = nullptr; g.rt = nullptr;
    }
}

static void place_editors();

static bool make_hwnd_target() {
    if (g.hwnd_rt) return true;
    RECT c;
    GetClientRect(g.wnd, &c);
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_UNKNOWN), float(g.dpi), float(g.dpi));
    if (FAILED(g.d2d->CreateHwndRenderTarget(rp, D2D1::HwndRenderTargetProperties(g.wnd, D2D1::SizeU(c.right, c.bottom)), &g.hwnd_rt)))
        return false;
    g.rt = g.hwnd_rt;
    target_resources();
    return true;
}

static void dump_hits() {   // --offscreen: where each clickable thing was drawn (pixels), for the test driver
    FILE* f = nullptr;
    if (_wfopen_s(&f, (g.dir + L"\\ui_hits.tsv.new").c_str(), L"wb") != 0 || !f) return;
    float k = g.dpi / 96.f;
    for (auto& h : g.hits)
        fprintf(f, "%d\t%d\t%d\t%d\t%d\t%d\t%d\n", h.kind, h.idx, h.sub, int(h.r.left * k), int(h.r.top * k),
                int(h.r.right * k), int(h.r.bottom * k));
    fprintf(f, "pending\t%d\ttarget\t%d\tmodal\t%d\tsession\t%d\trep\t%d\tphase\t%d\tsteps\t%d,%d,%d,%d\tupd\t%d\tnote\t%s\n",
            pending_count(), g.target, int(g.modal.on), int(g.session), int(g.rep_hidden), g.rep_phase, g.steps[0].state,
            g.steps[1].state, g.steps[2].state, g.steps[3].state, g.upd_state, narrow(g.note).c_str());
    fclose(f);
    MoveFileExW((g.dir + L"\\ui_hits.tsv.new").c_str(), (g.dir + L"\\ui_hits.tsv").c_str(), MOVEFILE_REPLACE_EXISTING);
}

static void paint_window() {
    if (!make_hwnd_target()) return;
    paint_all();
    place_editors();
    if (g.test) dump_hits();
}

// ---- EDIT controls on the drawn frames
static float dip(int px) { return px * 96.f / g.dpi; }
static int px(float d) { return int(std::lround(d * g.dpi / 96.f)); }

static void edit_fonts() {
    if (g.edit_font) DeleteObject(g.edit_font);
    if (g.mono_font) DeleteObject(g.mono_font);
    g.edit_font = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g.mono_font = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
    if (g.search) SendMessageW(g.search, WM_SETFONT, WPARAM(g.edit_font), TRUE);
    if (g.editor) SendMessageW(g.editor, WM_SETFONT, WPARAM(g.mono_font), TRUE);
}

static void place_editors() {
    RECT c;
    GetClientRect(g.wnd, &c);
    float W = dip(c.right);
    D2D1_RECT_F sr = {W - 22 - 270 + 32, 17, W - 22 - 10, 49};
    int eh = px(18);
    int ey = px((sr.top + sr.bottom) / 2) - eh / 2;
    SetWindowPos(g.search, nullptr, px(sr.left), ey, px(sr.right) - px(sr.left), eh,
                 SWP_NOZORDER | SWP_NOACTIVATE | (g.full ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (g.name_edit) {
        bool vis = !g.session && !g.full && name_asked();
        D2D1_RECT_F r = g.name_r;
        int h = px(18);
        SetWindowPos(g.name_edit, nullptr, px(r.left + 14), px((r.top + r.bottom) / 2) - h / 2, px(r.right - r.left - 28), h,
                     SWP_NOZORDER | SWP_NOACTIVATE | (vis ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    if (g.editor) {
        D2D1_RECT_F r = g.value_r;
        bool vis = r.bottom > g.list_r.top && r.top < g.list_r.bottom;
        int h = px(18);
        SetWindowPos(g.editor, HWND_TOP, px(r.left + 10), px((r.top + r.bottom) / 2) - h / 2, px(r.right - r.left - 20), h,
                     SWP_NOACTIVATE | (vis ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
}

static void end_edit(bool commit) {
    if (!g.editor) return;
    HWND ed = g.editor;
    g.editor = nullptr;
    int idx = g.edit_idx;
    g.edit_idx = -1;
    if (commit && idx >= 0) {
        Setting& s = g_set[idx];
        int n = GetWindowTextLengthW(ed);
        std::wstring b(n + 1, L'\0');
        GetWindowTextW(ed, &b[0], n + 1);
        b.resize(n);
        std::wstring v = trim(b), why;
        Mark m;
        if (v != shown(s, &m)) {
            if (valid(s, v, why, mod_mode())) set_value(s, v);
            else note(why, true);
        }
    }
    DestroyWindow(ed);
    SetFocus(g.wnd);
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) {
        PostMessageW(g.wnd, WM_ENDEDIT, wp != VK_ESCAPE, LPARAM(h));
        return 0;
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27 || wp == L'\t')) return 0;
    return DefSubclassProc(h, msg, wp, lp);
}

static LRESULT CALLBACK search_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { SetWindowTextW(h, L""); SetFocus(g.wnd); return 0; }
    if (msg == WM_KEYDOWN && (wp == VK_DOWN || wp == VK_RETURN)) {   // into the list
        SetFocus(g.wnd);
        for (auto& r : g.rows) if (!r.header) { g.sel = r.idx; scroll_into_view(r.idx); break; }
        InvalidateRect(g.wnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27)) return 0;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) { g.search_focus = msg == WM_SETFOCUS; InvalidateRect(g.wnd, nullptr, FALSE); }
    return DefSubclassProc(h, msg, wp, lp);
}

static void save_name() {
    int n = GetWindowTextLengthW(g.name_edit);
    std::wstring b(n + 1, L'\0');
    GetWindowTextW(g.name_edit, &b[0], n + 1);
    b.resize(n);
    std::wstring t = trim(b);
    if (t.empty()) { note(TR(L"Enter your name on the RIS Discord server"), true); return; }
    if (!set_reporter_name(g.dir, t)) { note(TR(L"Could not save the name for the crash reporter"), true); return; }
    g.rep_name = t;
    g.rep_named = true;
    g.editing_name = false;
    note(TRF(L"Crash reports are tagged: {1}", t));
    SetFocus(g.wnd);
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static LRESULT CALLBACK name_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { save_name(); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE && g.rep_named) { g.editing_name = false; SetFocus(g.wnd); InvalidateRect(g.wnd, nullptr, FALSE); return 0; }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27)) return 0;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(g.wnd, nullptr, FALSE);
    return DefSubclassProc(h, msg, wp, lp);
}

// a "range" row's value from the mouse x on its track (g.slider_r), snapped to the step
static void slider_to(float x) {
    if (g.slider_idx < 0 || size_t(g.slider_idx) >= g_set.size()) return;
    Setting& s = g_set[g.slider_idx];
    if (s.choices.size() < 3) return;
    const int lo = _wtoi(s.choices[0].c_str()), hi = _wtoi(s.choices[1].c_str());
    int step = _wtoi(s.choices[2].c_str());
    if (step < 1) step = 1;
    const float w = g.slider_r.right - g.slider_r.left;
    float f = w > 0 ? (x - g.slider_r.left) / w : 0.f;
    f = f < 0 ? 0 : f > 1 ? 1 : f;
    int v = lo + int(roundf(f * float(hi - lo) / float(step))) * step;
    if (v > hi) v = hi;
    Mark m;
    if (_wtoi(shown(s, &m).c_str()) != v || shown(s, &m).empty()) set_value(s, std::to_wstring(v));
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static void begin_edit(int idx) {
    end_edit(true);
    Setting& s = g_set[idx];
    if (!editable(s)) { note(TRF(L"{1} is switched off by the speed-ups-only mode here", s.key), true); return; }
    g.sel = idx;
    if (s.kind == L"bool") { set_value(s, checked(s) ? s.choices[1] : s.choices[0]); InvalidateRect(g.wnd, nullptr, FALSE); return; }
    if (s.kind == L"choice") {   // the next choice
        Mark m;
        std::wstring v = shown(s, &m);
        size_t k = 0;
        while (k < s.choices.size() && !ieq(s.choices[k], v)) k++;
        set_value(s, s.choices[(k + 1) % s.choices.size()]);
        InvalidateRect(g.wnd, nullptr, FALSE);
        return;
    }
    scroll_into_view(idx);
    g.scroll = g.scroll_to;
    Mark m;
    std::wstring v = shown(s, &m);
    g.edit_idx = idx;
    g.editor = CreateWindowExW(0, L"EDIT", v.c_str(), WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, g.wnd, HMENU(INT_PTR(ID_EDITOR)),
                               nullptr, nullptr);
    SendMessageW(g.editor, WM_SETFONT, WPARAM(g.mono_font), TRUE);
    SetWindowSubclass(g.editor, edit_proc, 1, 0);
    paint_window();   // places it on its value box
    UpdateWindow(g.wnd);
    ShowWindow(g.editor, SW_SHOW);
    SetFocus(g.editor);
    SendMessageW(g.editor, EM_SETSEL, 0, -1);
}

// ---- actions
static void ask(const std::wstring& title, const std::wstring& text, std::vector<std::wstring> buttons, std::function<void(int)> done) {
    end_edit(true);
    g.modal.on = true;
    g.modal.title = title;
    g.modal.text = text;
    g.modal.buttons = std::move(buttons);
    g.modal.done = std::move(done);
    g.modal.switches.clear();   // a card that has them sets them after ask()
    InvalidateRect(g.wnd, nullptr, FALSE);
}
// ---- community translations (translate.inc): the language row's three buttons
static int g_modal_chip = -1;   // the language picked on the card that has just been answered
// The row's pills again (a folder came or went, a translation's share changed).
static void refresh_language_row() {
    if (Setting* s = by_key(L"language")) language_choices(*s, g.dir);
    g.fit.clear();
    InvalidateRect(g.wnd, nullptr, FALSE);
}
// the folder the language row is on, as the launcher would use it ("" = auto without a translation for Windows, or English)
static std::wstring tr_selected_code() {
    Setting* s = by_key(L"language");
    if (!s) return L"";
    Mark m;
    std::wstring c = l10n::resolve(tr_root(g.dir), shown(*s, &m));
    return l10n::blocked_code(c) ? L"" : c;
}
static void open_in_explorer(const std::wstring& path, bool select) {
    if (g.test) return;   // tests and pictures never open a window
    if (select) ShellExecuteW(g.wnd, L"open", L"explorer.exe", (L"/select,\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else ShellExecuteW(g.wnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static void translate_make_card() {
    std::vector<std::wstring> chips;
    for (int i = 0; i < TR_LANG_COUNT; i++) chips.push_back(TR_LANGS[i].name);
    ask(TR(L"Make a translation"),
        TR(L"Pick the language. A folder lang\\<code> is made from the English texts with a short how-to, and opens in Explorer. "
           L"Translate the text after the = on each line, then pick the language on the language row and press Save."),
        {TR(L"Make"), TR(L"Cancel")}, [](int k) {
            if (k != 0) return;
            const int c = g_modal_chip;
            if (c < 0 || c >= TR_LANG_COUNT) { note(TR(L"Pick a language first."), true); translate_make_card(); return; }
            bool existed = false;
            const std::wstring err = tr_make(g.dir, TR_LANGS[c], existed);
            if (!err.empty()) { ask(TR(L"Make a translation"), err, {TR(L"OK")}, nullptr); return; }
            refresh_language_row();
            open_in_explorer(tr_root(g.dir) + L"\\" + TR_LANGS[c].code, false);
            note(existed ? TRF(L"lang\\{1} is there already: opened.", TR_LANGS[c].code)
                         : TRF(L"Made lang\\{1}: translate ui.txt and settings.txt.", TR_LANGS[c].code));
        });
    g.modal.chips = chips;
    g.modal.chip_sel = tr_guess_lang();
}
static void translate_added(TrStaged st) {
    TrStats stats;
    const std::wstring err = tr_commit(g.dir, st, stats);
    if (!err.empty()) { ask(TR(L"Add a translation"), err, {TR(L"OK")}, nullptr); return; }
    refresh_language_row();
    ask(TR(L"Add a translation"), tr_report(st, stats), {TR(L"OK")}, nullptr);
}
static void translate_add_card() {
    ask(TR(L"Add a translation"),
        TR(L"Pick a translation someone shared with you: the .zip, or the folder it was unpacked to. It needs a ui.txt with an @language line."),
        {TR(L"Choose zip..."), TR(L"Choose folder..."), TR(L"Cancel")}, [](int k) {
            std::wstring picked;
            if (k == 0) {
                wchar_t file[MAX_PATH] = L"";
                OPENFILENAMEW of{}; of.lStructSize = sizeof of; of.hwndOwner = g.wnd;
                of.lpstrFilter = L"Zip (*.zip)\0*.zip\0";
                of.lpstrFile = file; of.nMaxFile = MAX_PATH; of.lpstrTitle = TR(L"Choose a translation (.zip)");
                of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                if (!GetOpenFileNameW(&of)) return;
                picked = file;
            } else if (k == 1) {
                IFileOpenDialog* d = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
                    DWORD o = 0;
                    d->GetOptions(&o);
                    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                    d->SetTitle(TR(L"Choose a translation (its folder)"));
                    IShellItem* it = nullptr;
                    if (SUCCEEDED(d->Show(g.wnd)) && SUCCEEDED(d->GetResult(&it))) {
                        PWSTR p = nullptr;
                        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { picked = p; CoTaskMemFree(p); }
                        it->Release();
                    }
                    d->Release();
                }
            }
            if (picked.empty()) return;
            TrStaged st = tr_stage(picked);
            if (!st.err.empty()) { tr_discard(st); ask(TR(L"Add a translation"), st.err, {TR(L"OK")}, nullptr); return; }
            if (!tr_exists(g.dir, st)) { translate_added(st); return; }
            ask(TR(L"Replace a translation?"),
                TRF(L"lang\\{1} is there already. Adding this one ({2}) replaces its files; the old files are kept as .bak.", st.code, st.name),
                {TR(L"Replace"), TR(L"Cancel")}, [st](int k2) mutable {
                    if (k2 != 0) { tr_discard(st); return; }
                    translate_added(st);
                });
        });
}
static void translate_share() {
    const std::wstring code = tr_selected_code();
    std::wstring zip;
    const std::wstring err = tr_share(g.dir, code, L"", zip);
    if (!err.empty()) { note(err, true); return; }
    open_in_explorer(zip, true);
    note(TRF(L"Saved {1} on your Desktop.", zip.substr(zip.find_last_of(L'\\') + 1)));
}

// the dlss5 setting as the list shows it (unsaved edit included)
static Setting* dlss5_setting() { return by_key(L"dlss5"); }
static bool dlss5_on() { Setting* s = dlss5_setting(); Mark m; return s && ieq(shown(*s, &m), L"on"); }
// The DLSS 5 card (the footer's "DLSS 5: on / off" button): a switch turns DLSS 5 on and off, as the ReShade card does
// (user 22 Nov 2026: the on / off button "removed the way to link to the dlss dll ... it needs to combine the old button
// with the new one"); it says what is in place and has the two ways to add NVIDIA's nvngx_dlssnr.dll (dlss5.inc). Only
// files with a valid NVIDIA Corporation signature are ever taken. The switch flips the dlss5 setting like its row does
// (PLAY / Save saves it).
static void dlss5_card() {
    std::wstring text = dlss5_status(g.dir) + L"\n\n" +
        TRF(L"DLSS 5 (setting dlss5, Upscaler group) needs NVIDIA's nvngx_dlssnr.dll. {1}"
            L" does not ship it: it is copied from a game of yours that has DLSS 5, such as Hogwarts Legacy. Only files signed by"
            L" NVIDIA are taken. NVIDIA supports DLSS 5 on RTX 50 cards; at 4K it costs about half the frame rate.", g_brand);
    ask(L"DLSS 5", text, {TR(L"Find in my games"), TR(L"Choose file..."), TR(L"Close")}, [](int k) {
        std::wstring m; bool ok = false;
        if (k == 0) {
            HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
            m = dlss5_from_games(g.dir, ok);
            SetCursor(old);
        } else if (k == 1) {
            wchar_t file[MAX_PATH] = L"nvngx_dlssnr.dll";
            OPENFILENAMEW of{}; of.lStructSize = sizeof of; of.hwndOwner = g.wnd;
            of.lpstrFilter = L"NVIDIA DLSS 5 (nvngx_dlssnr.dll)\0nvngx_dlssnr.dll\0All DLL files\0*.dll\0";
            of.lpstrFile = file; of.nMaxFile = MAX_PATH; of.lpstrTitle = TR(L"Choose nvngx_dlssnr.dll (signed by NVIDIA)");
            of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&of)) return;
            std::wstring v;
            m = dlss5_take(g.dir, file, v);
            ok = m.empty();
            if (ok) m = TRF(L"Copied nvngx_dlssnr.dll {1} (signed by NVIDIA).", v);
        } else return;
        ask(L"DLSS 5", m + L"\n\n" + dlss5_status(g.dir), {TR(L"OK")}, [](int) { dlss5_card(); });   // back to the card
    });
    Setting* s = dlss5_setting();
    if (s && editable(*s))
        g.modal.switches = {{L"DLSS 5", dlss5_on(), [](bool want) {
            if (Setting* d = dlss5_setting()) set_value(*d, want ? L"on" : L"off");
            if (!g.modal.switches.empty()) g.modal.switches[0].on = dlss5_on();
        }}};
}
// The "ReShade" card (reshade.inc): ReShade's add-on build in the game folder, turned on (downloaded from reshade.me and
// installed in one click the first time), upgraded when reshade.me has a newer one (the player decides), and off (put
// aside, nothing deleted). A ReShade (or dxgi.dll) the player has from elsewhere is only reported, never touched.
static std::wstring g_rs_latest;        // the newest ReShade on reshade.me, "" = not known (yet)
static bool g_rs_checking = false, g_rs_busy = false;
static bool g_rs_checked = false;   // a check finished this session (g_rs_latest empty = reshade.me could not be read)
static bool g_rs_card = false;      // the open modal is the ReShade card itself (refreshed when the check answers)
static std::wstring g_rs_dl_ver;        // the version being downloaded (the card's progress line)
static bool g_ris_dl = false;           // the download running is the RIS graphics (ris_run_install), not ReShade
static bool g_ris_quiet = false;        // ... started by itself at the launcher's start (ris_auto_update): no card, a note at the end
static RisLatest g_ris_latest;          // the newest RIS graphics commit on GitHub, commit "" = not known (yet)
static bool g_ris_checking = false, g_ris_checked = false;
static void ris_check_latest(bool at_start) {   // GitHub asked on a thread; WM_RIS_LATEST brings the answer
    if (g_ris_checking) return;
    g_ris_checking = true;
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        std::wstring e;
        RisLatest* v = new RisLatest(ris_latest(e));
        if (!g.wnd || !PostMessageW(g.wnd, WM_RIS_LATEST, WPARAM(p != nullptr), LPARAM(v))) delete v;
        return 0;
    }, at_start ? reinterpret_cast<void*>(1) : nullptr, 0, nullptr);
    if (t) CloseHandle(t); else g_ris_checking = false;
}
static void reshade_card();
static void rs_check_latest(bool at_start) {   // reshade.me read on a thread; WM_RS_LATEST brings the answer
    if (g_rs_checking) return;
    g_rs_checking = true;
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        std::wstring e;
        std::wstring* v = new std::wstring(rs_latest(e));
        if (!g.wnd || !PostMessageW(g.wnd, WM_RS_LATEST, WPARAM(p != nullptr), LPARAM(v))) delete v;
        return 0;
    }, at_start ? reinterpret_cast<void*>(1) : nullptr, 0, nullptr);
    if (t) CloseHandle(t); else g_rs_checking = false;
}
// the download and install (version "" = the newest) on a thread of its own: the window keeps painting
static void rs_run_install(const std::wstring& game, const std::wstring& version) {
    if (g.game) { ask(L"ReShade", TR(L"Close the game first: its files are in use while it runs."), {TR(L"Close")}, [](int) {}); return; }
    if (g_rs_busy) return;   // one download at a time (its progress card is showing)
    g_rs_busy = true;
    g_rs_card = false;
    g_rs_dl_ver = version.empty() ? (g_rs_latest.empty() ? std::wstring(RS_KNOWN) : g_rs_latest) : version;
    ask(L"ReShade", TRF(L"Downloading ReShade {1} from reshade.me and installing it...", g_rs_dl_ver), {TR(L"Close")}, [](int) {});
    struct Job { std::wstring game, version; bool upgrade; };
    const bool upgrade = rs_state(game) == RS_ON;
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        Job* j = static_cast<Job*>(p);
        ULONGLONG last = 0;
        auto prog = [&last](unsigned long long got, unsigned long long total) {
            const ULONGLONG now = GetTickCount64();
            if (g.wnd && (now - last > 100 || got == total)) { last = now; PostMessageW(g.wnd, WM_RS_PROG, WPARAM(got >> 10), LPARAM(total >> 10)); }
        };
        const std::wstring m = j->upgrade ? rs_install(j->game, j->version, prog) : reshade_on(j->game, prog, j->version);
        std::wstring* msg = new std::wstring((m.empty() ? std::wstring(j->upgrade ? TR(L"Upgraded: the new ReShade loads at the game's next start.")
                                                                                  : TR(L"Turned on: it loads at the game's next start.")) : m));
        delete j;
        if (!g.wnd || !PostMessageW(g.wnd, WM_RS_DONE, 0, LPARAM(msg))) delete msg;
        return 0;
    }, new Job{game, g_rs_dl_ver, upgrade}, 0, nullptr);
    if (t) CloseHandle(t);
    else { g_rs_busy = false; ask(L"ReShade", TR(L"Could not start the download."), {TR(L"Close")}, [](int) {}); }
}
// the RIS graphics from GitHub (risaddon.inc ris_install) on a thread of its own, like rs_run_install: the window keeps
// painting, WM_RS_PROG / WM_RS_DONE bring its progress and end
static void ris_run_install(const std::wstring& game, bool update, bool quiet = false) {
    if (g.game) { if (!quiet) ask(L"ReShade", TR(L"Close the game first: its files are in use while it runs."), {TR(L"Close")}, [](int) {}); return; }
    if (g_rs_busy) return;
    g_rs_busy = true;
    g_ris_dl = true;
    g_ris_quiet = quiet;
    g_rs_card = false;
    if (quiet) note(TR(L"Updating the RIS graphics from GitHub..."));
    else ask(L"ReShade", TR(L"Downloading the RIS graphics from GitHub..."), {TR(L"Close")}, [](int) {});
    struct Job { std::wstring game; bool update; };
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        Job* j = static_cast<Job*>(p);
        ULONGLONG last = 0;
        auto prog = [&last](unsigned long long got, unsigned long long total) {
            const ULONGLONG now = GetTickCount64();
            if (g.wnd && (now - last > 100 || got == total)) { last = now; PostMessageW(g.wnd, WM_RS_PROG, WPARAM(got >> 10), LPARAM(total >> 10)); }
        };
        std::vector<std::wstring> kept;
        const std::wstring m = ris_install(j->game, &kept, prog);
        std::wstring done = j->update ? TR(L"RIS graphics updated: the new version loads at the game's next start.")
                                      : TR(L"RIS graphics turned on: they load at the game's next start (with ReShade).");
        if (m.empty() && !kept.empty()) done += L"\n" + TRF(L"Left as they are (changed since they were added): {1} file(s), e.g. {2}.", kept.size(), kept[0]);
        std::wstring* msg = new std::wstring(m.empty() ? done : m);
        delete j;
        if (!g.wnd || !PostMessageW(g.wnd, WM_RS_DONE, WPARAM(m.empty()), LPARAM(msg))) delete msg;
        return 0;
    }, new Job{game, update}, 0, nullptr);
    if (t) CloseHandle(t);
    else { g_rs_busy = false; g_ris_dl = false; ask(L"ReShade", TR(L"Could not start the download."), {TR(L"Close")}, [](int) {}); }
}
static void reshade_card() {
    const std::wstring game = rs_game_dir();
    const RsInfo info = rs_info(game);
    const RsState st = info.st;
    if (g_rs_busy) {
        g_rs_card = false;
        ask(L"ReShade", g_ris_dl ? std::wstring(TR(L"Downloading the RIS graphics from GitHub...")) : TRF(L"Downloading ReShade {1} from reshade.me...", g_rs_dl_ver), {TR(L"Close")}, [](int) {});
        return;
    }
    if (!g_rs_checked && st != RS_NO_GAME) rs_check_latest(false);
    const bool newer = st == RS_ON && !g_rs_latest.empty() && !info.version.empty() && ver_newer(g_rs_latest, info.version);
    std::wstring text = reshade_status(game, g_rs_latest);
    if (g_rs_checking) text += std::wstring(L"\n") + TR(L"Looking for a newer ReShade on reshade.me...");
    else if (g_rs_checked && g_rs_latest.empty()) text += std::wstring(L"\n") + TR(L"reshade.me could not be read just now (offline?): no update check.");
    text += L"\n\n" + TRF(L"ReShade adds screen effects to the game (its own menu: Home key in game). Download takes the newest ReShade"
            L" (add-on build) from reshade.me - only an installer signed by ReShade is used - and installs it into the game"
            L" folder; the switch turns it off and on (put aside, nothing deleted). {1} works with it either way.", g_brand);
    std::vector<std::wstring> b;
    std::vector<Modal::Switch> sw;
    if (st == RS_NONE) b.push_back(TR(L"Download ReShade"));   // nothing of ours to put back: from reshade.me
    if (newer) b.push_back(TRF(L"Upgrade to {1}", g_rs_latest));
    auto refuse_running = []() {
        if (!g.game) return false;
        ask(L"ReShade", TR(L"Close the game first: its files are in use while it runs."), {TR(L"Close")}, [](int) {});
        return true;
    };
    if (st == RS_ON || st == RS_OFF_STATE)
        sw.push_back({L"ReShade", st == RS_ON, [game, refuse_running](bool want) {   // a rename, at once
            if (refuse_running()) return;
            const std::wstring m = want ? reshade_on(game) : reshade_off(game);
            if (!m.empty()) { ask(L"ReShade", m + L"\n\n" + reshade_status(game, g_rs_latest), {TR(L"Close")}, [](int) {}); return; }
            reshade_card();
        }});
    // Swagger's RIS graphics add-on (risaddon.inc): beside ReShade from here, RR Turbo after 1.0 only
    if (ris_shown(g.dir) && st != RS_NO_GAME) {
        const RisInfo ri = ris_info(game);
        if (!g_ris_checked && ri.st != RIS_FOREIGN) ris_check_latest(false);
        text += L"\n\n" + std::wstring(TR(L"RIS graphics: Swagger's ReShade add-on with engine lighting fixes, trueSKY sky and weather (cloud shadows,"
                L" rainbows, lightning) and battlefield effects (blood, stuck arrows, trees in the wind), downloaded from his"
                L" GitHub. Settings in game: Home key, RIS window.")) + L"\n" + ris_status(game, g_ris_latest);
        if (g_ris_checking) text += std::wstring(L"\n") + TR(L"Looking for the newest RIS graphics on GitHub...");
        else if (g_ris_checked && g_ris_latest.commit.empty()) text += std::wstring(L"\n") + TR(L"GitHub could not be read just now (offline?): no update check.");
        const bool ready = ris_reshade_ready(game);   // the card's ReShade on, or a ReShade of the player's own
        if (ri.st == RIS_NONE && !ready) text += std::wstring(L" ") + TR(L"They need ReShade: download it here, or turn it on.");
        if (ri.st == RIS_NONE && ready) b.push_back(TR(L"Download RIS graphics"));
        if (ri.st == RIS_FOREIGN && ready) b.push_back(TR(L"Use GitHub's RIS graphics"));
        if (ris_update_ready(ri, g_ris_latest)) b.push_back(TR(L"Update RIS graphics"));
        if (ri.st == RIS_ON || ri.st == RIS_OFF_STATE)
            sw.push_back({TR(L"RIS graphics"), ri.st == RIS_ON, [game, refuse_running](bool want) {   // a rename, at once
                if (refuse_running()) return;
                const std::wstring m = want ? ris_on(game) : ris_off(game);
                if (!m.empty()) { ask(L"ReShade", m + L"\n\n" + ris_status(game, g_ris_latest), {TR(L"Close")}, [](int) {}); return; }
                reshade_card();
            }});
    }
    b.push_back(TR(L"Close"));
    ask(L"ReShade", text, b, [game, b, newer](int k) {
        g_rs_card = false;
        if (k < 0 || size_t(k) >= b.size()) return;
        const std::wstring& what = b[k];
        if (what == TR(L"Close")) return;
        if (what == TR(L"Download RIS graphics") || what == TR(L"Update RIS graphics")) { ris_run_install(game, what == TR(L"Update RIS graphics")); return; }
        if (what == TR(L"Use GitHub's RIS graphics")) {   // the player's own add-on put aside (renamed, kept), then ours downloaded
            const RisInfo ri = ris_info(game);
            ask(TR(L"Use GitHub's RIS graphics"),
                TRF(L"Your {1} is renamed to {1}.rrturbo-yours: it stays in the game folder, but"
                    L" ReShade no longer loads it. Then the RIS graphics are downloaded from Swagger's GitHub (only the files you do"
                    L" not have yet) and kept up to date from there. Your ris_*.ini settings and any picture you changed stay as"
                    L" they are.\n\nTo go back to yours: turn the RIS graphics off here and rename your file back.", ri.foreign),
                {TR(L"Use GitHub's"), TR(L"Cancel")}, [game](int k) {
                    if (k != 0) return;
                    if (g.game) { ask(L"ReShade", TR(L"Close the game first: its files are in use while it runs."), {TR(L"Close")}, [](int) {}); return; }
                    const std::wstring m = ris_set_aside(game);
                    if (!m.empty()) { ask(L"ReShade", m, {TR(L"Close")}, [](int) {}); return; }
                    ris_run_install(game, false);
                });
            return;
        }
        if (what == TR(L"Download ReShade")) { rs_run_install(game, g_rs_latest); return; }
        if (newer && what == TRF(L"Upgrade to {1}", g_rs_latest)) { rs_run_install(game, g_rs_latest); return; }
    });
    g.modal.switches = std::move(sw);
    g_rs_card = true;
}
// at the launcher's start, when the RIS graphics from here are installed and GitHub has a newer commit: updated at once,
// without asking (user 12 Nov 2026: "auto update when he submits changes there"); only the changed files are downloaded.
// Not while a game runs (its files are in use): then the next start does it.
static void ris_auto_update() {
    const std::wstring game = rs_game_dir();
    const RisInfo ri = ris_info(game);
    if (!ris_shown(g.dir) || !ris_update_ready(ri, g_ris_latest) || g.game || find_game()) return;
    ris_run_install(game, true, true);
}
// at the launcher's start, when ReShade from here is installed and reshade.me has a newer one: asked once per version
// ("Not now" = [launcher] reshade_skip=<version> in rtwturbo_local.ini)
static void rs_offer_upgrade() {
    const std::wstring game = rs_game_dir();
    const RsInfo info = rs_info(game);
    if (info.st != RS_ON || g_rs_latest.empty() || info.version.empty() || !ver_newer(g_rs_latest, info.version)) return;
    if (launcher_key(g.dir, L"reshade_skip", L"") == g_rs_latest || g.modal.on || g.game) return;
    ask(TRF(L"ReShade {1} is out", g_rs_latest),
        TRF(L"A newer ReShade is on reshade.me: {1} (you have {2}, installed with this launcher).\n\n"
            L"Upgrade now? It is downloaded from reshade.me, checked (signed by ReShade) and put in place of the old one; your"
            L" ReShade settings and shaders stay. The ReShade button in the Modder settings can do it later too.", g_rs_latest, info.version),
        {TR(L"Upgrade"), TR(L"Not now")}, [game](int k) {
            if (k == 0) { rs_run_install(game, g_rs_latest); return; }
            IniText f;
            f.load(g.local_ini);
            f.set(L"launcher", L"reshade_skip", g_rs_latest);
            DWORD e;
            f.save(&e);
        });
}
static bool g_doctor_pending = false;   // the install doctor's card waits for the card that is up (doctor_card)
static void doctor_card(bool shot = false);
static void modal_answer(int k) {
    auto done = g.modal.done;
    g_modal_chip = g.modal.chip_sel;
    g.modal = Modal{};
    InvalidateRect(g.wnd, nullptr, FALSE);
    if (done) done(k);
    if (g_doctor_pending && !g.modal.on) doctor_card();   // the install doctor waited for this card
}

// then() once the changes are saved or let go; nothing when the player cancels
static void with_saved(std::function<void()> then) {
    end_edit(true);
    if (!pending_count()) { then(); return; }
    int n = pending_count();
    wchar_t b[64];
    swprintf_s(b, L"%d", n);
    const std::wstring file = target_file().substr(target_file().find_last_of(L'\\') + 1);
    ask(TR(L"Unsaved changes"), n == 1 ? TRF(L"1 change to {1} is not saved yet. Save it first?", file)
                                       : TRF(L"{1} changes to {2} are not saved yet. Save them first?", b, file), {TR(L"Save"), TR(L"Don't save"), TR(L"Cancel")}, [then](int k) {
            if (k == 2) return;
            if (k == 0) { std::wstring e; if (!save_target(e)) { note(e, true); return; } }
            then();
        });
}

static void apply_target(int t) {
    g.target = t;
    g.sel = -1;
    g.scroll = g.scroll_to = 0;
    load_target();
    fill();
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static void pick_folder_target() {
    std::wstring picked;
    IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
        DWORD o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        d->SetTitle(L"The mod's folder (rtwturbo_mod.ini goes in it)");
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->Show(g.wnd)) && SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { picked = p; CoTaskMemFree(p); }
            it->Release();
        }
        d->Release();
    }
    if (picked.empty()) return;
    for (size_t i = 1; i < g.targets.size(); i++)
        if (ieq(g.targets[i].root, picked)) { apply_target(int(i)); return; }
    Target nt;
    nt.root = picked;
    nt.name = picked.substr(picked.find_last_of(L'\\') + 1);
    nt.mod = true;
    g.targets.push_back(nt);
    apply_target(int(g.targets.size()) - 1);
}

static void switch_target(int t) {
    if (t == g.target) return;
    with_saved([t] {
        if (t >= int(g.targets.size())) pick_folder_target();
        else apply_target(t);
    });
}

// The first start asks whether the RIS Crash Reporter may send reports (and with them the virtual player's battles,
// which it sends too); "Diagnostics: on/off" under PLAY asks again. The answer: [launcher] crash_reporter=on|off and
// diagnostics_asked=yes in rtwturbo_local.ini - this PC's file, never in a package (so an answer given in the dev
// RRTurbo/ folder cannot ship to everybody) and untouched by updates; it wins over rtwturbo.ini's crash_reporter
// (launcher_key in RRTurbo.cpp). Esc / closing the window = Don't send.
static void ask_diagnostics() {
    std::wstring t = TRF(L"When the game closes, the RIS Crash Reporter sends the RIS team a report on their Discord server: "
                         L"the game's logs, your {1} settings and log, your latest save, crash files if the "
                         L"game crashed, your Windows version, graphics card and Discord name.", g.brand);
    {   // the virtual player's battles go only while it is on (the v1.0 release ships vplayer=off)
        IniText f;
        std::wstring vp;
        f.load(g.ini);
        if (!g.speedo && f.get(L"rtwturbo", L"vplayer", vp) && !vp.empty() && !ieq(vp, L"off") && vp != L"0")
            t += std::wstring(L" ") + TR(L"Battles against the virtual player go with it (its battle log and the replay).");
    }
    t += std::wstring(L"\n\n") + TR(L"Don't send = nothing leaves this PC. \"Diagnostics\" under PLAY changes it.");
    ask(TR(L"Send diagnostics to the RIS team?"), t, {TR(L"Send"), TR(L"Don't send")}, [](int k) {
        IniText f;
        f.load(g.local_ini);
        f.set(L"launcher", L"crash_reporter", k == 0 ? L"on" : L"off");
        f.set(L"launcher", L"diagnostics_asked", L"yes");
        DWORD e;
        if (!f.save(&e)) { note(TR(L"Could not write ") + g.local_ini, true); return; }
        if (Setting* s = by_key(L"crash_reporter")) s->local_val = k == 0 ? L"on" : L"off";   // its row shows this PC's value
        g.crash_on = k == 0;
        g.diag_asked = true;
        note(k == 0 ? TR(L"Diagnostics on: the crash reporter starts with the game") : TR(L"Diagnostics off: nothing is sent"));
    });
}

// Speedo mode (user 3 Nov 2026: "speedo itself is just turbo with plenty of things turned off. so when you use that it
// should just turn off the turbo settings that speedo doesn't use"). Speedo = the speed-ups-only mode (the DLL turns
// NOT_SPEED off, settings.tsv's speed column) + Speedo's values for g_speedo_preset; the ~130 other keys Speedo's ini
// leaves out are parameters of features that mode already turns off. On: the player's values for the preset keys go to
// rtwturbo_local.ini [speedo_backup] (_absent = keys the player's ini did not have), Speedo's values into rtwturbo.ini
// (they differ from the shipped ones, so a mod's rtwturbo_mod.ini cannot turn them back on), [launcher] mode=speedo.
// Off: the backup comes back as it was.
static bool speedo_switch(bool on, std::wstring& err) {
    IniText main, local;
    main.load(g.ini);
    local.load(g.local_ini);
    DWORD e;
    if (on) {
        std::wstring absent;
        for (auto& kv : g_speedo_preset) {
            std::wstring v;
            if (main.get(L"rtwturbo", kv.first, v)) local.set(L"speedo_backup", kv.first, v);
            else absent += (absent.empty() ? L"" : L",") + kv.first;
        }
        local.set(L"speedo_backup", L"_absent", absent);
        local.set(L"launcher", L"mode", L"speedo");
        if (!local.save(&e)) { err = TR(L"Could not write ") + g.local_ini; return false; }   // the backup first
        for (auto& kv : g_speedo_preset) main.set(L"rtwturbo", kv.first, kv.second);
        if (!main.save(&e)) { err = TR(L"Could not write ") + g.ini; return false; }
    } else {
        std::wstring absent;
        local.get(L"speedo_backup", L"_absent", absent);
        auto gone = split(absent, L',');
        for (auto& kv : g_speedo_preset) {
            std::wstring v;
            bool was_absent = false;
            for (auto& a : gone) was_absent |= ieq(trim(a), kv.first);
            if (was_absent) main.remove(L"rtwturbo", kv.first);
            else if (local.get(L"speedo_backup", kv.first, v)) main.set(L"rtwturbo", kv.first, v);
            else if (Setting* s = by_key(kv.first)) main.set(L"rtwturbo", kv.first, s->shipped);   // newer preset key
        }
        if (!main.save(&e)) { err = TR(L"Could not write ") + g.ini; return false; }
        for (auto& kv : local.keys(L"speedo_backup")) local.remove(L"speedo_backup", kv.first);
        local.set(L"launcher", L"mode", L"turbo");
        if (!local.save(&e)) { err = TR(L"Could not write ") + g.local_ini; return false; }
    }
    g.speedo_mode = on;
    g.speed = g.speed_arg = on || g.speed_name;
    g.title = g.brand + (on ? TR(L" (Speedo mode)") : g.speed ? TR(L" (speed-ups only)") : L"") + TR(L" \x2014 settings");
    SetWindowTextW(g.wnd, g.title.c_str());
    load_target();
    fill();
    return true;
}

// "About" under the links (user 3 Nov 2026: "made by Wopper and Apple and in the nordic. also slava ukrain with a big
// red heart"); RR Turbo in Speedo too (user: "it should say Turbo, not speedo"), without Speedo's own version
static void about() {
    std::wstring t = TRF(L"{1} was made in the Nordics by Wopper and Apple.\n\nWith thanks to our (mostly) understanding "
                         L"partners.\n\nNot made by or affiliated with Feral Interactive, SEGA or Creative Assembly.",
                         L"RR Turbo" + (g_version.empty() || g.speedo ? std::wstring() : L" " + shown_version(g_version)));
    ask(TR(L"About RR Turbo"), t, {TR(L"Close")}, nullptr);
    g.modal.heart = true;
}

// User 20 Nov 2026 (1.1): "have turbo say what caused the crash on the next opening. Like if they ran out of memory".
// rtwturbo.dll writes last_crash.txt when the game dies (crashnote.cpp); shown once here, then renamed to
// last_crash_seen.txt (kept, so a player can still send it to us).
static void last_crash_card() {
    const std::wstring path = g.dir + L"\\last_crash.txt";
    std::string raw;
    if (!read_bytes(path, raw) || raw.empty()) return;
    MoveFileExW(path.c_str(), (g.dir + L"\\last_crash_seen.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    const crashcause::Note n = crashcause::parse(raw);
    if (!n.ok) return;
    ask(crashcause::title(n), crashcause::cause(n, g_brand), {TR(L"OK")}, nullptr);
}

// The install doctor's card (doctor.inc, 22 Nov 2026): what is wrong with the mod setup, before PLAY. At most 3
// findings on the card (it does not scroll); "Don't show these again" keeps their fingerprint in rtwturbo_local.ini
// ([launcher] install_doctor_seen), so the same findings stay quiet and new ones show. Never writes in a picture.
static doctor::Report g_doctor;
static void doctor_card(bool shot) {
    g_doctor_pending = false;
    const auto& f = g_doctor.found;
    if (f.empty()) return;
    std::wstring t;
    const size_t shown = (std::min)(f.size(), size_t(3));
    for (size_t i = 0; i < shown; i++) t += (i ? L"\n\n" : L"") + std::wstring(L"\x2022  ") + f[i].text;
    if (f.size() > shown) {
        wchar_t b[96];
        _snwprintf_s(b, _TRUNCATE, TR(L"\n\n...and %zu more, shown here once these are fixed."), f.size() - shown);
        t += b;
    }
    t += L"\n\n" + TRF(L"Nothing was changed: {1} only looks.", g.brand);
    ask(f[0].check == 5 ? std::wstring(TR(L"RR Turbo cannot save in its folder"))
        : f.size() == 1 ? std::wstring(TR(L"A problem in your mod setup")) : std::wstring(TR(L"Problems in your mod setup")), t, {TR(L"OK"), TR(L"Don't show these again")},
        shot ? std::function<void(int)>() : [](int k) {
            if (k != 1) return;
            IniText l;
            l.load(g.local_ini);
            l.set(L"launcher", L"install_doctor_seen", doctor::fingerprint(g_doctor));
            DWORD e;
            if (!l.save(&e)) note(TR(L"Could not write ") + g.local_ini, true);
            else note(TR(L"These mod setup notes stay hidden until something changes"));
        });
}
// at the window's start: the checks (read-only) on a thread - ~0.5 s for RIS's 60,000 files plus the game's 45,000 -
// so the window is up at once; WM_DOCTOR brings the report (doctor_found), then the card unless these findings were
// put away. Started after PLAY (the session view): no card.
static void doctor_at_start() {
    if (!doctor::enabled(g.dir)) return;
    struct Job { std::wstring dir; bool speed; };
    Job* j = new Job{g.dir, g.speed_arg || g.speedo};
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        Job* j = static_cast<Job*>(p);
        doctor::Report* r = new doctor::Report(doctor::check(j->dir, j->speed));
        delete j;
        if (!g.wnd || !PostMessageW(g.wnd, WM_DOCTOR, 0, LPARAM(r))) delete r;
        return 0;
    }, j, 0, nullptr);
    if (t) CloseHandle(t); else delete j;
}
static void doctor_found(doctor::Report* r) {
    g_doctor = *r;
    delete r;
    if (g_doctor.found.empty() || g.session || ieq(launcher_key(g.dir, L"install_doctor_seen", L""), doctor::fingerprint(g_doctor))) return;
    if (g.modal.on) g_doctor_pending = true;
    else doctor_card();
}

// "Speedo" under PLAY (RR Turbo only): what Speedo is, as its own ini says it (make_zip.speedo_ini), and the switch
static void about_speedo() {
    std::wstring what =
        std::wstring(TR(L"Speedo is the simpler version of RR Turbo, for playing the game as it is, only faster. It makes AI turns, "
        L"loading and saves faster, uses less memory, stops known crashes, keeps the AI from forgetting the armies it "
        L"set aside for an attack, sorts the choose-faction list by culture, draws the italic / bold text a mod marks "
        L"and upscales with DLSS / FSR. Nothing else in the game changes: no AI or campaign changes and no interface "
        L"changes.")) + L"\n\n";
    if (g.speedo_mode)
        ask(TR(L"Speedo mode is on"), what + TR(L"RR Turbo runs as Speedo now. Back to RR Turbo turns its other settings on "
            L"again, as you had them. Applies at the next game start."), {TR(L"Back to RR Turbo"), TR(L"Close")}, [](int k) {
                if (k != 0) return;
                std::wstring err;
                if (speedo_switch(false, err)) note(TR(L"Back to RR Turbo: every setting as you had it"));
                else note(err, true);
            });
    else
        ask(L"Speedo", what + TR(L"Switch to Speedo turns off every RR Turbo setting Speedo does not use, so PLAY starts "
            L"the game as Speedo would. Your own values are kept and come back with Back to RR Turbo (here, under "
            L"\"Speedo: on\"). Applies at the next game start."), {TR(L"Switch to Speedo"), TR(L"Close")}, [](int k) {
                if (k != 0) return;
                with_saved([] {
                    std::wstring err;
                    if (speedo_switch(true, err)) note(TR(L"Speedo mode: PLAY starts the game as Speedo"));
                    else note(err, true);
                });
            });
}

static void write_window_flag(bool on) {   // "Show this window at start": the player's ini, at once
    IniText f;
    f.load(g.ini);
    f.set(L"launcher", L"window", on ? L"on" : L"off");
    DWORD e;
    if (!f.save(&e)) { note(TR(L"Could not write ") + g.ini, true); return; }
    g.show_start = on;
    note(on ? TR(L"This window opens at every start") : TR(L"Next time the game starts at once (hold Shift to see this window)"));
    if (Setting* s = by_key(L"window")) { s->in_file = true; s->file = on ? L"on" : L"off"; s->pending = false; }
}

static void do_save() {
    end_edit(true);
    std::wstring e;
    if (!pending_count()) note(TR(L"Nothing to save"));
    else if (save_target(e)) note(TRF(L"Saved to {1}", target_file().substr(target_file().find_last_of(L'\\') + 1)));
    else note(e, true);
}

static void do_play() {
    if (g.session) return;
    end_edit(true);
    if (pending_count()) {
        std::wstring e;
        if (!save_target(e)) { note(e, true); return; }
    }
    if (name_asked() && g.name_edit && GetWindowTextLengthW(g.name_edit) > 0) save_name();   // typed, not saved yet
    if (g.test && !g.dry) { g.result = 1; DestroyWindow(g.wnd); return; }   // --offscreen tests never start a game
    start_session();
}

static void do_reset_all() {
    ask(mod_mode() ? TR(L"Clear this mod's settings?") : TR(L"Reset every setting?"),
        mod_mode() ? TR(L"Every setting is taken out of this mod's rtwturbo_mod.ini, so its players get the shipped values. "
                        L"Nothing is written until you Save.")
                   : TR(L"Every setting goes back to the value it ships with. Nothing is written until you Save."),
        {mod_mode() ? TR(L"Clear") : TR(L"Reset"), TR(L"Cancel")}, [](int k) {
            if (k != 0) return;
            for (auto& s : g_set) if (!hidden_row(s) && editable(s)) reset_row(s);
            InvalidateRect(g.wnd, nullptr, FALSE);
        });
}

static void more_menu() {
    HMENU m = CreatePopupMenu();
    for (int t : g.more_targets)
        AppendMenuW(m, MF_STRING | (t == g.target ? MF_CHECKED : 0), UINT_PTR(t + 1),
                    t >= int(g.targets.size()) ? L"A mod in another folder\x2026" : g.targets[t].name.c_str());
    POINT pt;
    GetCursorPos(&pt);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.wnd, nullptr);
    DestroyMenu(m);
    if (c > 0) switch_target(c - 1);
}

static void view_size(bool full, int& w, int& h) {
    w = px(full ? 1180.f : 560.f);
    h = px(full ? 800.f : 560.f);
}

static void set_view(bool full) {
    end_edit(true);
    g.full = full;
    RECT wr;
    GetWindowRect(g.wnd, &wr);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTONEAREST), &mi);
    RECT wa = mi.rcWork;
    int w, h;
    view_size(full, w, h);
    if (w > wa.right - wa.left) w = wa.right - wa.left;
    if (h > wa.bottom - wa.top) h = wa.bottom - wa.top;
    int cx = (wr.left + wr.right) / 2, cy = (wr.top + wr.bottom) / 2;
    int x = cx - w / 2, y = cy - h / 2;
    if (!g.test) {   // on the monitor
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
        if (x + w > wa.right) x = wa.right - w;
        if (y + h > wa.bottom) y = wa.bottom - h;
    }
    SetWindowPos(g.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    SetFocus(g.wnd);
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static void click(int kind, int idx, int sub) {
    if (g.modal.on) {
        if (kind == H_MODAL && idx == 1 && sub >= 0 && size_t(sub) < g.modal.switches.size()) {
            const auto flip = g.modal.switches[sub].flip;
            const bool want = !g.modal.switches[sub].on;
            if (flip) flip(want);
            InvalidateRect(g.wnd, nullptr, FALSE);
            return;
        }
        if (kind == H_MODAL && idx == 2 && sub >= 0 && size_t(sub) < g.modal.chips.size()) {
            g.modal.chip_sel = sub;
            InvalidateRect(g.wnd, nullptr, FALSE);
            return;
        }
        if (kind == H_MODAL) modal_answer(sub);
        return;
    }
    if (g.news_on && !(kind == H_BTN && idx == B_NEWS_CLOSE)) return;
    if (kind != H_VALUE) end_edit(true);
    switch (kind) {
    case H_TARGET: switch_target(idx); break;
    case H_MORE: more_menu(); break;
    case H_GROUP:
        for (auto& r : g.rows) if (r.header && r.idx == idx) { g.scroll_to = r.y; clamp_scroll(); SetTimer(g.wnd, T_ANIM, 15, nullptr); break; }
        break;
    case H_ROW: g.sel = idx; SetFocus(g.wnd); break;
    case H_TOGGLE: g.sel = idx; begin_edit(idx); break;
    case H_PILL: g.sel = idx; set_value(g_set[idx], g_set[idx].choices[sub]); break;
    case H_VALUE: g.sel = idx; if (g.edit_idx != idx) begin_edit(idx); break;
    case H_RESET: g.sel = idx; reset_row(g_set[idx]); break;
    case H_SHOWSTART: write_window_flag(!g.show_start); break;
    case H_SEARCH: SetFocus(g.search); break;
    case H_BTN:
        if (idx == B_SAVE) do_save();
        if (idx == B_PLAY) do_play();
        if (idx == B_RESET) do_reset_all();
        if (idx == B_DLSS5) dlss5_card();
        if (idx == B_RESHADE) reshade_card();
        if (idx == B_TR_MAKE) translate_make_card();
        if (idx == B_TR_ADD) translate_add_card();
        if (idx == B_TR_SHARE) translate_share();
        if (idx == B_FOLDER) {
            std::wstring f = target_file();
            if (exists(f)) ShellExecuteW(g.wnd, L"open", L"explorer.exe", (L"/select,\"" + f + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            else ShellExecuteW(g.wnd, L"open", f.substr(0, f.find_last_of(L'\\')).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        if (idx == B_MODDER && g.modders) set_view(true);
        if (idx == B_NEWS) open_news(10, false);
        if (idx == B_DIAG) ask_diagnostics();
        if (idx == B_SPEEDO) about_speedo();
        if (idx == B_ABOUT) about();
        if (idx == B_UPD_LATER) g.upd_state = 0;
        if (idx == B_UPD_CHECK && g.upd_state != 2 && g.upd_state != 3) {
            g.upd_state = 0;
            note(L"Checking for updates\x2026");
            HANDLE t = CreateThread(nullptr, 0, update_check_thread, reinterpret_cast<void*>(1), 0, nullptr);
            if (t) CloseHandle(t);
        }
        if (idx == B_UPD_NEWS) open_news(10, false, true);
        if (idx == B_UPD_GET && g.upd_state == 1) {
            g.upd_state = 2;
            g.upd_got = 0;
            g.upd_total = g.upd.size;
            HANDLE t = CreateThread(nullptr, 0, update_install_thread, nullptr, 0, nullptr);
            if (t) CloseHandle(t);
            else { g.upd_state = 4; g.upd_err = TR(L"could not start the download"); }
        }
        if (idx == B_NEWS_CLOSE) { g.news_on = false; SetFocus(g.wnd); }
        if (idx == B_FILES) ShellExecuteW(g.wnd, L"open", g.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (idx == B_UNINSTALL)
            ask(TRF(L"Uninstall {1}?", g.brand),
                TRF(L"This removes {1} from this PC: its settings, logs and caches in {2}, and this {1}"
                    L" exe with its README. The game, your saves and your mods are not touched.", g.brand, g.dir),
                {L"Uninstall", TR(L"Cancel")}, [](int k) {
                    if (k != 0) return;
                    std::wstring err;
                    if (!uninstall(g.dir, err)) { note(err, true); return; }
                    DestroyWindow(g.wnd);   // the exe goes a moment after it has closed
                });
        if (idx == B_LOG) { g.show_log = !g.show_log; session_size(); }
        if (idx == B_CLOSE) PostMessageW(g.wnd, WM_CLOSE, 0, 0);
        if (idx == B_NAME) {
            g.editing_name = true;
            SetWindowTextW(g.name_edit, g.rep_name.c_str());
            InvalidateRect(g.wnd, nullptr, FALSE);
            paint_window();
            SetFocus(g.name_edit);
            SendMessageW(g.name_edit, EM_SETSEL, 0, -1);
        }
        if (idx == B_BACK) set_view(false);
        if (idx == B_GUIDE) ShellExecuteW(g.wnd, L"open", (g.dir + L"\\MODDING_GUIDE.html").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    if (g.wnd && IsWindow(g.wnd)) InvalidateRect(g.wnd, nullptr, FALSE);
}

static const Hit* hit_at(float x, float y) {   // the last drawn = the topmost
    for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it)
        if (inside(it->r, x, y) && it->kind != H_LIST) return &*it;
    return nullptr;
}

static void move_sel(int dir) {
    std::vector<int> order;
    for (auto& r : g.rows) if (!r.header) order.push_back(r.idx);
    if (order.empty()) return;
    size_t k = 0;
    while (k < order.size() && order[k] != g.sel) k++;
    if (k == order.size()) k = dir > 0 ? size_t(-1) : order.size();
    long long n = (long long)k + dir;
    if (n < 0) n = 0;
    if (n >= (long long)order.size()) n = order.size() - 1;
    g.sel = order[size_t(n)];
    scroll_into_view(g.sel);
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static void key_down(WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (g.modal.on) {
        if (!g.modal.chips.empty() && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN)) {
            int n = int(g.modal.chips.size()), d = vk == VK_LEFT ? -1 : vk == VK_RIGHT ? 1 : vk == VK_UP ? -3 : 3;
            g.modal.chip_sel = (std::max)(0, (std::min)(n - 1, g.modal.chip_sel < 0 ? 0 : g.modal.chip_sel + d));
            InvalidateRect(g.wnd, nullptr, FALSE);
            return;
        }
        if (vk == VK_RETURN) modal_answer(0);
        if (vk == VK_ESCAPE) modal_answer(int(g.modal.buttons.size()) - 1);
        return;
    }
    if (g.news_on) {
        if (vk == VK_RETURN || vk == VK_ESCAPE || vk == VK_SPACE) { g.news_on = false; InvalidateRect(g.wnd, nullptr, FALSE); }
        float step = vk == VK_DOWN ? 40.f : vk == VK_UP ? -40.f : vk == VK_NEXT ? 300.f : vk == VK_PRIOR ? -300.f : 0.f;
        if (step) { g.news_scroll = (std::max)(0.f, (std::min)(g.news_max, g.news_scroll + step)); InvalidateRect(g.wnd, nullptr, FALSE); }
        return;
    }
    if (g.session) return;
    if (!g.full) { if (vk == VK_RETURN) do_play(); return; }
    if (ctrl && vk == 'F') { SetFocus(g.search); SendMessageW(g.search, EM_SETSEL, 0, -1); return; }
    if (ctrl && vk == 'S') { do_save(); InvalidateRect(g.wnd, nullptr, FALSE); return; }
    if (ctrl && (vk == VK_TAB || vk == VK_NEXT || vk == VK_PRIOR)) {
        int n = int(g.targets.size()), d = (vk == VK_PRIOR || (vk == VK_TAB && shift)) ? -1 : 1;
        switch_target((g.target + d + n) % n);
        return;
    }
    if (vk == VK_DOWN) move_sel(1);
    if (vk == VK_UP) move_sel(-1);
    if (vk == VK_NEXT) move_sel(8);
    if (vk == VK_PRIOR) move_sel(-8);
    if (vk == VK_HOME) { g.sel = -1; move_sel(1); }
    if (vk == VK_END) { for (auto& r : g.rows) if (!r.header) g.sel = r.idx; scroll_into_view(g.sel); }
    if (g.sel < 0) { InvalidateRect(g.wnd, nullptr, FALSE); return; }
    Setting& s = g_set[g.sel];
    if (vk == VK_SPACE || vk == VK_RETURN || vk == VK_F2) begin_edit(g.sel);
    if ((vk == VK_LEFT || vk == VK_RIGHT) && editable(s) && s.kind != L"text") {
        Mark m;
        std::wstring v = shown(s, &m);
        int k = 0;
        while (k < int(s.choices.size()) && !ieq(s.choices[k], v)) k++;
        if (s.kind == L"bool") set_value(s, s.choices[vk == VK_RIGHT ? 0 : 1]);
        else {
            k += vk == VK_RIGHT ? 1 : -1;
            if (k >= 0 && k < int(s.choices.size())) set_value(s, s.choices[k]);
        }
    }
    if (vk == VK_DELETE && editable(s)) reset_row(s);
    InvalidateRect(g.wnd, nullptr, FALSE);
}

static void update_hover(int x, int y) {
    float dx = dip(x), dy = dip(y);
    const Hit* h = hit_at(dx, dy);
    int k = h ? h->kind : H_NONE, i = h ? h->idx : -1, s = h ? h->sub : -1;
    if (k != g.hover_kind || i != g.hover_idx || s != g.hover_sub) {
        g.hover_kind = k; g.hover_idx = i; g.hover_sub = s;
        InvalidateRect(g.wnd, nullptr, FALSE);
    }
}

static LRESULT CALLBACK wnd_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(w, &ps);
        paint_window();
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (g.hwnd_rt) g.hwnd_rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (g.slider_idx >= 0) { slider_to(dip(x)); return 0; }
        if (g.dragging) {
            float view = g.list_r.bottom - g.list_r.top, track = view - 12;
            float th = track * view / g.content_h;
            if (th < 36) th = 36;
            float rel = (dip(y) - g.drag_dy - g.list_r.top - 6) / (track - th);
            g.scroll = g.scroll_to = rel * max_scroll();
            clamp_scroll();
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
        update_hover(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!g.dragging) { g.hover_kind = H_NONE; g.hover_idx = g.hover_sub = -1; InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            int k = g.hover_kind;
            bool hand = k == H_TARGET || k == H_MORE || k == H_GROUP || k == H_TOGGLE || k == H_PILL || k == H_RESET ||
                        k == H_BTN || k == H_SHOWSTART || k == H_MODAL || k == H_SLIDER;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : k == H_VALUE ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        float x = dip(GET_X_LPARAM(lp)), y = dip(GET_Y_LPARAM(lp));
        const Hit* h = hit_at(x, y);
        if (!h) { if (!g.modal.on) { end_edit(true); SetFocus(w); } return 0; }
        if (h->kind == H_THUMB) { g.dragging = true; g.drag_dy = y - h->r.top; SetCapture(w); return 0; }
        if (h->kind == H_SLIDER) {
            end_edit(true);
            g.sel = h->idx; g.slider_idx = h->idx;
            g.slider_r = {h->r.left + 8, h->r.top, h->r.right - 8, h->r.bottom};   // the track inside the hit margin
            slider_to(x);
            SetCapture(w);
            return 0;
        }
        if (h->kind == H_TRACK) {
            float view = g.list_r.bottom - g.list_r.top;
            float ty = g.list_r.top + 6 + (view - 12) * (g.scroll / (max_scroll() > 0 ? max_scroll() : 1)) ;
            scroll_by(y < ty ? -view * 0.9f : view * 0.9f);
            return 0;
        }
        Hit c = *h;
        click(c.kind, c.idx, c.sub);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const Hit* h = hit_at(dip(GET_X_LPARAM(lp)), dip(GET_Y_LPARAM(lp)));
        if (h && h->kind == H_ROW && !g.modal.on) begin_edit(h->idx);   // the row toggles / cycles / opens its value
        else if (h) { Hit c = *h; click(c.kind, c.idx, c.sub); }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g.slider_idx >= 0) { g.slider_idx = -1; ReleaseCapture(); InvalidateRect(w, nullptr, FALSE); }
        if (g.dragging) { g.dragging = false; ReleaseCapture(); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    case WM_MOUSEWHEEL:
        if (g.news_on) {
            g.news_scroll = (std::max)(0.f, (std::min)(g.news_max, g.news_scroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 90.f));
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (!g.modal.on && g.full && !g.session && g.tip_max > 0) {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};   // screen coordinates
            ScreenToClient(w, &pt);
            float x = dip(pt.x), y = dip(pt.y);
            if (x >= g.tip_r.left && x < g.tip_r.right && y >= g.tip_r.top && y < g.tip_r.bottom) {
                g.tip_scroll = (std::max)(0.f, (std::min)(g.tip_max, g.tip_scroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 40.f));
                InvalidateRect(w, nullptr, FALSE);
                return 0;
            }
        }
        if (!g.modal.on) { end_edit(true); scroll_by(-GET_WHEEL_DELTA_WPARAM(wp) / 120.f * ROW_H * 2.5f); }
        return 0;
    case WM_KEYDOWN: key_down(wp); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_SEARCH && HIWORD(wp) == EN_CHANGE) SetTimer(w, T_SEARCH, 160, nullptr);
        if (LOWORD(wp) == ID_EDITOR && HIWORD(wp) == EN_KILLFOCUS) PostMessageW(w, WM_ENDEDIT, 1, lp);
        return 0;
    case WM_ENDEDIT: if (g.editor && HWND(lp) == g.editor) end_edit(wp != 0); return 0;   // never a closed editor's
    case WM_LINE: {
        auto* t = reinterpret_cast<std::wstring*>(lp);
        add_log(*t, false);
        delete t;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_STEP: {
        auto* t = reinterpret_cast<std::wstring*>(lp);
        int s = LOWORD(wp), st = HIWORD(wp);
        if (s >= 0 && s < STEP_COUNT) { g.steps[s].state = st; g.steps[s].text = *t; }
        if (s == STEP_REPORTER && st == ST_OK) {   // also a second start (launch's reporter_again): its fresh log from the top
            g.rep_hidden = true; g.rep_phase = RP_START; g.rep_text = TR(L"Starting");
            g.rep_pos = 0; g.rep_part.clear(); g.rep_done = false;
        }
        add_log(*t, false);
        delete t;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_UPD_FOUND: {
        auto* u = reinterpret_cast<UpdateInfo*>(lp);
        g.note.clear();   // "Checking for updates..."
        if (!g.session && !g.upd_state) {
            g.upd = *u;
            g.upd_state = 1;
            g_upd_news = parse_news(g.upd.notes);
        }
        delete u;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_UPD_NONE: {   // Check for updates found nothing (or could not ask)
        auto* err = reinterpret_cast<std::wstring*>(lp);
        if (err->empty()) note(TRF(L"{1} {2} is the latest version", g.brand, shown_version(g_version)));
        else note(TRF(L"Could not check for updates: {1}", *err), true);
        delete err;
        return 0;
    }
    case WM_RS_PROG: {   // the ReShade download so far (reshade_card): shown on its card while it is open
        if (g_rs_busy && !g_rs_card && g.modal.on && g.modal.title == L"ReShade") {
            wchar_t b[160];
            if (g_ris_dl) _snwprintf_s(b, _TRUNCATE, TR(L"Downloading the RIS graphics from GitHub... %.0f of %.0f MB"), double(wp) / 1024, double(lp) / 1024);
            else if (lp) _snwprintf_s(b, _TRUNCATE, TR(L"Downloading ReShade %s from reshade.me... %.1f of %.1f MB"), g_rs_dl_ver.c_str(), double(wp) / 1024, double(lp) / 1024);
            else _snwprintf_s(b, _TRUNCATE, TR(L"Downloading ReShade %s from reshade.me... %.1f MB"), g_rs_dl_ver.c_str(), double(wp) / 1024);
            g.modal.text = b;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }
    case WM_RS_DONE: {   // the ReShade card's download and install finished (rs_run_install)
        auto* m = reinterpret_cast<std::wstring*>(lp);
        g_rs_busy = false;
        const std::wstring game = rs_game_dir();
        const RsInfo info = rs_info(game);   // a failed upgrade keeps "ReShade: update"
        g_rs_footer_new = info.st == RS_ON && !g_rs_latest.empty() && !info.version.empty() && ver_newer(g_rs_latest, info.version);
        g_rs_card = false;
        if (g_ris_dl) {   // what was just installed is GitHub's newest (ris_install reads it itself)
            const RisInfo ri = ris_info(game);
            if (wp && (ri.st == RIS_ON || ri.st == RIS_OFF_STATE)) g_ris_latest = {ri.commit, ri.date};
            g_ris_footer_new = ris_update_ready(ri, g_ris_latest);
        }
        if (g_ris_quiet && !(g.modal.on && g.modal.title == L"ReShade"))   // the update at the start: a note, no card
            note(wp ? TRF(L"RIS graphics updated (version of {1})", ris_day(g_ris_latest.date)) : TRF(L"RIS graphics update failed: {1}", *m), !wp);
        else ask(L"ReShade", *m + L"\n\n" + (g_ris_dl ? ris_status(game, g_ris_latest) : reshade_status(game, g_rs_latest)), {TR(L"Close")}, [](int) {});
        g_ris_dl = false;
        g_ris_quiet = false;
        delete m;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_DOCTOR:   // the install doctor's report (doctor_at_start's thread)
        doctor_found(reinterpret_cast<doctor::Report*>(lp));
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_RIS_LATEST: {   // the newest RIS graphics commit on GitHub (ris_check_latest); wp = asked at the launcher's start
        auto* v = reinterpret_cast<RisLatest*>(lp);
        g_ris_checking = false;
        g_ris_checked = true;
        if (!v->commit.empty()) g_ris_latest = *v;
        delete v;
        g_ris_footer_new = ris_shown(g.dir) && ris_update_ready(ris_info(rs_game_dir()), g_ris_latest);
        if (g_rs_card && g.modal.on && g.modal.title == L"ReShade" && !g_rs_busy) reshade_card();   // the open card, now with the answer
        else if (wp) ris_auto_update();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_RS_LATEST: {   // the newest ReShade on reshade.me (rs_check_latest); wp = asked at the launcher's start
        auto* v = reinterpret_cast<std::wstring*>(lp);
        g_rs_checking = false;
        g_rs_checked = true;
        if (!v->empty()) g_rs_latest = *v;
        delete v;
        const RsInfo info = rs_info(rs_game_dir());
        g_rs_footer_new = info.st == RS_ON && !g_rs_latest.empty() && !info.version.empty() && ver_newer(g_rs_latest, info.version);
        if (g_rs_card && g.modal.on && g.modal.title == L"ReShade" && !g_rs_busy) reshade_card();   // the open card, now with the answer
        else if (wp) rs_offer_upgrade();
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_UPD_PROG:
        g.upd_got = (unsigned long long)wp << 10;
        if (lp) g.upd_total = (unsigned long long)lp << 10;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_UPD_DONE: {
        auto* err = reinterpret_cast<std::wstring*>(lp);
        if (wp) {   // the new exe is in place: start it, this one goes
            g.upd_state = 3;
            paint_window();
            wchar_t self[MAX_PATH];
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            std::wstring cmd = L"\"" + std::wstring(self) + L"\" --settings" + (g.test ? L" --offscreen --dry-run" : L"");
            std::wstring wd = std::wstring(self).substr(0, std::wstring(self).find_last_of(L'\\'));
            STARTUPINFOW si{sizeof si};
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(self, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, wd.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
            delete err;
            DestroyWindow(w);
            return 0;
        }
        g.upd_state = 4;
        g.upd_err = *err;
        delete err;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_LAUNCHED:
        g.worker = false;
        if (g.close_when_done) { DestroyWindow(w); return 0; }
        // The window stays up for the whole game (user 8 Dec 2026: "the launcher should be up so it can find crashes as
        // well"): minimised while the game runs, back when it closes, and it goes only after that - with the crash
        // reporter once the report is out (tail_reporter), without it 5 s after the game. Closing it early changes
        // nothing for the game; the reporter is a process of its own and goes on.
        if (wp == 0 && find_game()) { g.min_for_game = true; ShowWindow(w, SW_SHOWMINNOACTIVE); }
        if (wp == 0 && !g.rep_hidden) {
            if (find_game()) g.wait_game = true;
            else {   // nothing left to show: as the console did, it goes by itself
                g.autoclose_at = GetTickCount64() + 5000;
                SetTimer(w, T_AUTOCLOSE, 5000, nullptr);
            }
        }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, g.p.text_rgb);
        SetBkColor(dc, g.p.input_rgb);
        return LRESULT(g.input_brush);
    }
    case WM_TIMER:
        if (wp == T_SEARCH) { KillTimer(w, T_SEARCH); end_edit(true); g.scroll = g.scroll_to = 0; fill(); InvalidateRect(w, nullptr, FALSE); }
        if (wp == T_NOTE) { KillTimer(w, T_NOTE); g.note.clear(); InvalidateRect(w, nullptr, FALSE); }
        if (wp == T_GAME) {
            // closed = 3 checks in a row that worked without the game (a failed process snapshot is not a close)
            const DWORD pid = find_game_checked();
            if (pid != DWORD(-1)) g.game_misses = pid ? 0 : g.game_misses + 1;
            const bool now = pid == DWORD(-1) ? g.game : pid ? true : g.game && g.game_misses < 3;
            if (now != g.game) { g.game = now; InvalidateRect(w, nullptr, FALSE); }
            // A reporter still finishing the last game's report when this game started (a quick relaunch) left this
            // one unwatched: about every 10 s, once no reporter runs any more, a new one starts for this game.
            if (now && g.session && !g.worker && !g.dry && !g.test && ++g.rep_check % 7 == 0 && (g.rep_done || !g.rep_hidden) &&
                _wcsicmp(launcher_key(g.dir, L"crash_reporter", L"on").c_str(), L"off") != 0 && !reporter_running() &&
                start_reporter_hidden(g.dir)) {
                g.rep_hidden = true; g.rep_phase = RP_START; g.rep_text = TR(L"Starting");
                g.rep_pos = 0; g.rep_part.clear(); g.rep_done = false;
                g.wait_game = false;
                add_log(TR(L"Crash reporter started again (the last one had finished)"), false);
                InvalidateRect(w, nullptr, FALSE);
            }
            if (!now && g.min_for_game) { g.min_for_game = false; ShowWindow(w, SW_SHOWNOACTIVATE); }   // the game closed
            if (!now && g.wait_game && !g.autoclose_at) {
                g.wait_game = false;
                g.autoclose_at = GetTickCount64() + 5000;
                SetTimer(w, T_AUTOCLOSE, 5000, nullptr);
            }
        }
        if (wp == T_TAIL) { tail_reporter(); InvalidateRect(w, nullptr, FALSE); }
        if (wp == T_SPIN && (anything_moving() || g.autoclose_at)) InvalidateRect(w, nullptr, FALSE);
        if (wp == T_AUTOCLOSE) { KillTimer(w, T_AUTOCLOSE); DestroyWindow(w); return 0; }
        if (wp == T_ANIM) {
            float d = g.scroll_to - g.scroll;
            if (std::fabs(d) < 0.5f) { g.scroll = g.scroll_to; KillTimer(w, T_ANIM); }
            else g.scroll += d * 0.3f;
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(w, &pt);
            paint_window();
            ValidateRect(w, nullptr);
            update_hover(pt.x, pt.y);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = g.full ? POINT{px(940), px(620)} : g.session ? POINT{px(540), px(500)} : POINT{px(480), px(420)};
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        if (g.hwnd_rt) g.hwnd_rt->SetDpi(float(g.dpi), float(g.dpi));
        edit_fonts();
        auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE:   // Windows switched light / dark
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
            make_palette();
            if (g.input_brush) DeleteObject(g.input_brush);
            g.input_brush = CreateSolidBrush(g.p.input_rgb);
            BOOL dark = !g.light;
            DwmSetWindowAttribute(w, 20, &dark, sizeof dark);
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    case WM_CLOSE:
        if (g.session) {   // the start finishes first (a closed window would cut it off); the reporter goes on by itself
            if (g.worker) { g.close_when_done = true; ShowWindow(w, SW_HIDE); }
            else DestroyWindow(w);
            return 0;
        }
        if (g.modal.on) { modal_answer(int(g.modal.buttons.size()) - 1); return 0; }
        with_saved([w] { DestroyWindow(w); });
        return 0;
    case WM_DESTROY: PostQuitMessage(g.result); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static bool init_graphics() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g.d2d))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g.dw)))) return false;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g.wic));
    make_palette();
    make_formats();
    load_marble_source();
    return true;
}

static bool make_window(bool offscreen) {
    if (!init_graphics()) return false;
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"RRTurboSettings";
    RegisterClassExW(&wc);
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (HMODULE sh = LoadLibraryW(L"shcore.dll"))
        if (auto f = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(sh, "GetDpiForMonitor"))) f(mon, 0, &dx, &dy);
    g.dpi = int(dx);
    RECT wa = mi.rcWork;
    int W, H;
    view_size(g.full, W, H);
    if (W > wa.right - wa.left) W = wa.right - wa.left;
    if (H > wa.bottom - wa.top) H = wa.bottom - wa.top;
    int x = wa.left + (wa.right - wa.left - W) / 2, y = wa.top + (wa.bottom - wa.top - H) / 2;
    if (offscreen) { x = -20000; y = -20000; }
    g.wnd = CreateWindowExW(offscreen ? WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE : 0, wc.lpszClassName, g.title.c_str(),
                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, W, H, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g.wnd) return false;
    g.dpi = int(GetDpiForWindow(g.wnd));
    BOOL dark = !g.light;   // the title bar in the window's colours
    DwmSetWindowAttribute(g.wnd, 20, &dark, sizeof dark);
    COLORREF cap = g.light ? RGB(0xe8, 0xdf, 0xc8) : RGB(0x1c, 0x1e, 0x20), ctext = g.p.text_rgb;
    DwmSetWindowAttribute(g.wnd, 35, &cap, sizeof cap);
    DwmSetWindowAttribute(g.wnd, 36, &ctext, sizeof ctext);
    g.input_brush = CreateSolidBrush(g.p.input_rgb);
    g.search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, g.wnd,
                               HMENU(INT_PTR(ID_SEARCH)), wc.hInstance, nullptr);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, LPARAM(TR(L"Search settings (Ctrl+F)")));
    SetWindowSubclass(g.search, search_proc, 2, 0);
    g.name_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, g.wnd, HMENU(INT_PTR(ID_NAME)),
                                  wc.hInstance, nullptr);
    SendMessageW(g.name_edit, EM_SETCUEBANNER, TRUE, LPARAM(TR(L"Your RIS Discord name")));
    SendMessageW(g.name_edit, EM_LIMITTEXT, 64, 0);
    SetWindowSubclass(g.name_edit, name_proc, 3, 0);
    edit_fonts();
    if (g.name_edit) SendMessageW(g.name_edit, WM_SETFONT, WPARAM(g.edit_font), TRUE);
    {
        IniText f;
        std::wstring v;
        f.load(g.ini);
        g.show_start = !(f.get(L"launcher", L"window", v) && ieq(v, L"off"));
        g.modders = !(f.get(L"launcher", L"modder_settings", v) && ieq(v, L"off"));
        g.crash_on = !ieq(launcher_key(g.dir, L"crash_reporter", L"on"), L"off");
        g.diag_asked = ieq(launcher_key(g.dir, L"diagnostics_asked", L""), L"yes");
        g.rep_present = true;   // the reporter is built into RRTurbo.exe (crashreport.inc)
        g.rep_name = reporter_name(g.dir);
        g.rep_named = reporter_named(g.dir);
        if (!g.modders) g.full = false;
    }
    load_target();
    fill();
    g.game = find_game() != 0;
    SetTimer(g.wnd, T_GAME, 1500, nullptr);
    if (!g_unpack_note.empty()) note(g_unpack_note, true);
    load_news();
    return true;
}

static void loop() {
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && GetKeyState(VK_CONTROL) < 0 && (m.wParam == 'F' || m.wParam == 'S') &&
            m.hwnd != g.wnd && !g.editor) { key_down(m.wParam); continue; }   // Ctrl+F / Ctrl+S from the search box too
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// a picture of the window: the same drawing into a WIC bitmap (no screen involved)
static bool save_png(const std::wstring& out) {
    RECT c;
    GetClientRect(g.wnd, &c);
    IWICBitmap* bmp = nullptr;
    if (!g.wic || FAILED(g.wic->CreateBitmap(c.right, c.bottom, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return false;
    ID2D1RenderTarget* rt = nullptr;
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), float(g.dpi), float(g.dpi));
    if (FAILED(g.d2d->CreateWicBitmapRenderTarget(bmp, rp, &rt))) { bmp->Release(); return false; }
    ID2D1RenderTarget* keep = g.rt;
    g.rt = rt;
    g.shot = true;
    target_resources();
    paint_all();
    paint_all();   // the second pass with the hit list of the first (hover states)
    g.rt = keep;
    rt->Release();
    bool ok = false;
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    if (SUCCEEDED(g.wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(out.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(g.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
        SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->WriteSource(bmp, nullptr)) && SUCCEEDED(fr->Commit()) &&
        SUCCEEDED(enc->Commit()))
        ok = true;
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    bmp->Release();
    return ok;
}

static void setup(const std::wstring& dir, bool speed, bool speedo) {
    g.dir = dir;
    g.ini = dir + L"\\rtwturbo.ini";
    g.local_ini = dir + L"\\rtwturbo_local.ini";
    g.speedo = speedo;
    g.speed_name = speed && !speedo;
    g.speedo_mode = !speedo && ieq(launcher_key(dir, L"mode", L""), L"speedo");
    if (g.speedo_mode) speed = true;
    g.speed = speed && !speedo;   // Speedo's list has no forced rows (make_settings_list.py leaves them out)
    g.speed_arg = speed;          // the start's mode (Speedo.exe = speed-ups only too)
    g.brand = speedo ? L"Speedo" : L"RR Turbo";
    g.title = g.brand + (g.speedo_mode ? TR(L" (Speedo mode)") : g.speed ? TR(L" (speed-ups only)") : L"") + TR(L" \x2014 settings");
    g.targets.push_back(Target{});
    for (auto& m : enabled_mods()) g.targets.push_back(m);
}

}  // namespace ui

// The window; true = PLAY was pressed. offscreen (--offscreen, for tests): the same window and loop off the desktop,
// never activated - posted messages drive it, nothing reaches the player's screen or input
static bool settings_window(const std::wstring& dir, bool speed, bool speedo, bool offscreen = false) {
    if (!ui::load_list(dir + L"\\rtwturbo_settings.tsv")) return true;
    ui::setup(dir, speed, speedo);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ui::g.test = offscreen;
    ui::g.dry = wcsstr(GetCommandLineW(), L"--dry-run") != nullptr;   // tests: the session view without the game
    if (!ui::make_window(offscreen)) return true;
    ShowWindow(ui::g.wnd, offscreen ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    if (!offscreen) SetForegroundWindow(ui::g.wnd);
    if (!offscreen) ui::news_after_update();   // What's New once after an update (never in a test or a picture)
    if (!offscreen) ui::last_crash_card();     // why the game crashed last time (once; rtwturbo.dll's last_crash.txt)
    if (!offscreen) ui::doctor_at_start();     // the install doctor: problems in the mod setup (doctor.inc; read-only)
    if (ui::g.rep_present && !ui::g.diag_asked && (!offscreen || wcsstr(GetCommandLineW(), L"--ask-diag")))
        ui::ask_diagnostics();                 // the first start: may the crash reporter send? (on top of What's New)
    clean_old_update();                        // the exe an update replaced
    wchar_t upd_env[8];
    if (!offscreen || GetEnvironmentVariableW(L"RRTURBO_UPDATE_URL", upd_env, 8)) ui::start_update_check();
    if (!offscreen && rs_state(rs_game_dir()) == RS_ON) ui::rs_check_latest(true);   // ReShade from here: a newer one?
    if (!offscreen && ris_shown(dir)) {   // the RIS graphics from here: a newer commit on GitHub?
        const RisState rst = ris_info(rs_game_dir()).st;
        if (rst == RIS_ON || rst == RIS_OFF_STATE) ui::ris_check_latest(true);
    }
    SetFocus(ui::g.wnd);
    ui::loop();
    return ui::g.result == 1;
}

// --shot <png>: the window drawn into a picture (the small launcher; --full = the settings view), with --target N /
// --search text / --select key / --hover key / --group id (scrolled there) / --ask (the unsaved-changes card) /
// --size WxH applied
static int settings_shot(const std::wstring& dir, bool speed, bool speedo, int argc, wchar_t** argv) {
    std::wstring out, search, select, hover, group;
    int target = 0, size_w = 0, size_h = 0;
    bool ask = false, news = false, ask_diag = false, about = false, about_card = false, make_card = false;
    for (int i = 1; i < argc; i++) {
        bool v = i + 1 < argc;
        if (v && _wcsicmp(argv[i], L"--shot") == 0) out = argv[i + 1];
        if (v && _wcsicmp(argv[i], L"--target") == 0) target = _wtoi(argv[i + 1]);
        if (v && _wcsicmp(argv[i], L"--search") == 0) search = argv[i + 1];
        if (v && _wcsicmp(argv[i], L"--select") == 0) select = argv[i + 1];
        if (v && _wcsicmp(argv[i], L"--hover") == 0) hover = argv[i + 1];
        if (v && _wcsicmp(argv[i], L"--group") == 0) group = argv[i + 1];
        if (_wcsicmp(argv[i], L"--ask") == 0) ask = true;
        if (_wcsicmp(argv[i], L"--ask-diag") == 0) ask_diag = true;
        if (_wcsicmp(argv[i], L"--about-speedo") == 0) about = true;
        if (_wcsicmp(argv[i], L"--about") == 0) about_card = true;
        if (_wcsicmp(argv[i], L"--make-card") == 0) make_card = true;
        if (_wcsicmp(argv[i], L"--full") == 0) ui::g.full = true;
        if (_wcsicmp(argv[i], L"--session") == 0) ui::g.session = true;
        if (_wcsicmp(argv[i], L"--log") == 0) ui::g.show_log = true;
        if (_wcsicmp(argv[i], L"--ask-name") == 0) ui::g.editing_name = true;
        if (_wcsicmp(argv[i], L"--news") == 0) news = true;
        if (_wcsicmp(argv[i], L"--light") == 0) ui::g_theme = 1;
        if (_wcsicmp(argv[i], L"--dark") == 0) ui::g_theme = 0;
        if (v && _wcsicmp(argv[i], L"--size") == 0) swscanf_s(argv[i + 1], L"%dx%d", &size_w, &size_h);
    }
    if (!ui::load_list(dir + L"\\rtwturbo_settings.tsv")) { wprintf(L"no rtwturbo_settings.tsv next to the exe\n"); return 1; }
    ui::setup(dir, speed, speedo);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!ui::make_window(true)) return 1;
    if (size_w > 0 && size_h > 0)   // --size WxH: the window's outer size in pixels (small windows)
        SetWindowPos(ui::g.wnd, nullptr, 0, 0, size_w, size_h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (target > 0 && target < int(ui::g.targets.size())) ui::apply_target(target);
    if (!search.empty()) { SetWindowTextW(ui::g.search, search.c_str()); KillTimer(ui::g.wnd, ui::T_SEARCH); ui::fill(); }
    ui::save_png(out);   // a first layout (list size, rows)
    for (auto& r : ui::g.rows)
        if (r.header && ui::ieq(ui::g_groups[r.idx].id, group)) ui::g.scroll = ui::g.scroll_to = r.y;
    for (size_t i = 0; i < ui::g_set.size(); i++) {
        if (ui::ieq(ui::g_set[i].key, select)) { ui::g.sel = int(i); if (group.empty()) ui::scroll_into_view(int(i)); ui::g.scroll = ui::g.scroll_to; }
        if (ui::ieq(ui::g_set[i].key, hover)) { ui::g.hover_kind = ui::H_ROW; ui::g.hover_idx = int(i); }
    }
    if (ui::g.session) {   // a sample session: the steps done, the reporter's lines of a real run
        ui::g.steps[STEP_REPORTER] = {ST_OK, TR(L"Crash reporter started")};
        ui::g.steps[STEP_STEAM] = {ST_OK, TR(L"Game started through Steam")};
        ui::g.steps[STEP_FERAL] = {ST_OK, TR(L"Feral's window is up")};
        ui::g.steps[STEP_LOAD] = {ST_OK, TRF(L"{1} loaded", ui::g.brand)};
        ui::g.rep_hidden = true;
        for (const wchar_t* l : {L"=== RIS Crash Reporter v0.1.68 ===", L"Checking for updates...", L"Up to date (v0.1.68).",
                                 L"Watching logs in: C:\\Users\\...\\logs", L"Waiting for RTW Remastered to start...",
                                 L"Detected RTW process: Total War ROME REMASTERED.exe", L"Monitoring... (close the game normally - report is sent on exit)",
                                 L"[err]   Script Error in ...export_descr_buildings.txt, at line 43845"}) {
            ui::add_log(l, true);
            ui::rep_line(l);
        }
        if (wcsstr(GetCommandLineW(), L"--sent"))
            for (const wchar_t* l : {L"Game closed - reading the last of the logs...", L"Status: **SUSPECTED CRASH**",
                                     L"Uploading report to Discord...", L"Upload OK (HTTP 200)."}) { ui::add_log(l, true); ui::rep_line(l); }
        RECT wr;
        GetWindowRect(ui::g.wnd, &wr);
        SetWindowPos(ui::g.wnd, nullptr, 0, 0, ui::px(600), ui::px(ui::g.show_log ? 820.f : 560.f), SWP_NOZORDER | SWP_NOMOVE);
    }
    if (news) ui::open_news(4, wcsstr(GetCommandLineW(), L"--auto") != nullptr);
    if (wcsstr(GetCommandLineW(), L"--upd")) {   // a picture of the update banner (a sample offer)
        ui::g.upd_state = wcsstr(GetCommandLineW(), L"--upd-dl") ? 2 : 1;
        ui::g.upd.name = ui::g.brand + L" 0.2";
        ui::g.upd_got = 31u << 20;
        ui::g.upd_total = 98u << 20;
    }
    if (ask) ui::g.modal = {true, TR(L"Unsaved changes"), L"2 changes to rtwturbo.ini are not saved yet. Save them first?", {TR(L"Save"), TR(L"Don't save"), TR(L"Cancel")}, nullptr};
    if (ask_diag) { ui::ask_diagnostics(); ui::g.modal.done = nullptr; }   // the first start's card (nothing written)
    if (about) { ui::about_speedo(); ui::g.modal.done = nullptr; }         // the Speedo card
    if (make_card) { ui::translate_make_card(); ui::g.modal.done = nullptr; }   // the Make a translation card
    if (about_card) ui::about();                                            // the About card
    if (wcsstr(GetCommandLineW(), L"--crash-card")) ui::last_crash_card();  // last_crash.txt's card (renames the file)
    if (wcsstr(GetCommandLineW(), L"--dlss5-card")) { ui::dlss5_card(); ui::g.modal.done = nullptr; }   // the DLSS 5 card
    if (wcsstr(GetCommandLineW(), L"--doctor-card")) {   // the install doctor's card (--doctor-mods / --doctor-game: a test setup)
        ui::g_doctor = doctor::check(dir, ui::g.speed_arg || speedo);
        ui::doctor_card(true);
    }
    bool ok = ui::save_png(out);
    wprintf(ok ? L"%s\n" : L"could not write %s\n", out.c_str());
    ui::g.result = 0;
    DestroyWindow(ui::g.wnd);
    return ok ? 0 : 1;
}
