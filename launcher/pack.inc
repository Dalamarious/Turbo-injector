// --- everything in the exe (29 Oct 2026) ------------------------------------------------------------------------------
// User: "We want everything packed into the exe. We just want people to see the turbo/speedo exe and the read me" and
// "you need to be able to uninstall it". make_zip.py appends the package's files to RRTurbo.exe / Speedo.exe:
//   [exe][file data ...][index: "name<TAB>size<TAB>offset<TAB>sha1<TAB>sha256<TAB>pin|free\n" ...][footer: u64 index
//   offset, u64 index size, "RRTPACK1"]; the index also has "#build", "#exe" and "#seal" lines (integrity.inc: since
//   28 Nov 2026 the start refuses a package whose files do not match them)
// At start (unpack) they are written to %LOCALAPPDATA%\RRTurbo (Speedo: ...\Speedo) - only what changed since the last
// start (pack_manifest.txt keeps each file's sha1) - and that folder is the one the launcher, the DLL, the crash reporter
// and AI watch then use. A file in use (the DLL while the game runs) is left for the next start. An .ini keeps the
// player's own values over an update: every key whose value differs from the copy it shipped with (<name>.shipped) is
// carried into the new one; keys taken out of the shipped file go. A folder that has rtwturbo.dll next to the exe (the
// dev package folder, an older unzipped copy) is used as it is - nothing is unpacked there, and it cannot be uninstalled
// from the window. A code-signed exe has its certificate table after the footer: integrity.inc find_footer. Uninstall: the unpacked folder, then this exe and its README (a moment after the exe has closed).
#include <map>
#include "integrity.inc"   // 28 Nov 2026: the package checks itself (see there)

struct PackEntry { std::wstring name; unsigned long long size = 0, offset = 0; std::string sha; };

static bool read_pack(const std::wstring& exe, std::vector<PackEntry>& out, unsigned long long& base) {
    HANDLE f = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    if (size.QuadPart > 24) {
        LARGE_INTEGER at;
        unsigned char foot[24];
        DWORD n = 0;
        unsigned long long end = 0;   // the footer ends at the file's end, or before the certificate table of a signed exe
        if (integ::find_footer(f, (unsigned long long)size.QuadPart, foot, end)) {
            unsigned long long ioff, isize;
            memcpy(&ioff, foot, 8);
            memcpy(&isize, foot + 8, 8);
            if (ioff + isize + 24 == end && isize < (64u << 20)) {
                std::string idx(size_t(isize), '\0');
                at.QuadPart = (LONGLONG)ioff;
                if (SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, &idx[0], DWORD(isize), &n, nullptr) && n == isize) {
                    base = 0;
                    for (auto& line : ui::split(ui::wide(idx), L'\n')) {
                        auto c = ui::split(line, L'\t');
                        if (c.size() >= 3 && c[0] == L"#build") { g_version = c[1]; g_product = c[2]; continue; }
                        if (c.size() < 4) continue;
                        PackEntry e;
                        e.name = c[0];
                        e.size = _wcstoui64(c[1].c_str(), nullptr, 10);
                        e.offset = _wcstoui64(c[2].c_str(), nullptr, 10);
                        e.sha = ui::narrow(c[3]);
                        if (e.name.find(L"..") != std::wstring::npos || e.name.find(L':') != std::wstring::npos) continue;
                        out.push_back(e);
                    }
                    ok = !out.empty();
                }
            }
        }
    }
    CloseHandle(f);
    return ok;
}

// The package's self-check (integrity.inc): stage 1 at the very start (before anything is unpacked or written), stage 2
// on the folder the launcher then works in. An exe without a pack (the dev folder's plain launcher) is not checked.
static integ::Pack g_pack;
static std::set<std::string> g_unpack_failed;   // files unpack() could not write this start (in use): stage 2 leaves them out

