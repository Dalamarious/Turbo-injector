// --- Swagger's RIS graphics add-on beside the card's ReShade (11-12 Nov 2026) ------------------------------------------
// User: "https://github.com/iamemc/rtw-shader-engine-overhaul this is the repo from Swagger that adds fixes to the game's
// lighting etc. can we hook it up to turbo so that turbo (not 1.0, the later ones) can use them with the reshade if
// enabled", then (12 Nov, the repo made public) "have turbo fetch it instead" and "it should be a button you have to
// press to dl it and it should notify you if there is a new update to the files" (the files change between RR Turbo
// releases). The repo is one ReShade add-on, ris.addon64 (engine lighting fixes, trueSKY sky and weather, battlefield
// effects; no source in the repo), its settings files ris_engine.ini / ris_truesky.ini / ris_battlemap.ini and the
// ris_battlemap\ folder (impostor textures, decals, thunder sounds). ReShade loads every *.addon64 in its own folder (the
// game folder for the card's dxgi.dll; ReShade 6.6.2 addon_manager.cpp: g_reshade_base_path unless ReShade.ini sets
// AddonPath).
// - Source: the newest commit of the repo's main branch (GitHub API branches/main; one request, also the update check).
//   Its file list with sizes and git blob hashes comes from the API's tree of that commit; each file is downloaded from
//   raw.githubusercontent.com at that commit (an address that never changes while the download runs) and checked against
//   the tree's size and git blob SHA-1 before it is put in place. Only ris.addon64, settings files (*.ini) at the top
//   and files in ris* folders are taken (no README, nothing outside the game folder: '..', ':' and odd characters refused).
// - The first download only on the player's click ("Download RIS graphics"). Once ours is installed, the launcher's
//   start asks GitHub whether a newer commit is out and then updates by itself (only the changed files; "auto update
//   when he submits changes there"), not while a game runs.
// - Beside a ReShade in the game folder: the card's own (reshade.inc, RS_ON) or one of the player's own (RS_FOREIGN
//   that is a ReShade; 12 Nov 2026, Swagger's screenshot: his own ReShade 6.8.0 + his own ris.addon64 got nothing).
//   Only while the game is closed.
// - Each file is downloaded to <file>.rrturbo-new and renamed into place only when it checks out. A file already in the
//   game folder that is the very file of the commit is not downloaded again, so a broken-off download goes on where it
//   stopped and an update downloads only what changed. The pictures and sounds first, ris.addon64 last, then the mark.
// - RRTurbo_RIS_Graphics.txt in the game folder is our mark: the commit, the sha256 and file id of the ris.addon64 we
//   put there, and the git blob hash of every other file we wrote. Off renames ours to ris.addon64.rrturbo-off (ReShade
//   loads *.addon64 only); On renames it back.
// - The settings files are the player's (the add-on saves its overlay settings into them): written only when missing,
//   never replaced, never deleted. A picture or sound is replaced on an update only while it is still the very file we
//   wrote (its hash in the mark); a changed one is the player's and stays. Files a newer commit no longer has stay too.
// - Any other ris*.addon64 in the game folder (ris.addon64 we did not put there, or the older separate
//   ris_engine / ris_truesky / ris_battlemap add-ons) is the player's own: reported, never touched, and nothing is added
//   beside it (the same effects twice) - unless the player asks for GitHub's ("Use GitHub's RIS graphics",
//   ris_set_aside): then each of those is renamed to <name>.rrturbo-yours (kept, ReShade skips it) and ours downloaded.
// - Not in RR Turbo 1.0 and its silent 1.0.0.x (ris_shown() checks the version) nor in Speedo. Exception: the
//   "turbo-ris" build (product turbo-ris in the packed exe's #build line, make_zip.py --v1-ris, 12 Nov 2026: RR Turbo 1.0
//   with the RIS graphics for Swagger to test his add-on); its product has no releases, so it never updates itself.
// Included by settings_ui.inc after reshade.inc (rs_exists, rs_file_sha, rs_file_id, rs_state), update.inc (http_get)
// and ui::JsonParser.

#include <map>

