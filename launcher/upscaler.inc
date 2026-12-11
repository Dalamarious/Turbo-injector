// --- the upscaler runtimes, fetched for this PC (29 Oct 2026) ---------------------------------------------------------
// User: "compress it under 50mb" -> "we could maybe have it dl the nvidia/amd based on the system" -> "update to the
// latest version as well". The packed exe no longer carries NVIDIA's nvngx_dlss.dll (59 MB) and AMD's FidelityFX
// loader + upscaler (FSR 3.1 / 4, 58 MB). Before the DLL is loaded (launch), when [rtwturbo] dlss is on, the one this
// PC can use is fetched straight from the vendor's own public GitHub - NVIDIA/DLSS and GPUOpen FidelityFX-SDK, the
// newest release of the major version the DLL was built with (DLSS 310.x, SDK 2.x), looked up at most every 12 hours -
// and used only when the file carries a valid NVIDIA Corporation / Advanced Micro Devices signature. Which one, as
// dlss_backend=auto picks (dlss.cpp): DLSS on an NVIDIA RTX card, AMD's on any other card with DirectX 12, nothing on
// older cards (FSR 2.2 is built into rtwturbo.dll). dlss_backend=dlss / fsr3 / fsr2 forces it. Offline: the versions
// tested with this build. Only the unpacked folder gets them (a loose folder has its own files).
#include <dxgi1_4.h>
#include <d3d12.h>
#include <softpub.h>
#include <wintrust.h>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")

struct Runtime {
    const wchar_t* key;        // "dlss" / "fsr"
    const wchar_t* label;      // shown
    const wchar_t* repo;       // owner/name on GitHub
    const wchar_t* major;      // tag prefix of the compatible versions
    const wchar_t* tested;     // the tag this build was tested with (offline fallback)
    const wchar_t* signer;     // the certificate subject the files must carry
    std::vector<std::pair<const wchar_t*, const wchar_t*>> files;   // (name next to the DLL, path in the repo)
};
static const Runtime RT_DLSS{L"dlss", L"NVIDIA DLSS", L"NVIDIA/DLSS", L"v310.", L"v310.9.1", L"NVIDIA Corporation",
                             {{L"nvngx_dlss.dll", L"lib/Windows_x86_64/rel/nvngx_dlss.dll"}}};
static const Runtime RT_FSR{L"fsr", L"AMD FSR 3.1/4, SDK", L"GPUOpen-LibrariesAndSDKs/FidelityFX-SDK", L"v2.", L"v2.3.0", L"Advanced Micro Devices",
                            {{L"amd_fidelityfx_loader_dx12.dll", L"Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll"},
                             {L"amd_fidelityfx_upscaler_dx12.dll", L"Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll"}}};

// the PC's graphics card: the one with the most video memory (not the software adapter)
static bool main_gpu(DXGI_ADAPTER_DESC1& best, IDXGIAdapter1** keep) {
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)))) return false;
    bool found = false;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (!found || d.DedicatedVideoMemory > best.DedicatedVideoMemory)) {
            best = d;
            found = true;
            if (*keep) (*keep)->Release();
            *keep = a;
            a = nullptr;
        }
        if (a) a->Release();
    }
    f->Release();
    return found;
}