// 1.2.2 (10 Dec 2026): why a copy was refused - and which files an antivirus kept us from reading - goes to
// %LOCALAPPDATA%\RRTurbo\integrity.log (appended, dated), so a player's report says what happened instead of guesswork.
static void integrity_log(const std::string& line) {
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
    std::wstring dir = std::wstring(local) + L"\\RRTurbo";
    CreateDirectoryW(dir.c_str(), nullptr);
    FILE* f = _wfopen((dir + L"\\integrity.log").c_str(), L"ab");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, line.c_str());
    fclose(f);
}
static bool package_intact_exe(const std::wstring& exe) {
    g_pack = integ::read(exe);
    if (!g_pack.found) return true;
    std::string why;
    if (integ::check_exe(exe, g_pack, why)) return true;
    integrity_log("refused (the exe): " + why);
    return false;
}
static bool package_intact_folder(const std::wstring& dir) {
    if (!g_pack.found) return true;
    std::string bad;
    std::vector<std::string> locked;
    const bool ok = integ::check_folder(g_pack, dir, g_unpack_failed, bad, &locked);
    for (const auto& l : locked) integrity_log("not checked (an antivirus or another program holds it): " + l);
    for (const auto& s : g_unpack_failed) integrity_log("not checked (could not be written this start): " + s);
    if (!ok) integrity_log("refused (the unpacked folder): " + bad);
    return ok;
}
// the one message (a console gets it as a line, a double-click as a message box), then the caller exits with this code
static int refuse_modified() {
    if (g_console) { wprintf(L"%s\n", integ::MESSAGE); fflush(stdout); }
    else MessageBoxW(nullptr, integ::MESSAGE, L"Turbo", MB_OK | MB_ICONERROR);
    return 3;
}

static std::wstring unpack_root(const wchar_t* folder) {
    wchar_t local[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return L"";
    return std::wstring(local) + L"\\" + folder;
}

static void make_dirs(const std::wstring& path) {   // every folder of path (a file's path: up to its folder)
    for (size_t i = 3; i < path.size(); i++)
        if (path[i] == L'\\') CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
}

static bool write_whole(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".unpack";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); return false; }
    return true;
}

// the player's values carried into a new shipped .ini: new + (player's keys that differ from the old shipped one)
static std::string merged_ini(const std::wstring& user_path, const std::wstring& old_shipped_path, const std::string& fresh,
                              const std::wstring& tmp_path) {
    if (!write_whole(tmp_path, fresh)) return fresh;
    ui::IniText nu, old, mine;
    nu.load(tmp_path);
    old.load(old_shipped_path);
    mine.load(user_path);
    DeleteFileW(tmp_path.c_str());
    std::wstring sec;
    for (auto& l : mine.lines) {
        std::wstring s = ui::IniText::section_of(l);
        if (!s.empty()) { sec = s; continue; }
        std::wstring k, v, ov, nv;
        if (sec.empty() || !mine.key_of(l, k, v)) continue;
        bool in_old = old.get(sec, k, ov), in_new = nu.get(sec, k, nv);
        if (in_old && !in_new) continue;                // taken out of the package: gone
        if (in_old && v == ov) continue;                // the player kept the shipped value: the new one counts
        if (!in_new || v != nv) nu.set(sec, k, v);      // the player's own value
    }
    std::string s = nu.bom;
    for (auto& l : nu.lines) s += l + nu.nl;
    return s;
}

