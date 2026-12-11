// --- updates (29 Oct 2026) --------------------------------------------------------------------------------------------
// User: "we need to create an auto updater like provincia" - from the GitHub releases of Tarnholm/Turbo (public; it holds
// only release exes, for now only Speedo's - user: "atm we only want people to be able to DL Speedo ... so no turbo
// there please"; tags speedo-v0.1, speedo-v0.2 ...), asking before it downloads (user's choice). The packed exe knows its
// version (the pack index's "#build" line, from <package>\VERSION.txt, make_zip.py); the newest release of its product
// with a higher version and an asset named like this exe is offered. No VERSION.txt (RR Turbo) = never checks. The download is checked against the "sha256: <hex>" line of the
// release notes; then the running exe is renamed to <exe>.old (Windows allows that for a running exe), the new one takes
// its name and is started. A loose folder (no build: the dev package folder) never updates. RRTURBO_UPDATE_URL (tests)
// replaces the releases address.
//
// Signed updates (Dec 2026, 1.2.2): the sha256 line only proves the download is the file the release names, so someone
// who took over the GitHub account could publish a bad exe with its own matching line. Each release therefore also
// carries "sig: <hex>", an ECDSA P-256 signature (raw r||s) of "rrturbo-update\n<sha256 hex>" made with Tarnholm's
// release key (make_zip.py publish). The update is installed only if that signature verifies under the public key in
// update_key.inc. A release without a valid "sig:" line is never installed.
#include <winhttp.h>
#include <bcrypt.h>
#include <functional>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#include "update_key.inc"   // static const unsigned char UPDATE_PUBKEY[] (tools/make_update_key.py)

static const wchar_t* UPDATE_RELEASES = L"https://api.github.com/repos/Tarnholm/Turbo/releases?per_page=40";

struct UpdateInfo { std::wstring tag, stamp, when, url, sha, sig, notes, name; unsigned long long size = 0; };

// true when sig_hex (128 hex digits, raw r||s) signs "rrturbo-update\n" + sha_hex under UPDATE_PUBKEY
static bool update_sig_ok(const std::wstring& sha_hex, const std::wstring& sig_hex) {
    if (sha_hex.size() != 64 || sig_hex.size() != 128) return false;
    std::string msg = "rrturbo-update\n";
    for (wchar_t c : sha_hex) msg += char(c);
    unsigned char sig[64];
    for (size_t i = 0; i < 64; i++) {
        auto nib = [](wchar_t c) -> int {
            if (c >= L'0' && c <= L'9') return c - L'0';
            if (c >= L'a' && c <= L'f') return c - L'a' + 10;
            if (c >= L'A' && c <= L'F') return c - L'A' + 10;
            return -1;
        };
        int a = nib(sig_hex[2 * i]), b = nib(sig_hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        sig[i] = (unsigned char)((a << 4) | b);
    }
    unsigned char hash[32] = {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    bool hashed = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(&msg[0]), ULONG(msg.size()), hash, 32) >= 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!hashed) return false;
    alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) < 0) return false;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = false;
    if (BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, const_cast<PUCHAR>(UPDATE_PUBKEY),
                            ULONG(sizeof UPDATE_PUBKEY), 0) >= 0) {
        ok = BCryptVerifySignature(key, nullptr, hash, 32, sig, 64, 0) >= 0;
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

// GET url -> body (when body), or into file (with the hash and progress); false + err on any failure
static bool http_get(const std::wstring& url, std::string* body, HANDLE file, BCRYPT_HASH_HANDLE hash,
                     const std::function<void(unsigned long long, unsigned long long)>& progress, std::wstring& err) {
    URL_COMPONENTS uc{sizeof uc};
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = TR(L"bad address"); return false; }
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    HINTERNET s = WinHttpOpen(L"RRTurbo-launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = TR(L"no internet"); return false; }
    WinHttpSetTimeouts(s, 8000, 8000, 15000, 30000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    std::wstring target = std::wstring(path) + extra;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (r) {
        const wchar_t* hdr = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(r, hdr, DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof status;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            unsigned long long total = 0;
            wchar_t len[32] = {};
            DWORD ls = sizeof len;
            if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &ls, WINHTTP_NO_HEADER_INDEX))
                total = _wcstoui64(len, nullptr, 10);
            if (status != 200) err = L"HTTP " + std::to_wstring(status);
            else {
                ok = true;
                std::vector<char> buf(1 << 16);
                unsigned long long got = 0;
                for (DWORD n = 0;;) {
                    if (!WinHttpReadData(r, buf.data(), DWORD(buf.size()), &n)) { ok = false; err = TR(L"download broke off"); break; }
                    if (!n) break;
                    if (body) body->append(buf.data(), n);
                    if (file != INVALID_HANDLE_VALUE && file) {
                        DWORD w = 0;
                        if (!WriteFile(file, buf.data(), n, &w, nullptr) || w != n) { ok = false; err = TR(L"could not write the download"); break; }
                    }
                    if (hash) BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), n, 0);
                    got += n;
                    if (progress) progress(got, total);
                    if (body && body->size() > (8u << 20)) { ok = false; err = TR(L"answer too long"); break; }
                }
            }
        } else err = TR(L"no answer (offline?)");
        WinHttpCloseHandle(r);
    } else if (err.empty()) err = TR(L"could not connect");
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

static std::wstring update_source() {
    wchar_t v[1024] = {};
    return GetEnvironmentVariableW(L"RRTURBO_UPDATE_URL", v, 1024) ? std::wstring(v) : std::wstring(UPDATE_RELEASES);
}