static const wchar_t* RIS_API = L"https://api.github.com/repos/iamemc/rtw-shader-engine-overhaul/";
static const wchar_t* RIS_RAW = L"https://raw.githubusercontent.com/iamemc/rtw-shader-engine-overhaul/";
static const wchar_t* RIS_ADDON = L"ris.addon64";
static const wchar_t* RIS_ADDON_OFF = L"ris.addon64.rrturbo-off";
static const wchar_t* RIS_MARK = L"RRTurbo_RIS_Graphics.txt";
static bool g_ris_footer_new = false;   // ours is installed and GitHub has a newer commit: the footer says "ReShade: update"

static bool ris_is_settings(const std::wstring& p) { return p.size() > 4 && _wcsicmp(p.c_str() + p.size() - 4, L".ini") == 0; }
static std::wstring ris_win(const std::wstring& p) { std::wstring s(p); for (auto& c : s) if (c == L'/') c = L'\\'; return s; }
static std::wstring ris_mb(unsigned long long b) { wchar_t t[32]; swprintf_s(t, b >= (1ull << 30) ? L"%.2f GB" : L"%.0f MB", b >= (1ull << 30) ? double(b) / (1ull << 30) : double(b) / (1 << 20)); return t; }

// RR Turbo after 1.0 (dev builds have no version; 1.0 and its silent 1.0.0.x are left out), not Speedo
static bool ris_shown(const std::wstring&) {
    if (_wcsicmp(g_product.c_str(), L"turbo-ris") == 0) return true;   // RR Turbo 1.0 for testing the RIS graphics
    return !(g_version == L"1.0" || g_version.compare(0, 4, L"1.0.") == 0 || _wcsicmp(g_product.c_str(), L"speedo") == 0);
}

