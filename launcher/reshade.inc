// --- ReShade in the game folder (8-9 Nov 2026) -------------------------------------------------------------------------
// User: "add reshade button in the launcher under the modders settings", "also needs a toggle to turn it off as well",
// "Download from reshade.me", "when you click dl, it should auto install it for you", "it needs to look for reshade
// updates", "and ask if the user wants to upgrade if there is a new version", and a ReShade the player installed under
// any name must be seen. The "ReShade" card of the Modder settings puts ReShade's add-on build into the game folder as
// dxgi.dll, the way a player installs it by hand, and takes it out again:
// - The newest version: reshade.me's home page links its installers (ReShade_Setup_<version>_Addon.exe); the card (and
//   the launcher at its start, when ReShade from here is installed) reads the newest version there. A newer one than
//   ours is offered as "Upgrade to <version>" - the player decides.
// - Trust: every ReShade installer is Authenticode-signed with ReShade's own certificate (CN=ReShade,
//   info@reshade.me, self-signed, 2019-2040, the same key for every release). Windows does not know that root, so the
//   signature is checked (WinVerifyTrust: an intact signature, only the root unknown) and the signer must be exactly
//   that certificate (its sha256 pinned below). ReShade64.dll inside is not signed itself: it is trusted as part of the
//   checked installer, taken out with Windows' own tar.exe (the installer is an exe with a zip inside), and must say
//   it is ReShade of the version asked for.
// - On / upgrade: the download goes into a new folder of its own under %TEMP% (removed afterwards); the DLL becomes
//   <game>\dxgi.dll. RRTurbo_ReShade.txt next to it is our mark: sha256, file id (volume + file index) and version of
//   the very file we put there, so only that file is ever turned off or upgraded - a player's own copy of the same
//   ReShade is another file. Off renames ours to dxgi.dll.rrturbo-off (a rename keeps its file id); On puts it back.
//   Nothing is deleted except our own files (the replaced older copy of ours, the download folder).
// - A ReShade that is not ours - any DLL in the game folder whose version info names ReShade (dxgi.dll, d3d11.dll,
//   dinput8.dll, ...: the player's own, or a ReShade manager's such as RHI's) - or any other dxgi.dll is never touched,
//   and nothing is installed next to it (two ReShades in one game). The card says what is there and, when reshade.me
//   has a newer version, that it is out.
// - Only while the game is closed (the files are in use while it runs). Downloads run on a thread of their own.
// RR Turbo runs on top of a player's ReShade since 6 Nov (context hooks go in once into ReShade's read-only table;
// tested 8 Nov with 6.8.0). Included by settings_ui.inc after update.inc (http_get, hex, ver_newer); find_game_exe is
// RRTurbo.cpp's, dlss5_version and the wintrust/crypt32 libraries come with dlss5.inc.

static const wchar_t* RS_HOME = L"https://reshade.me/";
static const wchar_t* RS_KNOWN = L"6.8.0";   // tested 8 Nov 2026; used when reshade.me cannot be read
static const wchar_t* RS_CERT_SHA = L"445802bcb04e18e4ee6aadc00fb79ac39a17cb5f57b2b34dd69fed9383395790";   // sha256 of ReShade's signing certificate (thumbprint 58969020...)
static const wchar_t* RS_MARK = L"RRTurbo_ReShade.txt";
static const wchar_t* RS_OFF = L"dxgi.dll.rrturbo-off";
static bool g_rs_footer_new = false;   // the footer button says "ReShade: update" (a newer one than ours is out)

static bool rs_exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static std::wstring rs_game_dir() {
    std::wstring exe = find_game_exe();
    size_t k = exe.find_last_of(L'\\');
    return k == std::wstring::npos ? L"" : exe.substr(0, k);
}

static std::wstring rs_sha(const BYTE* d, size_t n) {
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    unsigned char dig[32] = {};
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (alg) BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    if (h) { BCryptHashData(h, const_cast<PUCHAR>(d), ULONG(n), 0); BCryptFinishHash(h, dig, 32, 0); BCryptDestroyHash(h); }
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return h ? hex(dig, 32) : L"";
}