// The folder the launcher works in: next to the exe when the files are there, else the unpacked one (made up to date).
static std::wstring unpack(const std::wstring& exe_dir, const wchar_t* folder) {
    if (GetFileAttributesW((exe_dir + L"\\rtwturbo.dll").c_str()) != INVALID_FILE_ATTRIBUTES) {
        // loose files: the version from the package's VERSION.txt (Speedo/), so it shows and checks for updates too
        std::string v;
        if (ui::read_bytes(exe_dir + L"\\VERSION.txt", v)) {
            g_version = ui::trim(ui::wide(v));
            while (!g_version.empty() && (g_version.back() == L'\r' || g_version.back() == L'\n')) g_version.pop_back();
            g_product = wcscmp(folder, L"Speedo") == 0 ? L"speedo" : L"turbo";
        }
        return exe_dir;
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::vector<PackEntry> files;
    unsigned long long base = 0;
    if (!read_pack(self, files, base)) return exe_dir;   // a plain launcher exe: as before
    std::wstring root = unpack_root(folder);
    if (root.empty()) return exe_dir;
    CreateDirectoryW(root.c_str(), nullptr);
    g_packed = true;
    std::map<std::wstring, std::string> had;   // name -> sha1 of the last unpack
    {
        std::string m;
        ui::read_bytes(root + L"\\pack_manifest.txt", m);
        for (auto& line : ui::split(ui::wide(m), L'\n')) {
            auto c = ui::split(line, L'\t');
            if (c.size() >= 2) had[c[0]] = ui::narrow(c[1]);
        }
    }
    std::map<std::wstring, std::string> now = had;
    HANDLE f = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    int failed = 0;
    for (auto& e : files) {
        std::wstring path = root + L"\\" + e.name;
        for (auto& c : path) if (c == L'/') c = L'\\';
        auto it = had.find(e.name);
        if (it != had.end() && it->second == e.sha && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        std::string data(size_t(e.size), '\0');
        LARGE_INTEGER at;
        at.QuadPart = (LONGLONG)(base + e.offset);
        DWORD n = 0;
        bool ok = f != INVALID_HANDLE_VALUE && SetFilePointerEx(f, at, nullptr, FILE_BEGIN);
        for (unsigned long long done = 0; ok && done < e.size; done += n) {
            DWORD want = DWORD(e.size - done > (16u << 20) ? (16u << 20) : e.size - done);
            ok = ReadFile(f, &data[size_t(done)], want, &n, nullptr) && n == want;
        }
        if (!ok) { failed++; g_unpack_failed.insert(ui::narrow(e.name)); continue; }
        make_dirs(path);
        std::wstring lower = ui::lower(e.name);
        bool ini = lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".ini") == 0;
        std::wstring shipped = path + L".shipped";
        std::string out = data;
        if (ini && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(shipped.c_str()) != INVALID_FILE_ATTRIBUTES)
            out = merged_ini(path, shipped, data, path + L".new_shipped");
        if (!write_whole(path, out)) { failed++; g_unpack_failed.insert(ui::narrow(e.name)); continue; }
        if (ini) write_whole(shipped, data);
        now[e.name] = e.sha;
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    std::string m;
    for (auto& kv : now) m += ui::narrow(kv.first) + "\t" + kv.second + "\n";
    write_whole(root + L"\\pack_manifest.txt", m);
    if (failed)
        g_unpack_note = TRF(L"{1} file(s) could not be updated (in use - is the game running?). "
                            L"Close the game and start this again.", failed);
    return root;
}

// Uninstall: refuses while the game runs (its DLL is in use). The unpacked folder goes now; the exe and its README a
// moment after this process has closed (a hidden cmd waits for it). Never the game, its saves or mods, or the tester's
// own installed crash reporter.
static bool uninstall(const std::wstring& data_dir, std::wstring& err) {
    if (!g_packed) { err = TR(L"This copy runs from a folder of loose files - delete that folder to remove it."); return false; }
    if (find_game()) { err = TR(L"Close the game first."); return false; }
    std::wstring from = data_dir + std::wstring(1, L'\0') + std::wstring(1, L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NO_UI;
    if (SHFileOperationW(&op) != 0 && GetFileAttributesW(data_dir.c_str()) != INVALID_FILE_ATTRIBUTES) {
        err = TRF(L"Could not remove {1} (a file in it is in use).", data_dir);
        return false;
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring exe = self, dir = exe.substr(0, exe.find_last_of(L'\\'));
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmdexe = std::wstring(sys) + L"\\cmd.exe";
    std::wstring cmd = L"\"" + cmdexe + L"\" /c ping -n 3 127.0.0.1 >nul & del /f /q \"" + exe + L"\"";
    std::string head;   // the README beside it only when it is ours (the zip's: "RR TURBO - ..." / "SPEEDO - ...")
    if (ui::read_bytes(dir + L"\\README.txt", head) && (head.compare(0, 8, "RR TURBO") == 0 || head.compare(0, 6, "SPEEDO") == 0))
        cmd += L" & del /f /q \"" + dir + L"\\README.txt\"";
    cmd += L" & rd \"" + dir + L"\" 2>nul";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(cmdexe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return true;
}