// which runtime this PC uses (nullptr = none: upscaler off, FSR 2.2 forced, or a card without DirectX 12); why = said
static const Runtime* runtime_for_pc(const std::wstring& dir, std::wstring& why) {
    wchar_t ini[MAX_PATH], on[16] = {}, backend[16] = {};
    swprintf_s(ini, L"%s\\rtwturbo.ini", dir.c_str());
    GetPrivateProfileStringW(L"rtwturbo", L"dlss", L"off", on, 16, ini);
    GetPrivateProfileStringW(L"rtwturbo", L"dlss_backend", L"auto", backend, 16, ini);
    if (_wcsicmp(on, L"off") == 0) { why = TR(L"upscaler off"); return nullptr; }
    if (_wcsicmp(backend, L"dlss") == 0) { why = L"dlss_backend=dlss"; return &RT_DLSS; }
    if (_wcsicmp(backend, L"fsr3") == 0) { why = L"dlss_backend=fsr3"; return &RT_FSR; }
    if (_wcsicmp(backend, L"fsr2") == 0) { why = TR(L"FSR 2.2 (built in)"); return nullptr; }
    DXGI_ADAPTER_DESC1 d{};
    IDXGIAdapter1* a = nullptr;
    if (!main_gpu(d, &a)) { why = TR(L"no graphics card found"); return nullptr; }
    std::wstring name = d.Description;
    const Runtime* r = nullptr;
    if (d.VendorId == 0x10DE && name.find(L"RTX") != std::wstring::npos) r = &RT_DLSS;   // RTX 20 and newer
    else if (SUCCEEDED(D3D12CreateDevice(a, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), nullptr))) r = &RT_FSR;
    a->Release();
    why = r ? name : TRF(L"{1}: FSR 2.2 (built in)", name);
    return r;
}

// a valid Authenticode signature whose signer's name contains signer
static bool signed_by(const std::wstring& path, const wchar_t* signer) {
    WINTRUST_FILE_INFO fi{sizeof fi};
    fi.pcwszFilePath = path.c_str();
    WINTRUST_DATA wd{sizeof wd};
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID act = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG st = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &act, &wd);
    bool ok = false;
    if (st == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* pd = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sg = pd ? WTHelperGetProvSignerFromChain(pd, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT* pc = sg ? WTHelperGetProvCertFromChain(sg, 0) : nullptr;
        if (pc && pc->pCert) {
            wchar_t nm[256] = {};
            CertGetNameStringW(pc->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, nm, 256);
            ok = wcsstr(nm, signer) != nullptr;
        }
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &act, &wd);
    return ok;
}

// the newest compatible release tag of the vendor's repo ("" = could not ask)
static std::wstring newest_tag(const Runtime& r) {
    std::string body;
    std::wstring err;
    if (!http_get(std::wstring(L"https://api.github.com/repos/") + r.repo + L"/releases?per_page=20", &body, nullptr, nullptr, nullptr, err))
        return L"";
    ui::JsonParser p{body};
    ui::Json root = p.value();
    if (p.bad || root.t != ui::Json::ARR) return L"";
    for (const ui::Json& rel : root.a) {   // newest first
        const ui::Json *t = rel.get("tag_name"), *pre = rel.get("prerelease"), *dr = rel.get("draft");
        if (!t || (pre && pre->s == "true") || (dr && dr->s == "true")) continue;
        std::wstring tag = ui::wide(t->s);
        if (tag.compare(0, wcslen(r.major), r.major) == 0) return tag;
    }
    return L"";
}