static std::wstring rs_file_sha(const std::wstring& path) {   // "" = unreadable
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (alg) BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    std::vector<unsigned char> buf(1 << 16);
    DWORD n = 0; bool ok = h != nullptr;
    while (ok && ReadFile(f, buf.data(), DWORD(buf.size()), &n, nullptr) && n) BCryptHashData(h, buf.data(), n, 0);
    CloseHandle(f);
    unsigned char dig[32] = {};
    if (h) { BCryptFinishHash(h, dig, 32, 0); BCryptDestroyHash(h); }
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok ? hex(dig, 32) : L"";
}

static std::wstring rs_file_id(const std::wstring& path) {   // volume serial + file index, "" = unreadable
    HANDLE f = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    BY_HANDLE_FILE_INFORMATION i{};
    const bool ok = GetFileInformationByHandle(f, &i) != 0;
    CloseHandle(f);
    if (!ok) return L"";
    wchar_t b[64];
    swprintf_s(b, L"%08lx:%08lx%08lx", i.dwVolumeSerialNumber, i.nFileIndexHigh, i.nFileIndexLow);
    return b;
}

// a DLL's version-info string (ProductName ...), "" = none
static std::wstring rs_ver_string(const std::wstring& path, const wchar_t* name) {
    DWORD h = 0, n = GetFileVersionInfoSizeW(path.c_str(), &h);
    if (!n) return L"";
    std::vector<BYTE> buf(n);
    if (!GetFileVersionInfoW(path.c_str(), 0, n, buf.data())) return L"";
    struct Lang { WORD lang, cp; }* tr = nullptr; UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) || !tr || len < sizeof(Lang)) return L"";
    wchar_t q[96];
    swprintf_s(q, L"\\StringFileInfo\\%04x%04x\\%s", tr->lang, tr->cp, name);
    wchar_t* v = nullptr;
    return VerQueryValueW(buf.data(), q, reinterpret_cast<void**>(&v), &len) && v ? std::wstring(v) : L"";
}
static bool rs_is_reshade(const std::wstring& path) { return ui::lower(rs_ver_string(path, L"ProductName")).find(L"reshade") != std::wstring::npos; }
static std::wstring rs_dll_version(const std::wstring& path) {   // "6.8.0" (the file's own version, three parts), "" = none
    std::wstring t;
    if (!dlss5_version(path, t)) return L"";
    auto p = ui::split(t, L'.');
    return p.size() >= 3 ? p[0] + L"." + p[1] + L"." + p[2] : t;
}

