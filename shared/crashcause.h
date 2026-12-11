// What made the game crash last time, in a sentence a player can act on (header only; rtwturbo.dll writes the facts,
// the RRTurbo.exe launcher shows the sentence on its next start - user 20 Nov 2026: "for 1.1 can you have turbo say
// what caused the crash on the next opening. Like if they ran out of memory, etc?").
//
// rtwturbo.dll's last-chance crash filter (crashnote.cpp) writes last_crash.txt next to the DLL: key=value lines
// (code, module, offset, cpp type, memory). parse() reads it, cause() picks the sentence. Signatures come from decoded
// crash dumps (memory notes rtw-crash-signatures-hub); everything else falls back to "where it happened".
// C++14: the launcher builds without /std:c++17.
#pragma once
#include "l10n.h"   // the card's texts, translated (l10n.h)
#include <windows.h>
#include <cwchar>
#include <cwctype>
#include <cstdlib>
#include <string>

namespace crashcause {

struct Note {
    std::wstring when;       // local time of the crash, "2026-11-20 12:34"
    unsigned long code = 0;  // exception code
    std::wstring module;     // module the faulting address is in ("" = none)
    unsigned long long offset = 0;
    std::wstring cpp;        // C++ exception type name (code 0xE06D7363), e.g. ".?AVbad_alloc@std@@"
    double game_gb = 0;      // the game's private (committed) memory
    double commit_gb = 0, commit_limit_gb = 0;   // Windows' committed memory and its limit (RAM + page file)
    double ram_gb = 0, ram_free_gb = 0;
    long long uptime_s = -1; // how long the game had run (-1 = not known)
    bool ok = false;
};

inline std::wstring lower(std::wstring s) {
    for (auto& c : s) c = wchar_t(towlower(c));
    return s;
}

// last_crash.txt (UTF-8) -> Note
inline Note parse(const std::string& utf8) {
    Note n;
    std::wstring t;
    {
        const int k = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
        t.resize(size_t(k > 0 ? k : 0));
        if (k > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), &t[0], k);
    }
    size_t a = 0;
    while (a < t.size()) {
        size_t e = t.find(L'\n', a);
        if (e == std::wstring::npos) e = t.size();
        std::wstring l = t.substr(a, e - a);
        a = e + 1;
        while (!l.empty() && (l.back() == L'\r' || l.back() == L' ')) l.pop_back();
        const size_t eq = l.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring k = l.substr(0, eq), v = l.substr(eq + 1);
        if (k == L"when") n.when = v;
        else if (k == L"code") n.code = wcstoul(v.c_str(), nullptr, 16);
        else if (k == L"module") n.module = v;
        else if (k == L"offset") n.offset = wcstoull(v.c_str(), nullptr, 16);
        else if (k == L"cpp") n.cpp = v;
        else if (k == L"game_gb") n.game_gb = wcstod(v.c_str(), nullptr);
        else if (k == L"commit_gb") n.commit_gb = wcstod(v.c_str(), nullptr);
        else if (k == L"commit_limit_gb") n.commit_limit_gb = wcstod(v.c_str(), nullptr);
        else if (k == L"ram_gb") n.ram_gb = wcstod(v.c_str(), nullptr);
        else if (k == L"ram_free_gb") n.ram_free_gb = wcstod(v.c_str(), nullptr);
        else if (k == L"uptime_s") n.uptime_s = _wcstoi64(v.c_str(), nullptr, 10);
    }
    n.ok = n.code != 0;
    return n;
}

inline std::wstring gb(double v) {
    wchar_t b[32];
    swprintf_s(b, v >= 10 ? L"%.0f GB" : L"%.1f GB", v);
    return b;
}

inline std::wstring hex(unsigned long long v) {
    wchar_t b[32];
    swprintf_s(b, L"0x%llX", v);
    return b;
}

// Out of memory: a std::bad_alloc thrown, STATUS_NO_MEMORY, or Windows' commit (RAM + page file) all but used up.
inline bool out_of_memory(const Note& n) {
    if (n.code == 0xC0000017UL) return true;
    if (n.code == 0xE06D7363UL && lower(n.cpp).find(L"bad_alloc") != std::wstring::npos) return true;
    if (n.commit_limit_gb > 0 && n.commit_limit_gb - n.commit_gb < 0.5) return true;
    return false;
}

struct Tool { const wchar_t* dll; const wchar_t* name; };