// Makes the runtime this PC uses present and current in dir. step_text gets what to show.
static void upscaler_runtimes(const std::wstring& dir) {
    std::wstring why;
    const Runtime* r = runtime_for_pc(dir, why);
    if (!r) { step(STEP_UPSCALER, ST_INFO, TRF(L"Upscaler: {1}", why)); outf(L"  upscaler: %s\n", why.c_str()); return; }
    // what is here (upscaler_runtime.txt: "<key>\t<tag>" and "checked\t<time>")
    std::wstring state_path = dir + L"\\upscaler_runtime.txt", have_tag;
    long long checked = 0;
    {
        std::string s;
        ui::read_bytes(state_path, s);
        for (auto& l : ui::split(ui::wide(s), L'\n')) {
            auto c = ui::split(ui::trim(l), L'\t');
            if (c.size() < 2) continue;
            if (c[0] == r->key) have_tag = ui::trim(c[1]);
            if (c[0] == std::wstring(L"checked_") + r->key) checked = _wtoi64(c[1].c_str());
        }
    }
    bool present = true;
    for (auto& f : r->files) present = present && GetFileAttributesW((dir + L"\\" + f.first).c_str()) != INVALID_FILE_ATTRIBUTES;
    long long now = (long long)time(nullptr);
    std::wstring want = have_tag;
    if (!present || have_tag.empty() || now - checked > 12 * 3600) {
        step(STEP_UPSCALER, ST_BUSY, TRF(L"Upscaler: looking for the newest {1}", r->label));
        std::wstring latest = newest_tag(*r);
        if (!latest.empty()) { want = latest; checked = now; }
        else if (!present) want = r->tested;   // offline: the tested one
    }
    std::wstring shown = std::wstring(r->label) + L" " + (want.size() > 1 ? want.substr(1) : want);
    if (present && want == have_tag) {
        step(STEP_UPSCALER, ST_OK, TRF(L"Upscaler: {1} (up to date)", shown));
        outf(L"  upscaler: %s, up to date\n", shown.c_str());
    } else {
        bool ok = true;
        for (size_t i = 0; ok && i < r->files.size(); i++) {
            const auto& f = r->files[i];
            std::wstring url = std::wstring(L"https://raw.githubusercontent.com/") + r->repo + L"/" + want + L"/" + f.second;
            std::wstring part = dir + L"\\" + f.first + L".download", err;
            HANDLE h = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) { ok = false; break; }
            ULONGLONG last = 0;
            std::wstring what = TRF(L"Upscaler: downloading {1} from {2}", shown, r == &RT_DLSS ? L"NVIDIA" : L"AMD");
            ok = http_get(url, nullptr, h, nullptr, [&](unsigned long long got, unsigned long long total) {
                ULONGLONG t = GetTickCount64();
                if (t - last < 300 && got != total) return;
                last = t;
                wchar_t b[64];
                _snwprintf_s(b, _TRUNCATE, TR(L"  %llu of %llu MB"), got >> 20, total >> 20);
                step(STEP_UPSCALER, ST_BUSY, what + b);
            }, err);
            CloseHandle(h);
            if (ok && !signed_by(part, r->signer)) { ok = false; err = L"not signed by " + std::wstring(r->signer); }
            if (ok && !MoveFileExW(part.c_str(), (dir + L"\\" + f.first).c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; err = L"in use (is the game running?)"; }
            if (!ok) { DeleteFileW(part.c_str()); outf(L"  upscaler: %s not updated: %s\n", f.first, err.c_str()); }
        }
        if (ok) {
            have_tag = want;
            step(STEP_UPSCALER, ST_OK, TRF(L"Upscaler: {1} downloaded", shown));
            outf(L"  upscaler: %s downloaded\n", shown.c_str());
        } else if (present) {
            step(STEP_UPSCALER, ST_INFO, TRF(L"Upscaler: kept {1} {2} (update failed)", r->label, have_tag.size() > 1 ? have_tag.substr(1) : have_tag));
        } else {
            step(STEP_UPSCALER, ST_INFO, TRF(L"Upscaler: {1} not downloaded - the game's own upscale is used", r->label));
        }
    }
    std::string out = ui::narrow(std::wstring(r->key) + L"\t" + have_tag + L"\r\nchecked_" + r->key + L"\t" + std::to_wstring(checked) + L"\r\n");
    std::string old;
    ui::read_bytes(state_path, old);   // keep the other runtime's lines
    for (auto& l : ui::split(ui::wide(old), L'\n')) {
        std::wstring t = ui::trim(l);
        while (!t.empty() && t.back() == L'\r') t.pop_back();
        if (t.empty() || t.compare(0, wcslen(r->key), r->key) == 0 || t.compare(0, 8 + wcslen(r->key), std::wstring(L"checked_") + r->key) == 0) continue;
        out += ui::narrow(t) + "\r\n";
    }
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, state_path.c_str(), L"wb") == 0 && fp) { fwrite(out.data(), 1, out.size(), fp); fclose(fp); }
}