struct RsMark { bool ok = false; std::wstring sha, id, version; };
static RsMark rs_mark(const std::wstring& game) {
    RsMark m;
    FILE* f = nullptr;
    if (_wfopen_s(&f, (game + L"\\" + RS_MARK).c_str(), L"r") != 0 || !f) return m;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.compare(0, 7, "sha256=") == 0) m.sha = ui::wide(l.substr(7));
        if (l.compare(0, 3, "id=") == 0) m.id = ui::wide(l.substr(3));
        if (l.compare(0, 8, "version=") == 0) m.version = ui::wide(l.substr(8));
    }
    fclose(f);
    m.ok = m.sha.size() == 64 && !m.id.empty();
    return m;
}
static bool rs_write_mark(const std::wstring& game, const std::wstring& dxgi, const std::wstring& version) {
    const std::wstring id = rs_file_id(dxgi), sha = rs_file_sha(dxgi), mark = game + L"\\" + RS_MARK;
    if (id.empty() || sha.empty()) return false;
    std::string t = "dxgi.dll in this folder is ReShade " + ui::narrow(version) + " (add-on build, from reshade.me), added by the RR Turbo"
                    " launcher's ReShade card. Turned off it is renamed to dxgi.dll.rrturbo-off.\r\n"
                    "sha256=" + ui::narrow(sha) + "\r\nid=" + ui::narrow(id) + "\r\nversion=" + ui::narrow(version) + "\r\n";
    HANDLE m = CreateFileW(mark.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(m, t.data(), DWORD(t.size()), &w, nullptr) && w == t.size();
    CloseHandle(m);
    return ok;
}

enum RsState { RS_NO_GAME, RS_NONE, RS_ON, RS_OFF_STATE, RS_FOREIGN };
struct RsInfo {
    RsState st = RS_NO_GAME;
    std::wstring file;      // RS_FOREIGN: the file that is there (dxgi.dll, d3d11.dll ...)
    bool reshade = false;   // RS_FOREIGN: that file is a ReShade
    std::wstring version;   // ours (RS_ON / RS_OFF_STATE) or the foreign ReShade's
};

// a ReShade in the game folder under any name other than dxgi.dll (and not our put-aside copy): its file name, "" = none
static std::wstring rs_other_reshade(const std::wstring& game) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((game + L"\\*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return L"";
    std::wstring found;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (_wcsicmp(fd.cFileName, L"dxgi.dll") == 0) continue;
        if (rs_is_reshade(game + L"\\" + fd.cFileName)) { found = fd.cFileName; break; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

// what is in the game folder now
static RsInfo rs_info(const std::wstring& game) {
    RsInfo r;
    if (game.empty()) return r;
    const std::wstring dxgi = game + L"\\dxgi.dll", off = game + L"\\" + RS_OFF;
    const RsMark m = rs_mark(game);
    const bool ours_on = rs_exists(dxgi) && m.ok && rs_file_id(dxgi) == m.id && rs_file_sha(dxgi) == m.sha;
    const std::wstring other = rs_other_reshade(game);
    if (rs_exists(dxgi) && !ours_on) { r.st = RS_FOREIGN; r.file = L"dxgi.dll"; r.reshade = rs_is_reshade(dxgi); r.version = rs_dll_version(dxgi); return r; }
    if (!ours_on && !other.empty()) { r.st = RS_FOREIGN; r.file = other; r.reshade = true; r.version = rs_dll_version(game + L"\\" + other); return r; }
    if (ours_on) { r.st = RS_ON; r.version = !m.version.empty() ? m.version : rs_dll_version(dxgi); r.file = other; return r; }
    if (m.ok && rs_exists(off) && rs_file_id(off) == m.id) { r.st = RS_OFF_STATE; r.version = !m.version.empty() ? m.version : rs_dll_version(off); return r; }
    r.st = RS_NONE;
    return r;
}
static RsState rs_state(const std::wstring& game) { return rs_info(game).st; }

// the newest ReShade on reshade.me ("6.8.0"), "" = could not tell (err)
static std::wstring rs_latest(std::wstring& err) {
    std::string body;
    if (!http_get(RS_HOME, &body, nullptr, nullptr, nullptr, err)) return L"";
    std::wstring best;
    const std::string pre = "ReShade_Setup_", post = "_Addon.exe";
    for (size_t at = body.find(pre); at != std::string::npos; at = body.find(pre, at + 1)) {
        const size_t v = at + pre.size(), e = body.find(post, v);
        if (e == std::string::npos || e - v > 20) continue;
        const std::string ver = body.substr(v, e - v);
        bool ok = !ver.empty() && isdigit(static_cast<unsigned char>(ver[0]));
        for (char c : ver) ok = ok && (isdigit(static_cast<unsigned char>(c)) || c == '.');
        if (ok && (best.empty() || ver_newer(ui::wide(ver), best))) best = ui::wide(ver);
    }
    if (best.empty()) err = TR(L"reshade.me lists no ReShade download");
    return best;
}

// "" = an intact Authenticode signature by ReShade's own certificate (pinned), else why not. The certificate compared is
// the one WinVerifyTrust itself verified the signature with (its provider data), not one looked up by name.
static std::wstring rs_signature(const std::wstring& path) {
    WINTRUST_FILE_INFO fi{}; fi.cbStruct = sizeof fi; fi.pcwszFilePath = path.c_str();
    WINTRUST_DATA wd{}; wd.cbStruct = sizeof wd; wd.dwUIChoice = WTD_UI_NONE; wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE; wd.pFile = &fi; wd.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trust = WinVerifyTrust(nullptr, &action, &wd);
    // ReShade's root is its own: Windows says "untrusted root" for a signature that is otherwise intact (a changed file
    // gives TRUST_E_BAD_DIGEST, an unsigned one TRUST_E_NOSIGNATURE) - the signer is then pinned below
    std::wstring cert;
    if (trust == ERROR_SUCCESS || trust == CERT_E_UNTRUSTEDROOT) {
        CRYPT_PROVIDER_DATA* prov = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sgnr = prov ? WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT* pc = sgnr ? WTHelperGetProvCertFromChain(sgnr, 0) : nullptr;
        if (pc && pc->pCert) cert = rs_sha(pc->pCert->pbCertEncoded, pc->pCert->cbCertEncoded);
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE; WinVerifyTrust(nullptr, &action, &wd);
    if (trust != ERROR_SUCCESS && trust != CERT_E_UNTRUSTEDROOT) return TR(L"its signature is not intact");
    return cert == RS_CERT_SHA ? L"" : TR(L"it is not signed by ReShade");
}

// The signed part of the installer into a file of its own (out): Windows' signature check does not cover bytes added
// inside the signature block (CVE-2013-3900), so the block must end the file, hold exactly one signature with no extra
// bytes, and only what lies before it is unpacked (ReShade's zip is there: tested 6.8.0). "" = done, else why not.
static std::wstring rs_signed_part(const std::wstring& path, const std::wstring& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return TR(L"it cannot be read");
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    std::vector<BYTE> d;
    if (sz.QuadPart > 0 && sz.QuadPart < (64ll << 20)) {
        d.resize(size_t(sz.QuadPart));
        DWORD n = 0;
        if (!ReadFile(f, d.data(), DWORD(d.size()), &n, nullptr) || n != d.size()) d.clear();
    }
    CloseHandle(f);
    auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= d.size()) memcpy(&v, d.data() + o, 4); return v; };
    auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= d.size()) memcpy(&v, d.data() + o, 2); return v; };
    if (d.size() < 0x200 || d[0] != 'M' || d[1] != 'Z') return TR(L"it is not a program");
    const size_t pe = u32(0x3c);
    if (pe + 24 + 240 > d.size() || u32(pe) != 0x4550) return TR(L"it is not a program");
    const uint16_t magic = u16(pe + 24);
    const size_t dirs = pe + 24 + (magic == 0x20b ? 112 : 96), sec = dirs + 4 * 8;   // IMAGE_DIRECTORY_ENTRY_SECURITY
    const size_t off = u32(sec), len = u32(sec + 4);
    if (!off || !len || off + len != d.size()) return TR(L"its signature block does not end the file");
    if (u32(off) != len || u16(off + 4) != 0x200 || u16(off + 6) != 2) return TR(L"its signature block holds more than one signature");
    // the PKCS#7 blob: its DER length, rounded up to 8 with the 8-byte header, must fill the block exactly
    size_t p = off + 8, der = 0;
    if (p + 4 > d.size() || d[p] != 0x30) return TR(L"its signature is not readable");
    if (d[p + 1] & 0x80) {
        const size_t k = d[p + 1] & 0x7f;
        if (!k || k > 4 || p + 2 + k > d.size()) return TR(L"its signature is not readable");
        size_t l = 0;
        for (size_t i = 0; i < k; i++) l = (l << 8) | d[p + 2 + i];
        der = 2 + k + l;
    } else der = 2 + d[p + 1];
    if (((8 + der + 7) & ~size_t(7)) != len) return TR(L"its signature block has extra bytes");
    HANDLE o = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (o == INVALID_HANDLE_VALUE) return TR(L"it could not be copied");
    DWORD w = 0;
    const bool ok = WriteFile(o, d.data(), DWORD(off), &w, nullptr) && w == off;
    CloseHandle(o);
    return ok ? L"" : TR(L"it could not be copied");
}

// the download and its unpacking, in a new folder of its own: ReShade64.dll checked, or "" + err
static std::wstring rs_fetch(const std::wstring& dir, const std::wstring& version, std::wstring& err,
                             const std::function<void(unsigned long long, unsigned long long)>& prog) {
    const std::wstring setup = dir + L"\\ReShade_Setup_Addon.exe", dll = dir + L"\\ReShade64.dll";
    HANDLE f = CreateFileW(setup.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { err = TRF(L"Could not write the download to {1}.", dir); return L""; }
    std::wstring e;
    const bool got = http_get(L"https://reshade.me/downloads/ReShade_Setup_" + version + L"_Addon.exe", nullptr, f, nullptr, prog, e);
    CloseHandle(f);
    if (!got) { err = TRF(L"The download from reshade.me failed: {1}.", e); return L""; }
    const std::wstring why = rs_signature(setup);
    const std::wstring part = dir + L"\\ReShade_Setup_signed.bin";
    const std::wstring why2 = why.empty() ? rs_signed_part(setup, part) : why;
    if (!why2.empty()) { err = TRF(L"The download from reshade.me was not used: {1}.", why2); return L""; }
    // ReShade64.dll out of its signed part: Windows' tar.exe reads the zip inside the installer
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + part + L"\" -C \"" + dir + L"\" ReShade64.dll";
    STARTUPINFOW si{sizeof si}; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        err = L"Could not unpack the ReShade installer (Windows' tar.exe did not start)."; return L"";
    }
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); }
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (code != 0 || !rs_is_reshade(dll) || rs_dll_version(dll) != version) {
        err = TRF(L"ReShade64.dll could not be taken out of the installer (tar {1}) - nothing changed.", code); return L"";
    }
    return dll;
}

