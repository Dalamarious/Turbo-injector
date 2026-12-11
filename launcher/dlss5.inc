// DLSS 5 (rtwturbo.ini dlss5=on, experimental): the DLL needs NVIDIA's nvngx_dlssnr.dll next to it. RR Turbo does not
// ship it; when it is missing (or not signed by NVIDIA), the launcher looks through the player's Steam libraries for a
// game that ships one (Hogwarts Legacy, NBA 2K27, ...), and copies the newest copy whose Authenticode signature is
// valid and from NVIDIA Corporation into this folder. Modified "DLSS 5 for every GPU" copies (unsigned or tampered)
// are never taken. Included by RRTurbo.cpp.
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "version.lib")
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")

// "" = valid signature from NVIDIA Corporation, else why not
static std::string dlss5_signature(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return TRN("not found");
    WINTRUST_FILE_INFO fi{}; fi.cbStruct = sizeof fi; fi.pcwszFilePath = path.c_str();
    WINTRUST_DATA wd{}; wd.cbStruct = sizeof wd; wd.dwUIChoice = WTD_UI_NONE; wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE; wd.pFile = &fi; wd.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trust = WinVerifyTrust(nullptr, &action, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE; WinVerifyTrust(nullptr, &action, &wd);
    if (trust != ERROR_SUCCESS) return TRN("no valid signature");
    HCERTSTORE store = nullptr; HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_BINARY,
                          0, nullptr, nullptr, nullptr, &store, &msg, nullptr)) return TRN("signature unreadable");
    std::string who;
    DWORD n = 0;
    if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &n) && n) {
        std::vector<BYTE> buf(n);
        auto* si = reinterpret_cast<CMSG_SIGNER_INFO*>(buf.data());
        if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, si, &n)) {
            CERT_INFO ci{}; ci.Issuer = si->Issuer; ci.SerialNumber = si->SerialNumber;
            if (PCCERT_CONTEXT c = CertFindCertificateInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT, &ci, nullptr)) {
                char name[256] = {};
                CertGetNameStringA(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, sizeof name);
                who = name;
                CertFreeCertificateContext(c);
            }
        }
    }
    if (msg) CryptMsgClose(msg);
    if (store) CertCloseStore(store, 0);
    return who == "NVIDIA Corporation" ? "" : TRN("not signed by NVIDIA");
}

static unsigned long long dlss5_version(const std::wstring& path, std::wstring& text) {
    DWORD h = 0, n = GetFileVersionInfoSizeW(path.c_str(), &h);
    if (!n) return 0;
    std::vector<BYTE> buf(n);
    VS_FIXEDFILEINFO* v = nullptr; UINT len = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, n, buf.data()) || !VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&v), &len) || !v) return 0;
    wchar_t t[64];
    swprintf_s(t, L"%u.%u.%u.%u", HIWORD(v->dwFileVersionMS), LOWORD(v->dwFileVersionMS), HIWORD(v->dwFileVersionLS), LOWORD(v->dwFileVersionLS));
    text = t;
    return (static_cast<unsigned long long>(v->dwFileVersionMS) << 32) | v->dwFileVersionLS;
}

static std::vector<std::wstring> steam_libraries() {   // as find_game_exe reads them
    std::vector<std::wstring> libs;
    std::wstring steam = steam_path();
    if (steam.empty()) return libs;
    libs.push_back(steam);
    FILE* f = nullptr;
    std::wstring vdf = steam + L"\\steamapps\\libraryfolders.vdf";
    if (_wfopen_s(&f, vdf.c_str(), L"r") == 0 && f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            const char* k = strstr(line, "\"path\"");
            if (!k) continue;
            const char* a = strchr(k + 6, '"');
            const char* b = a ? strchr(a + 1, '"') : nullptr;
            if (!a || !b) continue;
            std::string p(a + 1, b), clean;
            for (size_t i = 0; i < p.size(); i++) { if (p[i] == '\\' && i + 1 < p.size() && p[i + 1] == '\\') i++; clean += p[i]; }
            int n = MultiByteToWideChar(CP_UTF8, 0, clean.c_str(), -1, nullptr, 0);
            std::wstring w(n ? n - 1 : 0, L'\0');
            if (n > 1) MultiByteToWideChar(CP_UTF8, 0, clean.c_str(), -1, &w[0], n);
            for (auto& c : w) if (c == L'/') c = L'\\';
            bool dup = false;
            for (auto& l : libs) dup |= _wcsicmp(l.c_str(), w.c_str()) == 0;
            if (!dup) libs.push_back(w);
        }
        fclose(f);
    }
    return libs;
}