// The crash, in a sentence or three. brand = "RR Turbo".
inline std::wstring cause(const Note& n, const wchar_t* brand) {
    const std::wstring m = lower(n.module);
    const std::wstring where = n.module.empty() ? hex(n.offset) : n.module + L"+" + hex(n.offset);
    if (out_of_memory(n)) {
        std::wstring s = TR(L"The game ran out of memory.");
        const double left = n.commit_limit_gb - n.commit_gb;
        if (n.commit_limit_gb > 0 && left < 2)   // Windows itself was nearly out: say so, with the numbers
            s += L" " + TRF(L"It was using {1}, and Windows had only {2} left of the {3} it can hand out (memory plus page file).",
                            gb(n.game_gb), gb(left < 0 ? 0 : left), gb(n.commit_limit_gb));
        else if (n.game_gb > 0)
            s += L" " + TRF(L"It was using {1} when it asked for more and did not get it.", gb(n.game_gb));
        return s + L"\n\n" + TR(L"Close other programs while you play, and let Windows manage the page file size (Settings > "
                   L"System > About > Advanced system settings > Performance > Advanced > Virtual memory). A very long "
                   L"session also fills memory: save and restart the game every few hours.");
    }
    if (n.code == 0xC00000FDUL)
        return TRF(L"The game ran out of stack space ({1}). This one is rare - the crash reporter's report helps us find it.", where);
    if (m == L"rtwturbo.dll")
        return TRF(L"The crash happened inside {1} itself ({2}). Please report it: with "
                   L"Diagnostics on, the crash reporter has already sent it; otherwise tell us on the RIS Discord.", brand, where);
    if (m == L"total war rome remastered.exe") {
        if (n.offset == 0x807A3A)
            return TRF(L"The campaign has more models on the campaign map than the game can hold (500). {1}"
                       L" normally lifts that limit, so please tell us on the RIS Discord which mods you play.", brand);
        if (n.offset == 0x14742C4)
            return TR(L"A custom or historical battle was placed outside the world map of the mods you play: RIS Classic and "
                      L"RIS Light have a smaller world map than these battles were made for. The RIS 0.7.1 patch fixes it; "
                      L"until then, play custom and historical battles without RIS Classic or RIS Light switched on.");
        if (n.offset >= 0x190B000 && n.offset < 0x1911000)
            return TR(L"The game's memory for text filled up - this happens after long sessions. Save and restart the game "
                      L"every few hours.");
        return TRF(L"The crash happened inside the game itself ({1}). It is not one we know yet - the crash "
                   L"reporter's report helps us find it.", where);
    }
    static const Tool drivers[] = {
        {L"nvwgf2umx.dll", L"NVIDIA"}, {L"nvwgf2um.dll", L"NVIDIA"}, {L"nvldumdx.dll", L"NVIDIA"}, {L"nvoglv64.dll", L"NVIDIA"},
        {L"amdxx64.dll", L"AMD"}, {L"atidxx64.dll", L"AMD"}, {L"amdxc64.dll", L"AMD"}, {L"atiumd64.dll", L"AMD"},
        {L"igd10iumd64.dll", L"Intel"}, {L"igd12umd64.dll", L"Intel"}, {L"igdumdim64.dll", L"Intel"}, {L"igc64.dll", L"Intel"},
        {L"d3d11.dll", L"DirectX 11"}, {L"dxgi.dll", L"DirectX"}, {L"d3dcompiler_47.dll", L"DirectX"}};
    for (const auto& d : drivers)
        if (m == d.dll)
            return TRF(L"The crash happened in the graphics driver ({1}, {2}). Updating "
                       L"the graphics driver, or reinstalling it cleanly, usually fixes this.", d.name, where);
    static const Tool tools[] = {
        {L"rtsshooks64.dll", TRN(L"RivaTuner (MSI Afterburner's on-screen display)")}, {L"graphics-hook64.dll", L"OBS"},
        {L"discordhook64.dll", TRN(L"Discord's overlay")}, {L"gameoverlayrenderer64.dll", TRN(L"Steam's overlay")},
        {L"overlay_game_x64.dll", L"WeMod"}, {L"nahimicosd.dll", L"Nahimic"}, {L"aswhook.dll", L"Avast / AVG"},
        {L"owclient.dll", L"Overwolf"}, {L"renodx-devkit.addon64", TRN(L"RenoDX (a ReShade add-on)")}};
    for (const auto& d : tools)
        if (m == d.dll)
            return TRF(L"The crash happened in {1}, a program that hooks into games ({2}). Try playing without it.", TR(d.name), where);
    if ((m == L"vcruntime140.dll" || m == L"ucrtbase.dll" || m == L"msvcp140.dll") && n.uptime_s >= 0 && n.uptime_s < 300)
        return TRF(L"The crash happened while the game was reading its data at start-up ({1}). That usually "
                   L"means the mods are set up wrongly - for example a submod switched on without the mod it needs, or two "
                   L"versions of a mod at once.", where);
    return TRF(L"The crash happened in {1}. It is not one we know yet - the crash reporter's report helps us find it.", where);
}

inline std::wstring title(const Note& n) {
    return n.when.empty() ? std::wstring(TR(L"The game crashed last time")) : TRF(L"The game crashed on {1}", n.when);
}

}  // namespace crashcause