// ReShade <version> into the game folder: a first install, or an upgrade of ours. "" = done, else why not
static std::wstring rs_install(const std::wstring& game, const std::wstring& version,
                               const std::function<void(unsigned long long, unsigned long long)>& prog) {
    const RsInfo info = rs_info(game);
    if (info.st == RS_NO_GAME) return TR(L"The game folder was not found.");
    if (info.st == RS_FOREIGN) return TRF(L"A {1} of your own is in the game folder - nothing changed.", info.file);
    if (info.st == RS_OFF_STATE) return TR(L"Turn ReShade on first.");
    const std::wstring dxgi = game + L"\\dxgi.dll", fresh = game + L"\\dxgi.dll.rrturbo-new";
    // a new folder of its own under %TEMP% (never one that was there already)
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    wchar_t name[96];
    swprintf_s(name, L"RRTurbo_ReShade_%lu_%llu", GetCurrentProcessId(), GetTickCount64());
    const std::wstring dir = std::wstring(tmp) + name;
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return TRF(L"Could not make a folder for the download in {1}.", tmp);
    std::wstring err;
    const std::wstring dll = rs_fetch(dir, version, err, prog);
    std::wstring result = err;
    if (!dll.empty()) {
        DeleteFileW(fresh.c_str());   // ours: a half-done earlier upgrade
        if (!CopyFileW(dll.c_str(), fresh.c_str(), TRUE)) {
            result = TRF(L"Could not copy ReShade into the game folder (error {1}). If Windows refuses, start this launcher "
                         L"once as administrator.", GetLastError());
        } else if (!MoveFileExW(fresh.c_str(), dxgi.c_str(), info.st == RS_ON ? MOVEFILE_REPLACE_EXISTING : 0)) {   // over ours only
            DeleteFileW(fresh.c_str());
            result = TR(L"Could not put ReShade in place (is the game running?).");
        } else if (!rs_write_mark(game, dxgi, version)) {
            // unmarked it would count as the player's own: the copy made a moment ago goes again
            DeleteFileW(dxgi.c_str());
            result = TRF(L"Could not write {1} into the game folder - ReShade is not installed.", RS_MARK);
        }
    }
    // the download folder is ours alone (made above): its files and the folder go
    DeleteFileW((dir + L"\\ReShade_Setup_Addon.exe").c_str());
    DeleteFileW((dir + L"\\ReShade_Setup_signed.bin").c_str());
    DeleteFileW((dir + L"\\ReShade64.dll").c_str());
    RemoveDirectoryW(dir.c_str());
    return result;
}