// "0.10" > "0.9": numbers compared part by part
static bool ver_newer(const std::wstring& a, const std::wstring& b) {
    auto pa = ui::split(a, L'.'), pb = ui::split(b, L'.');
    for (size_t i = 0; i < pa.size() || i < pb.size(); i++) {
        long x = i < pa.size() ? _wtol(pa[i].c_str()) : 0, y = i < pb.size() ? _wtol(pb[i].c_str()) : 0;
        if (x != y) return x > y;
    }
    return false;
}

// the newest release of this product newer than build, with an asset named exe_name; false = none (or err)
static bool check_update(const std::wstring& product, const std::wstring& build, const std::wstring& exe_name,
                         UpdateInfo& out, std::wstring& err) {
    std::string body;
    if (!http_get(update_source(), &body, nullptr, nullptr, nullptr, err)) return false;
    ui::JsonParser p{body};
    ui::Json root = p.value();
    if (p.bad || root.t != ui::Json::ARR) { err = TR(L"unexpected answer"); return false; }
    std::wstring prefix = product + L"-v", best = build;
    bool found = false;
    for (const ui::Json& rel : root.a) {
        const ui::Json *tag = rel.get("tag_name"), *draft = rel.get("draft"), *pre = rel.get("prerelease");
        if (!tag || tag->t != ui::Json::STR) continue;
        if ((draft && draft->s == "true") || (pre && pre->s == "true")) continue;
        std::wstring t = ui::wide(tag->s);
        if (t.compare(0, prefix.size(), prefix) != 0) continue;
        std::wstring stamp = t.substr(prefix.size());
        if (!ver_newer(stamp, best)) continue;
        const ui::Json* assets = rel.get("assets");
        if (!assets) continue;
        for (const ui::Json& a : assets->a) {
            const ui::Json *n = a.get("name"), *u = a.get("browser_download_url"), *sz = a.get("size");
            if (!n || !u || !ui::ieq(ui::wide(n->s), exe_name)) continue;
            UpdateInfo i;
            i.tag = t; i.stamp = stamp; i.url = ui::wide(u->s); i.size = sz ? _strtoui64(sz->s.c_str(), nullptr, 10) : 0;
            const ui::Json* b = rel.get("body");
            i.notes = b ? ui::wide(b->s) : L"";
            const ui::Json* nm = rel.get("name");
            i.name = nm ? ui::wide(nm->s) : t;
            for (auto& l : ui::split(i.notes, L'\n')) {
                std::wstring tl = ui::trim(l);
                if (!tl.empty() && tl.back() == L'\r') tl.pop_back();
                if (tl.compare(0, 7, L"sha256:") == 0) i.sha = ui::lower(ui::trim(tl.substr(7)));
                else if (tl.compare(0, 4, L"sig:") == 0) i.sig = ui::lower(ui::trim(tl.substr(4)));
                else if (i.when.empty() && !tl.empty() && iswdigit(tl[0]) && tl.find(L" 20") != std::wstring::npos)
                    i.when = ui::trim(tl.substr(0, tl.find(L"  (") == std::wstring::npos ? tl.size() : tl.find(L"  (")));
            }
            if (i.when.empty()) i.when = L"v" + stamp;
            out = i;
            best = stamp;
            found = true;
        }
    }
    return found;
}

static std::wstring hex(const unsigned char* d, size_t n) {
    static const wchar_t* H = L"0123456789abcdef";
    std::wstring s;
    for (size_t i = 0; i < n; i++) { s += H[d[i] >> 4]; s += H[d[i] & 15]; }
    return s;
}

// why a write next to the exe failed, in words the player can act on (Discord 24 Nov: a player had RR Turbo in
// Program Files and got "cannot write next to the exe" with no hint why)
static std::wstring write_err(const wchar_t* what) {
    DWORD e = GetLastError();
    if (e == ERROR_ACCESS_DENIED || e == ERROR_PRIVILEGE_NOT_HELD)
        return L"Windows blocks writing in this folder (Program Files needs admin). Move the RR Turbo folder to e.g. C:\\Games and update there.";
    return TRF(L"{1} (Windows error {2})", TR(what), e);
}

// download, check, swap: the running exe becomes <exe>.old, the download takes its name
static bool install_update(const UpdateInfo& u, const std::wstring& exe,
                           const std::function<void(unsigned long long, unsigned long long)>& progress, std::wstring& err) {
    if (u.sha.size() != 64) { err = TR(L"the release has no sha256 line - not installed"); return false; }
    if (u.sig.size() != 128) { err = TR(L"the release is not signed - not installed"); return false; }
    std::wstring part = exe + L".download";
    HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { err = write_err(TRN(L"cannot write next to the exe")); return false; }
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (alg) BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
    bool ok = http_get(u.url, nullptr, f, h, progress, err);
    CloseHandle(f);
    unsigned char dig[32] = {};
    if (h) { BCryptFinishHash(h, dig, 32, 0); BCryptDestroyHash(h); }
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (ok && hex(dig, 32) != u.sha) { ok = false; err = TR(L"the download does not match its sha256 - not installed"); }
    if (ok && !update_sig_ok(hex(dig, 32), u.sig)) { ok = false; err = TR(L"the download is not signed by RR Turbo - not installed"); }
    if (!ok) { DeleteFileW(part.c_str()); return false; }
    std::wstring old = exe + L".old";
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) { err = write_err(TRN(L"cannot replace the exe")); DeleteFileW(part.c_str()); return false; }
    if (!MoveFileExW(part.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        err = write_err(TRN(L"cannot put the new exe in place"));
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(part.c_str());
        return false;
    }
    return true;
}

// the exe an update left behind (the old one could not be deleted while it ran)
static void clean_old_update() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    DeleteFileW((std::wstring(self) + L".old").c_str());
    DeleteFileW((std::wstring(self) + L".download").c_str());
}
