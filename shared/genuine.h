// Genuine-copy check, used by the RRTurbo.exe launcher and by the game module (rtwturbo.dll).
//
// CONTENTS WITHHELD. This is the only launcher source file that is not published in full: the closed game module uses
// the same code, and publishing it would show how to get around the check. This file lists what the launcher calls.
//
// What the real file does, when the launcher calls check() just before it would load the module:
//   - it looks at the list of DLLs loaded in the game process (the launcher collects that list, module_paths());
//   - it checks that the game runs from a Steam library and that Steam's own DLLs in it carry Valve's signature,
//     with Windows' WinVerifyTrust, offline;
//   - it checks that no known cheat tool's DLL is loaded in the game.
// If a check fails, the launcher loads nothing and the game runs as the plain game. The real file only reads: it does
// not write to disk, start programs, use the network, change the game's memory or send anything anywhere.
#pragma once
#include <string>
#include <vector>

namespace genuine {

struct Result {
    bool ok = true;
    std::wstring why;    // for the launcher's window: which check failed and on which file
    std::wstring tool;   // a cheat tool's name when that is the reason
};

// exe = the game's exe path; modules = full paths of every module loaded in the game
Result check(const std::wstring& exe, const std::vector<std::wstring>& modules);

// the one line players see when a check fails
std::wstring message(const Result& r, const wchar_t* brand);

}  // namespace genuine