// prog: the download's bytes so far and in all (the card shows them); version "" = the newest on reshade.me
static std::wstring reshade_on(const std::wstring& game,
                               const std::function<void(unsigned long long, unsigned long long)>& prog = nullptr,
                               std::wstring version = L"") {
    const RsInfo info = rs_info(game);
    if (info.st == RS_NO_GAME) return TR(L"The game folder was not found.");
    if (info.st == RS_FOREIGN) return TRF(L"A {1} of your own is already in the game folder - nothing changed.", info.file);
    if (info.st == RS_ON) return L"";
    const std::wstring dxgi = game + L"\\dxgi.dll", off = game + L"\\" + RS_OFF;
    if (info.st == RS_OFF_STATE && rs_file_sha(off) == rs_mark(game).sha)   // the copy we put aside: back in (the rename keeps its id)
        return MoveFileExW(off.c_str(), dxgi.c_str(), 0) ? L"" : TR(L"Could not put dxgi.dll back (is the game running?).");
    if (version.empty()) { std::wstring e; version = rs_latest(e); if (version.empty()) version = RS_KNOWN; }
    return rs_install(game, version, prog);
}

static std::wstring reshade_off(const std::wstring& game) {
    const RsInfo info = rs_info(game);
    if (info.st == RS_OFF_STATE || info.st == RS_NONE) return L"";
    if (info.st != RS_ON) return TRF(L"This {1} was not added here - nothing changed.", info.file);
    const std::wstring dxgi = game + L"\\dxgi.dll", off = game + L"\\" + RS_OFF;
    return MoveFileExW(dxgi.c_str(), off.c_str(), MOVEFILE_REPLACE_EXISTING) ? L"" : TR(L"Could not put dxgi.dll aside (is the game running?).");
}