struct RisMark { bool ok = false; std::wstring commit, date, sha, id; std::map<std::wstring, std::wstring> files; };   // files: path -> sha we wrote
static RisMark ris_mark(const std::wstring& game) {
    RisMark m;
    FILE* f = nullptr;
    if (_wfopen_s(&f, (game + L"\\" + RIS_MARK).c_str(), L"r") != 0 || !f) return m;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (l.compare(0, 7, "commit=") == 0) m.commit = ui::wide(l.substr(7));
        if (l.compare(0, 5, "date=") == 0) m.date = ui::wide(l.substr(5));
        if (l.compare(0, 7, "sha256=") == 0) m.sha = ui::wide(l.substr(7));
        if (l.compare(0, 3, "id=") == 0) m.id = ui::wide(l.substr(3));
        if (l.compare(0, 5, "file=") == 0) {
            const size_t t = l.find('\t', 5);
            if (t != std::string::npos) m.files[ui::wide(l.substr(5, t - 5))] = ui::wide(l.substr(t + 1));
        }
    }
    fclose(f);
    m.ok = m.sha.size() == 64 && !m.id.empty();
    return m;
}
static bool ris_write_mark(const std::wstring& game, const std::wstring& addon, const std::wstring& commit, const std::wstring& date,
                           const std::map<std::wstring, std::wstring>& files) {
    const std::wstring id = rs_file_id(addon), sha = rs_file_sha(addon);
    if (id.empty() || sha.empty()) return false;
    std::string t = "ris.addon64 in this folder is Swagger's RIS graphics add-on for ReShade (iamemc/rtw-shader-engine-overhaul),"
                    " added by the RR Turbo launcher's ReShade card. Turned off it is renamed to ris.addon64.rrturbo-off. The"
                    " ris_*.ini settings files are yours and are never replaced.\r\n"
                    "commit=" + ui::narrow(commit) + "\r\ndate=" + ui::narrow(date) + "\r\nsha256=" + ui::narrow(sha) + "\r\nid=" + ui::narrow(id) + "\r\n";
    for (const auto& kv : files) t += "file=" + ui::narrow(kv.first) + "\t" + ui::narrow(kv.second) + "\r\n";
    const std::wstring mark = game + L"\\" + RIS_MARK;
    HANDLE m = CreateFileW(mark.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(m, t.data(), DWORD(t.size()), &w, nullptr) && w == t.size();
    CloseHandle(m);
    return ok;
}

enum RisState { RIS_NO_GAME, RIS_NONE, RIS_ON, RIS_OFF_STATE, RIS_FOREIGN };
struct RisInfo {
    RisState st = RIS_NO_GAME;
    std::wstring foreign;   // RIS_FOREIGN: the add-on file that is not ours
    std::wstring commit, date;   // ours (RIS_ON / RIS_OFF_STATE): the commit it came from and its day
};
static RisInfo ris_info(const std::wstring& game) {
    RisInfo r;
    if (game.empty()) return r;
    const RisMark m = ris_mark(game);
    const std::wstring addon = game + L"\\" + RIS_ADDON, off = game + L"\\" + RIS_ADDON_OFF;
    const bool ours_on = rs_exists(addon) && m.ok && rs_file_id(addon) == m.id && rs_file_sha(addon) == m.sha;
    // any ris*.addon64 that is not ours
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((game + L"\\ris*.addon64").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const std::wstring n = fd.cFileName;
            if (n.size() < 8 || _wcsicmp(n.c_str() + n.size() - 8, L".addon64") != 0) continue;   // the pattern also matches longer extensions
            if (_wcsicmp(n.c_str(), RIS_ADDON) == 0 && ours_on) continue;
            r.foreign = n;
            break;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!r.foreign.empty()) { r.st = RIS_FOREIGN; return r; }
    if (ours_on) { r.st = RIS_ON; r.commit = m.commit; r.date = m.date; return r; }
    if (m.ok && rs_exists(off) && rs_file_id(off) == m.id) { r.st = RIS_OFF_STATE; r.commit = m.commit; r.date = m.date; return r; }
    r.st = RIS_NONE;
    return r;
}

using RisProgress = std::function<void(unsigned long long, unsigned long long)>;   // bytes so far, bytes in all

// a ReShade in the game folder that loads add-ons from there: the card's own (on) or one of the player's own
static bool ris_reshade_ready(const std::wstring& game) {
    const RsInfo r = rs_info(game);
    return r.st == RS_ON || (r.st == RS_FOREIGN && r.reshade);
}

// the player's own ris*.addon64 (any not ours) renamed to <name>.rrturbo-yours, so ours can go in: "" = done
static std::wstring ris_set_aside(const std::wstring& game) {
    for (int guard = 0; guard < 16; guard++) {
        const RisInfo i = ris_info(game);
        if (i.st != RIS_FOREIGN) return L"";
        std::wstring dst = game + L"\\" + i.foreign + L".rrturbo-yours";
        for (int n = 2; rs_exists(dst) && n < 100; n++) dst = game + L"\\" + i.foreign + L".rrturbo-yours" + std::to_wstring(n);
        if (!MoveFileExW((game + L"\\" + i.foreign).c_str(), dst.c_str(), 0))
            return TRF(L"Could not rename {1} (error {2}; is the game running?).", i.foreign, GetLastError());
    }
    return TR(L"Too many add-ons of your own to put aside.");
}

// the newest commit on GitHub (branches/main): commit "" = could not tell (err); date "2026-11-11"
struct RisLatest { std::wstring commit, date; };
static RisLatest ris_latest(std::wstring& err) {
    RisLatest r;
    std::string body;
    if (!http_get(std::wstring(RIS_API) + L"branches/main", &body, nullptr, nullptr, nullptr, err)) return r;
    ui::JsonParser p{body};
    const ui::Json root = p.value();
    const ui::Json* c = root.get("commit");
    const ui::Json* sha = c ? c->get("sha") : nullptr;
    const ui::Json* cc = c ? c->get("commit") : nullptr;
    const ui::Json* cm = cc ? cc->get("committer") : nullptr;
    const ui::Json* d = cm ? cm->get("date") : nullptr;
    if (p.bad || !sha || sha->t != ui::Json::STR || sha->s.size() != 40) { err = TR(L"unexpected answer from GitHub"); return r; }
    r.commit = ui::wide(sha->s);
    if (d && d->t == ui::Json::STR) r.date = ui::wide(d->s.substr(0, 10));
    return r;
}
static std::wstring ris_day(const std::wstring& iso) {   // "2026-11-11" -> "11 Nov 2026"
    static const wchar_t* M[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    const int m = iso.size() >= 10 ? _wtoi(iso.substr(5, 2).c_str()) : 0;
    if (m < 1 || m > 12) return iso;
    return std::to_wstring(_wtoi(iso.substr(8, 2).c_str())) + L" " + M[m - 1] + L" " + iso.substr(0, 4);
}

// a file of the repo that goes into the game folder: ris.addon64, *.ini at the top, files in ris* folders
static bool ris_path_ok(const std::string& p) {
    if (p.empty() || p.size() > 200 || p[0] == '/' || p.find("..") != std::string::npos) return false;
    for (char c : p) if (!(isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/' || c == ' ')) return false;
    const size_t slash = p.find('/');
    if (slash == std::string::npos) return p == "ris.addon64" || (p.size() > 4 && _stricmp(p.c_str() + p.size() - 4, ".ini") == 0);
    return _strnicmp(p.c_str(), "ris", 3) == 0 && p.back() != '/';
}
struct RisFile { std::wstring path; unsigned long long size; std::wstring sha; };   // path with '/', git blob SHA-1
static std::vector<RisFile> ris_tree(const std::wstring& commit, std::wstring& err) {
    std::vector<RisFile> v;
    std::string body;
    if (!http_get(std::wstring(RIS_API) + L"git/trees/" + commit + L"?recursive=1", &body, nullptr, nullptr, nullptr, err)) return v;
    ui::JsonParser p{body};
    const ui::Json root = p.value();
    const ui::Json* t = root.get("tree");
    const ui::Json* trunc = root.get("truncated");
    if (p.bad || !t || t->t != ui::Json::ARR) { err = TR(L"unexpected answer from GitHub"); return v; }
    if (trunc && trunc->s == "true") { err = TR(L"GitHub sent only part of the file list"); return v; }
    for (const ui::Json& e : t->a) {
        const ui::Json *path = e.get("path"), *type = e.get("type"), *sha = e.get("sha"), *size = e.get("size");
        if (!path || !type || !sha || !size || type->s != "blob" || sha->s.size() != 40 || !ris_path_ok(path->s)) continue;
        v.push_back({ui::wide(path->s), _strtoui64(size->s.c_str(), nullptr, 10), ui::wide(sha->s)});
    }
    return v;
}

// git's blob hash of a file (SHA-1 of "blob <size>\0" + the bytes), "" = unreadable
static std::wstring ris_git_sha(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0);
    if (alg) BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    bool ok = h != nullptr;
    if (ok) {
        char head[40];
        const int n = sprintf_s(head, "blob %llu", (unsigned long long)sz.QuadPart);
        BCryptHashData(h, reinterpret_cast<PUCHAR>(head), ULONG(n + 1), 0);   // with its '\0'
        std::vector<UCHAR> buf(1 << 20);
        DWORD got = 0;
        while (ReadFile(f, buf.data(), DWORD(buf.size()), &got, nullptr) && got) BCryptHashData(h, buf.data(), got, 0);
    }
    CloseHandle(f);
    UCHAR dig[20] = {};
    if (h) { BCryptFinishHash(h, dig, 20, 0); BCryptDestroyHash(h); }
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return L"";
    std::wstring s;
    wchar_t x[3];
    for (UCHAR b : dig) { swprintf_s(x, L"%02x", b); s += x; }
    return s;
}

// one file of the commit from GitHub to dst: downloaded to <dst>.rrturbo-new, checked, renamed into place. "" = done
static std::wstring ris_fetch(const std::wstring& commit, const RisFile& f, const std::wstring& dst, bool replace,
                              unsigned long long base, unsigned long long all, const RisProgress& prog) {
    const std::wstring fresh = dst + L".rrturbo-new";
    DeleteFileW(fresh.c_str());   // ours: a half-done earlier download
    HANDLE h = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return TRF(L"could not write {1} (error {2})", fresh, GetLastError());
    std::wstring url = std::wstring(RIS_RAW) + commit + L"/";
    for (wchar_t c : f.path) url += c == L' ' ? std::wstring(L"%20") : std::wstring(1, c);
    std::wstring e;
    const bool got = http_get(url, nullptr, h, nullptr, [&](unsigned long long n, unsigned long long) { if (prog) prog(base + n, all); }, e);
    CloseHandle(h);
    if (!got) { DeleteFileW(fresh.c_str()); return TRF(L"the download of {1} from GitHub failed: {2}", ris_win(f.path), e); }
    if (ris_git_sha(fresh) != f.sha) { DeleteFileW(fresh.c_str()); return TRF(L"GitHub sent {1} damaged or changed", ris_win(f.path)); }
    if (!MoveFileExW(fresh.c_str(), dst.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0)) {
        const DWORD er = GetLastError();
        DeleteFileW(fresh.c_str());
        return TRF(L"could not put {1} in place (error {2})", dst, er);
    }
    return L"";
}

// The add-on of GitHub's newest commit into the game folder: a first install, or an update of ours (on or off, it
// stays so). "" = done, else why not; kept = the player's own changed files that were left as they are
static std::wstring ris_install(const std::wstring& game, std::vector<std::wstring>* kept = nullptr, const RisProgress& prog = nullptr) {
    const RisInfo info = ris_info(game);
    if (info.st == RIS_NO_GAME) return TR(L"The game folder was not found.");
    if (info.st == RIS_FOREIGN) return TRF(L"A {1} of your own is in the game folder - nothing changed.", info.foreign);
    if (info.st == RIS_NONE && !ris_reshade_ready(game)) return TR(L"Turn ReShade on first (the RIS graphics are a ReShade add-on).");
    std::wstring e;
    const RisLatest latest = ris_latest(e);
    if (latest.commit.empty()) return TRF(L"GitHub could not be read ({1}) - nothing changed.", e);
    const std::vector<RisFile> files = ris_tree(latest.commit, e);
    if (files.empty()) return TRF(L"GitHub could not be read ({1}) - nothing changed.", e.empty() ? std::wstring(TR(L"no files")) : e);
    const RisMark old = ris_mark(game);
    std::map<std::wstring, std::wstring> wrote = old.files;   // ours from before stay ours
    // what to download: missing files, and ours that are still the very file we wrote
    struct Job { const RisFile* f; std::wstring dst; bool replace; };
    std::vector<Job> jobs;
    const RisFile* addon_f = nullptr;
    unsigned long long all = 0;
    for (const RisFile& f : files) {
        const std::wstring rel = ris_win(f.path);
        if (rel == RIS_ADDON) { addon_f = &f; continue; }   // last, below
        const std::wstring dst = game + L"\\" + rel;
        if (!rs_exists(dst)) { jobs.push_back({&f, dst, false}); all += f.size; continue; }
        const std::wstring cur = ris_git_sha(dst);
        if (cur == f.sha) { wrote[f.path] = f.sha; continue; }   // already this file (also one a broken-off download put here)
        if (ris_is_settings(rel)) continue;   // the player's settings: never replaced
        auto w = old.files.find(f.path);
        // still the file we wrote (git blob hash; a mark of the 12 Nov morning builds kept sha256)
        if (w != old.files.end() && (w->second == cur || (w->second.size() == 64 && w->second == rs_file_sha(dst)))) { jobs.push_back({&f, dst, true}); all += f.size; }
        else if (kept) kept->push_back(rel);
    }
    if (!addon_f) return TR(L"GitHub's RIS graphics have no ris.addon64 just now - nothing changed.");
    // the add-on itself, under the name it has now (an update keeps it on or off)
    const std::wstring addon = game + L"\\" + (info.st == RIS_OFF_STATE ? RIS_ADDON_OFF : RIS_ADDON);
    const bool addon_new = !(info.st != RIS_NONE && ris_git_sha(addon) == addon_f->sha);
    if (addon_new) all += addon_f->size;
    ULARGE_INTEGER freeb{};
    if (GetDiskFreeSpaceExW(game.c_str(), &freeb, nullptr, nullptr) && freeb.QuadPart < all + (256ull << 20))
        return TRF(L"Not enough free space in the game folder's drive: {1} to download, {2} free.", ris_mb(all), ris_mb(freeb.QuadPart));
    if (prog) prog(0, all);
    unsigned long long base = 0;
    for (const Job& j : jobs) {
        const std::wstring rel = ris_win(j.f->path);
        for (size_t k = rel.find(L'\\'); k != std::wstring::npos; k = rel.find(L'\\', k + 1)) CreateDirectoryW((game + L"\\" + rel.substr(0, k)).c_str(), nullptr);
        const std::wstring err = ris_fetch(latest.commit, *j.f, j.dst, j.replace, base, all, prog);
        if (!err.empty()) return TRF(L"Stopped: {1}. The files already downloaded stay, so trying again goes on from there.", err);
        wrote[j.f->path] = j.f->sha;
        base += j.f->size;
    }
    if (addon_new) {
        const std::wstring err = ris_fetch(latest.commit, *addon_f, addon, info.st == RIS_ON || info.st == RIS_OFF_STATE, base, all, prog);
        if (!err.empty()) return TRF(L"Could not add the RIS graphics: {1} (is the game running?).", err);
    }
    if (!ris_write_mark(game, addon, latest.commit, latest.date, wrote)) {
        // unmarked it would count as the player's own: the copy put there a moment ago goes again
        if (addon_new) DeleteFileW(addon.c_str());
        return TRF(L"Could not write {1} into the game folder - the RIS graphics are not added.", RIS_MARK);
    }
    return L"";
}

static std::wstring ris_off(const std::wstring& game) {
    const RisInfo i = ris_info(game);
    if (i.st == RIS_OFF_STATE || i.st == RIS_NONE) return L"";
    if (i.st != RIS_ON) return TRF(L"This {1} was not added here - nothing changed.", i.foreign);
    return MoveFileExW((game + L"\\" + RIS_ADDON).c_str(), (game + L"\\" + RIS_ADDON_OFF).c_str(), MOVEFILE_REPLACE_EXISTING)
               ? L"" : TR(L"Could not put ris.addon64 aside (is the game running?).");
}

// our put-aside copy back in (a rename, at once); a first install downloads (ris_install)
static std::wstring ris_on(const std::wstring& game) {
    const RisInfo i = ris_info(game);
    if (i.st == RIS_ON) return L"";
    if (i.st != RIS_OFF_STATE) return TR(L"Nothing put aside here to turn on.");
    if (rs_file_sha(game + L"\\" + RIS_ADDON_OFF) != ris_mark(game).sha) return TR(L"ris.addon64.rrturbo-off has changed - nothing changed.");
    return MoveFileExW((game + L"\\" + RIS_ADDON_OFF).c_str(), (game + L"\\" + RIS_ADDON).c_str(), 0)
               ? L"" : TR(L"Could not put ris.addon64 back (is the game running?).");
}

static bool ris_update_ready(const RisInfo& i, const RisLatest& latest) {   // ours, and GitHub has another commit
    return (i.st == RIS_ON || i.st == RIS_OFF_STATE) && !latest.commit.empty() && _wcsicmp(i.commit.c_str(), latest.commit.c_str()) != 0;
}

static std::wstring ris_status(const std::wstring& game, const RisLatest& latest) {
    const RisInfo i = ris_info(game);
    std::wstring s;
    const bool dated = !i.date.empty();
    switch (i.st) {
    case RIS_NO_GAME: return TR(L"The game folder was not found.");
    case RIS_ON: s = dated ? TRF(L"RIS graphics are ON (version of {1}).", ris_day(i.date)) : std::wstring(TR(L"RIS graphics are ON.")); break;
    case RIS_OFF_STATE: s = dated ? TRF(L"RIS graphics are OFF (version of {1}): put aside as ris.addon64.rrturbo-off.", ris_day(i.date))
                                  : std::wstring(TR(L"RIS graphics are OFF: put aside as ris.addon64.rrturbo-off.")); break;
    case RIS_FOREIGN: s = TRF(L"An RIS graphics add-on of your own is in the game folder ({1}). It is left as it is, and nothing is added beside it.", i.foreign); break;
    default: s = TR(L"RIS graphics are not in the game folder."); break;
    }
    if (ris_update_ready(i, latest)) s += L" " + (latest.date.empty() ? std::wstring(TR(L"A newer version is on GitHub.")) : TRF(L"A newer version is on GitHub ({1}).", ris_day(latest.date)));
    return s;
}