// every nvngx_dlssnr.dll under dir, at most `depth` folders down (games keep it 1 to 8 levels deep)
static void dlss5_find(const std::wstring& dir, int depth, std::vector<std::wstring>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.' && (!fd.cFileName[1] || (fd.cFileName[1] == L'.' && !fd.cFileName[2]))) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) dlss5_find(dir + L"\\" + fd.cFileName, depth - 1, out); }
        else if (_wcsicmp(fd.cFileName, L"nvngx_dlssnr.dll") == 0) out.push_back(dir + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// What is in place now, for the launcher window's DLSS 5 card and the start view
static std::wstring dlss5_status(const std::wstring& dir) {
    const std::wstring here = dir + L"\\nvngx_dlssnr.dll";
    const std::string why = dlss5_signature(here);
    std::wstring v;
    if (why.empty()) { dlss5_version(here, v); return TRF(L"In place: nvngx_dlssnr.dll {1}, signed by NVIDIA.", v); }
    if (why == TRN("not found")) return TR(L"No DLSS 5 file yet (nvngx_dlssnr.dll).");
    return TRF(L"The nvngx_dlssnr.dll here is {1} - it will not be used.", TR(why));
}

// copy one checked file in; "" = done, else why not
static std::wstring dlss5_take(const std::wstring& dir, const std::wstring& src, std::wstring& version) {
    const std::string why = dlss5_signature(src);
    if (!why.empty()) return TRF(L"That file is {1} - not taken.", TR(why));
    dlss5_version(src, version);
    const std::wstring here = dir + L"\\nvngx_dlssnr.dll", part = here + L".part";
    if (_wcsicmp(src.c_str(), here.c_str()) == 0) return L"";
    if (!CopyFileW(src.c_str(), part.c_str(), FALSE) || !MoveFileExW(part.c_str(), here.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(part.c_str());
        wchar_t m[256]; _snwprintf_s(m, _TRUNCATE, TR(L"Could not copy it (error %lu) - is the game running?"), GetLastError());
        return m;
    }
    return L"";
}

// the newest NVIDIA-signed copy in the player's Steam games -> this folder; the message says what happened
static std::wstring dlss5_from_games(const std::wstring& dir, bool& ok) {
    ok = false;
    std::vector<std::wstring> found;
    for (auto& lib : steam_libraries()) dlss5_find(lib + L"\\steamapps\\common", 9, found);
    std::wstring best, best_v; unsigned long long best_n = 0; int refused = 0;
    for (auto& f : found) {
        if (!dlss5_signature(f).empty()) { refused++; continue; }   // modified copies: never
        std::wstring t;
        const unsigned long long n = dlss5_version(f, t);
        if (n > best_n) { best_n = n; best = f; best_v = t; }
    }
    wchar_t m[512];
    if (best.empty()) {
        _snwprintf_s(m, _TRUNCATE, TR(L"No NVIDIA-signed nvngx_dlssnr.dll in your Steam games (%zu copies looked at, %d not signed by NVIDIA)."),
                   found.size(), refused);
        return m;
    }
    std::wstring v;
    std::wstring err = dlss5_take(dir, best, v);
    if (!err.empty()) return err;
    std::wstring game = best;
    size_t c = game.find(L"\\steamapps\\common\\");
    if (c != std::wstring::npos) { game = game.substr(c + 18); game = game.substr(0, game.find(L'\\')); }
    ok = true;
    _snwprintf_s(m, _TRUNCATE, TR(L"Copied nvngx_dlssnr.dll %s (signed by NVIDIA) from %s."), best_v.c_str(), game.c_str());
    return m;
}

// at PLAY (and --fetch-dlss5): with dlss5=on, make sure a checked DLL is here
static void dlss5_dll(const std::wstring& dir) {
    wchar_t ini[MAX_PATH], v[16] = {};
    swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
    GetPrivateProfileStringW(L"rtwturbo", L"dlss5", L"off", v, 16, ini);
    if (_wcsicmp(v, L"on") != 0) return;
    if (dlss5_signature(dir + L"\\nvngx_dlssnr.dll").empty()) { outf(L"  DLSS 5: %s\n", dlss5_status(dir).c_str()); return; }
    outf(L"  DLSS 5: no NVIDIA-signed nvngx_dlssnr.dll here - looking for one in your Steam games...\n");
    bool ok = false;
    std::wstring m = dlss5_from_games(dir, ok);
    outf(L"  DLSS 5: %s\n", m.c_str());
    if (!ok) outf(L"  DLSS 5 stays off - use the launcher's \"DLSS 5\" button, or see README_UPSCALER.txt.\n");
}