// latest = the newest on reshade.me ("" = not known yet)
static std::wstring reshade_status(const std::wstring& game, const std::wstring& latest = L"") {
    const RsInfo i = rs_info(game);
    const bool newer = !latest.empty() && !i.version.empty() && ver_newer(latest, i.version);
    std::wstring s;
    switch (i.st) {
    case RS_NO_GAME: return TR(L"The game folder was not found (Steam's libraries were searched).");
    case RS_ON: s = TRF(L"ReShade {1} is ON: dxgi.dll in the game folder, added here.", i.version); break;
    case RS_OFF_STATE: s = TRF(L"ReShade {1} is OFF: put aside as {2} in the game folder.", i.version, RS_OFF); break;
    case RS_FOREIGN:
        s = i.reshade ? (i.version.empty()
                             ? TRF(L"A ReShade of your own is in the game folder as {1} (yours, or a ReShade manager's). It is left "
                                   L"as it is; turn it on, off or update it where it came from.", i.file)
                             : TRF(L"A ReShade of your own ({2}) is in the game folder as {1} (yours, or a ReShade manager's). It is "
                                   L"left as it is; turn it on, off or update it where it came from.", i.file, i.version))
                      : std::wstring(TR(L"A dxgi.dll of another tool is in the game folder. It is left as it is, and ReShade is not added next to it."));
        break;
    default: s = TR(L"ReShade is not in the game folder."); break;
    }
    if (i.st == RS_ON && !i.file.empty()) s += L" " + TRF(L"Another ReShade is in the game folder too ({1}): two at once can clash.", i.file);
    if (newer) s += L"\n" + (i.st == RS_ON ? TRF(L"ReShade {1} is out on reshade.me.", latest) : TRF(L"ReShade {1} is out on reshade.me ({2} here).", latest, i.version));
    else if (!latest.empty() && (i.st == RS_ON || i.st == RS_OFF_STATE || (i.st == RS_FOREIGN && i.reshade))) s += std::wstring(L"\n") + TR(L"That is the newest version on reshade.me.");
    return s;
}
