// --- the package checks itself (28 Nov 2026) --------------------------------------------------------------------------
// make_zip.py's packed_exe() writes, next to every packed file's sha1, a SHA-256, a "pinned" / "free" flag, the launcher
// stub's own SHA-256 ("#exe") and a seal ("#seal"): SHA-256 over <salt> "\n" and every other index line. The salt is
// new for every package built (make_zip.py), so no two releases have the same seal. At the start the launcher
//   stage 1 (before anything is unpacked): the seal matches the index, the launcher stub matches "#exe", and every
//            packed file inside the exe matches its SHA-256;
//   stage 2 (after unpack): every pinned file in the folder the launcher then uses matches the index. Files that the
//            program or the player legitimately change ("free": .ini files, battle_files.txt, prefetch.txt) are left out,
//            and so is a file the unpack could not write this start (in use - the window already says so).
// Any mismatch = the one message below and exit. Nothing is deleted, repaired, sent or read from another process.
//
// What this is and is not: a tamper-EVIDENCE check against edited, swapped or half-copied files. The index, the seal
// and this code all sit in one file; anyone who can rewrite the exe can also rewrite the manifest or remove this
// check, and a plain launcher exe with no pack (the dev folder) is not checked at all. Real protection would be a
// code-signing certificate, which nothing here pretends to replace.
//
// Signed packages (1 Dec 2026): Authenticode signing the final exe changes the PE header's CheckSum (4 bytes) and Security
// data-directory entry (8 bytes) and appends the certificate table after the pack footer. So the footer is found just
// before that table when the Security directory points at the file's end (find_footer), and the "#exe" hash is taken
// over the stub with those 12 bytes zeroed (hash_stub; make_zip.py's stub_hash does the same). Nothing else is ignored:
// an unsigned exe is read and checked exactly as before.
//
// Self-contained (windows.h, bcrypt, std only) so a test program can include it alone.
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#pragma comment(lib, "bcrypt.lib")

namespace integ {

static const wchar_t* const MESSAGE = L"This copy of Turbo has been modified. Please download the official release.";

struct Entry {
    std::string name;                 // as in the package ("AIWatch/AIWatch.exe")
    unsigned long long size = 0, offset = 0;
    std::string sha256;               // lower-case hex
    bool pinned = true;               // false = "free": the file may change on the player's PC
};

struct Pack {
    bool found = false;               // the exe has a pack footer and index (a plain launcher exe has not)
    bool well_formed = false;         // one "#seal" and "#exe" line, every file line complete
    std::string salt, seal;           // from "#seal"
    std::string sig;                  // from "#sig" (hex ECDSA signature of the seal; empty if the package is unsigned)
    std::string body;                 // the index without the "#seal"/"#sig" lines (what the seal covers, after the salt)
    unsigned long long exe_size = 0;  // the launcher stub: bytes [0, exe_size)
    std::string exe_sha256;
    unsigned long long index_at = 0;  // where the index starts (payload ends)
    std::vector<Entry> files;
};

// SHA-256 over a stream of bytes (Windows CNG)
class Sha256 {
public:
    Sha256() {
        ok_ = BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(alg_, &h_, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~Sha256() {
        if (h_) BCryptDestroyHash(h_);
        if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    bool update(const void* p, size_t n) {
        if (!ok_) return false;
        const unsigned char* b = static_cast<const unsigned char*>(p);
        while (n) {
            ULONG c = n > (1u << 30) ? (1u << 30) : ULONG(n);
            if (BCryptHashData(h_, const_cast<PUCHAR>(b), c, 0) < 0) { ok_ = false; return false; }
            b += c;
            n -= c;
        }
        return true;
    }
    std::string finish() {   // lower-case hex; "" on any failure
        unsigned char d[32];
        if (!ok_ || BCryptFinishHash(h_, d, 32, 0) < 0) return "";
        static const char* hx = "0123456789abcdef";
        std::string s;
        for (unsigned char c : d) { s += hx[c >> 4]; s += hx[c & 15]; }
        ok_ = false;
        return s;
    }
private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE h_ = nullptr;
    bool ok_ = false;
};

inline std::string sha256_of(const std::string& a, const std::string& b) {
    Sha256 h;
    h.update(a.data(), a.size());
    h.update(b.data(), b.size());
    return h.finish();
}

inline HANDLE open_shared(const std::wstring& path) {   // read, every sharing allowed (the DLL is open while the game runs)
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// bytes [from, from + len) of the file read as zeros when hashing (the signature fields of a signed exe)
struct Zeroed { unsigned long long from, len; };

// SHA-256 of bytes [offset, offset + size) of an open file; "" = unreadable
inline std::string hash_range(HANDLE f, unsigned long long offset, unsigned long long size, const Zeroed* zero = nullptr, int nzero = 0) {
    LARGE_INTEGER at;
    at.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(f, at, nullptr, FILE_BEGIN)) return "";
    Sha256 h;
    std::vector<char> buf(1 << 20);
    for (unsigned long long done = 0; done < size;) {
        DWORD want = DWORD(size - done > buf.size() ? buf.size() : size - done), n = 0;
        if (!ReadFile(f, buf.data(), want, &n, nullptr) || n != want) return "";
        const unsigned long long pos = offset + done;
        for (int i = 0; i < nzero; i++) {   // the part of each zeroed span that lies in this chunk
            const unsigned long long a = zero[i].from > pos ? zero[i].from : pos;
            const unsigned long long b = zero[i].from + zero[i].len < pos + n ? zero[i].from + zero[i].len : pos + n;
            if (a < b) memset(buf.data() + (a - pos), 0, size_t(b - a));
        }
        if (!h.update(buf.data(), n)) return "";
        done += n;
    }
    return h.finish();
}

inline bool read_at(HANDLE f, unsigned long long at, void* p, DWORD n) {
    LARGE_INTEGER l;
    l.QuadPart = (LONGLONG)at;
    DWORD got = 0;
    return SetFilePointerEx(f, l, nullptr, FILE_BEGIN) && ReadFile(f, p, n, &got, nullptr) && got == n;
}

// Where a 64-bit PE keeps what signing changes: the header CheckSum, and the Security data directory (index 4: file offset
// and size of the certificate table). ok = false for anything that is not a PE32+ file with at least five directories.
struct PeSpots {
    bool ok = false;
    unsigned long long checksum_at = 0, security_at = 0;   // file offsets of the 4-byte CheckSum and the 8-byte directory entry
    unsigned long sec_va = 0, sec_size = 0;                // the Security directory: file offset and size of the certificate table
};
inline PeSpots pe_spots(HANDLE f) {
    PeSpots s;
    unsigned char dos[64];
    if (!read_at(f, 0, dos, 64) || dos[0] != 'M' || dos[1] != 'Z') return s;
    unsigned long lf;
    memcpy(&lf, dos + 60, 4);
    unsigned char nt[24 + 144 + 8];   // "PE\0\0", file header, optional header up to data directory 4
    if (lf > (1u << 20) || !read_at(f, lf, nt, sizeof nt) || memcmp(nt, "PE\0\0", 4) != 0) return s;
    unsigned short magic;
    unsigned long dirs;
    memcpy(&magic, nt + 24, 2);
    memcpy(&dirs, nt + 24 + 108, 4);
    if (magic != 0x20b || dirs < 5) return s;
    s.checksum_at = lf + 24 + 64;
    s.security_at = lf + 24 + 144;
    memcpy(&s.sec_va, nt + 24 + 144, 4);
    memcpy(&s.sec_size, nt + 24 + 148, 4);
    s.ok = true;
    return s;
}

// SHA-256 of the launcher stub [0, size) with the CheckSum and the Security directory entry read as zeros (see the header)
inline std::string hash_stub(HANDLE f, unsigned long long size) {
    Zeroed z[2];
    int n = 0;
    const PeSpots s = pe_spots(f);
    if (s.ok && s.checksum_at + 4 <= size && s.security_at + 8 <= size) {
        z[n++] = Zeroed{s.checksum_at, 4};
        z[n++] = Zeroed{s.security_at, 8};
    }
    return hash_range(f, 0, size, z, n);
}

// The pack footer: at the very end of an unsigned exe; in a signed one just before the certificate table (the Security
// directory ends at the file's end, a table starts 8-byte aligned, so up to 7 zero bytes sit between footer and table).
// end = where the footer ends (the file size when unsigned); foot = its 24 bytes.
inline bool find_footer(HANDLE f, unsigned long long size, unsigned char foot[24], unsigned long long& end) {
    if (size > 24 && read_at(f, size - 24, foot, 24) && memcmp(foot + 16, "RRTPACK1", 8) == 0) { end = size; return true; }
    const PeSpots s = pe_spots(f);
    if (!s.ok || !s.sec_va || !s.sec_size || (s.sec_va & 7) || s.sec_va > size || s.sec_va + (unsigned long long)s.sec_size > size ||
        size - (s.sec_va + (unsigned long long)s.sec_size) >= 8)
        return false;
    for (unsigned long long k = 0; k < 8 && s.sec_va > 24 + k; k++) {
        const unsigned long long at = s.sec_va - 24 - k;
        unsigned char pad[8] = {};
        if (read_at(f, at, foot, 24) && memcmp(foot + 16, "RRTPACK1", 8) == 0 && (k == 0 || (read_at(f, at + 24, pad, DWORD(k)) && !*(unsigned long long*)pad))) {
            end = at + 24;
            return true;
        }
    }
    return false;
}

inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    for (size_t b; (b = s.find(sep, a)) != std::string::npos; a = b + 1) out.push_back(s.substr(a, b - a));
    out.push_back(s.substr(a));
    return out;
}

// the exe's footer + index (layout: pack.inc). found = false for an exe without a pack.
inline Pack read(const std::wstring& exe) {
    Pack p;
    HANDLE f = open_shared(exe);
    if (f == INVALID_HANDLE_VALUE) return p;
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    unsigned char foot[24];
    DWORD n = 0;
    LARGE_INTEGER at;
    unsigned long long end = 0;   // where the footer ends: the file's end, or the certificate table of a signed exe
    if (find_footer(f, (unsigned long long)size.QuadPart, foot, end)) {
        p.found = true;
        unsigned long long ioff, isize;
        memcpy(&ioff, foot, 8);
        memcpy(&isize, foot + 8, 8);
        std::string idx;
        if (ioff + isize + 24 == end && isize < (64u << 20)) {
            idx.assign(size_t(isize), '\0');
            at.QuadPart = (LONGLONG)ioff;
            if (!(SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, &idx[0], DWORD(isize), &n, nullptr) && n == isize))
                idx.clear();
        }
        p.index_at = ioff;
        bool ok = !idx.empty(), seals = false, have_exe = false;
        size_t a = 0;
        while (ok && a < idx.size()) {
            size_t b = idx.find('\n', a);
            if (b == std::string::npos) { ok = false; break; }   // every line ends in a newline
            const std::string line = idx.substr(a, b - a), whole = idx.substr(a, b + 1 - a);
            a = b + 1;
            const std::vector<std::string> c = split(line, '\t');
            if (c[0] == "#seal") {
                if (seals || c.size() != 3) { ok = false; break; }
                seals = true;
                p.salt = c[1];
                p.seal = c[2];
                continue;                                        // not part of what it covers
            }
            if (c[0] == "#sig") {
                if (!p.sig.empty() || c.size() != 2) { ok = false; break; }
                p.sig = c[1];
                continue;                                        // the signature of the seal: not part of what the seal covers
            }
            p.body += whole;
            if (c[0] == "#exe") {
                if (have_exe || c.size() != 3) { ok = false; break; }
                have_exe = true;
                p.exe_size = strtoull(c[1].c_str(), nullptr, 10);
                p.exe_sha256 = c[2];
            } else if (c[0][0] == '#') {
                continue;                                        // "#build": covered by the seal, nothing to check
            } else {
                if (c.size() != 6 || (c[5] != "pin" && c[5] != "free") || c[4].size() != 64 || c[0].empty() ||
                    c[0].find("..") != std::string::npos || c[0].find(':') != std::string::npos ||
                    c[0][0] == '/' || c[0][0] == '\\') { ok = false; break; }
                Entry e;
                e.name = c[0];
                e.size = strtoull(c[1].c_str(), nullptr, 10);
                e.offset = strtoull(c[2].c_str(), nullptr, 10);
                e.sha256 = c[4];
                e.pinned = c[5] == "pin";
                p.files.push_back(e);
            }
        }
        p.well_formed = ok && seals && have_exe && !p.files.empty();
    }
    CloseHandle(f);
    return p;
}

// Stage 1: is the exe, with everything packed in it, what make_zip.py sealed? why = what failed (for a log, never shown).
inline bool check_exe(const std::wstring& exe, const Pack& p, std::string& why) {
    if (!p.well_formed) { why = "index missing, incomplete or unsealed"; return false; }
    if (sha256_of(p.salt + "\n", p.body) != p.seal) { why = "seal does not match the index"; return false; }
    HANDLE f = open_shared(exe);
    if (f == INVALID_HANDLE_VALUE) { why = "exe unreadable"; return false; }
    bool ok = true;
    if (p.exe_size == 0 || p.exe_size > p.index_at || hash_stub(f, p.exe_size) != p.exe_sha256) {
        why = "launcher part differs";
        ok = false;
    }
    for (size_t i = 0; ok && i < p.files.size(); i++) {
        const Entry& e = p.files[i];
        if (e.offset < p.exe_size || e.offset + e.size > p.index_at || hash_range(f, e.offset, e.size) != e.sha256) {
            why = "packed file differs: " + e.name;
            ok = false;
        }
    }
    CloseHandle(f);
    return ok;
}

inline std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n);
    return w;
}

// Stage 2: the pinned files of the folder the launcher works in. A file that is not there is not checked (nothing to
// run); one in skip (could not be written this start) is not checked either. bad = the first file that differs.
// 1.2.2 (10 Dec 2026, two players on 1.2 refused as "modified"): a file Windows will not let us read - an antivirus
// holding, blocking or quarantining it (Defender took the old RIS-CrashReporter.exe that way) - is not a changed
// file. It is left out like a missing one and named in locked; only a file whose contents really differ refuses.
inline bool check_folder(const Pack& p, const std::wstring& root, const std::set<std::string>& skip, std::string& bad,
                         std::vector<std::string>* locked = nullptr) {
    for (const Entry& e : p.files) {
        if (!e.pinned || skip.count(e.name)) continue;
        std::wstring path = root + L"\\" + widen(e.name);
        for (auto& c : path) if (c == L'/') c = L'\\';
        HANDLE f = INVALID_HANDLE_VALUE;
        DWORD err = 0;
        for (int tries = 0; tries < 10; tries++) {   // a virus scanner can hold a new file for a moment
            f = open_shared(path);
            if (f != INVALID_HANDLE_VALUE) break;
            err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) break;
            Sleep(200);
        }
        if (f == INVALID_HANDLE_VALUE) {
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) continue;
            if (locked) locked->push_back(e.name + " (cannot be opened, error " + std::to_string(err) + ")");
            continue;
        }
        LARGE_INTEGER sz{};
        GetFileSizeEx(f, &sz);
        if ((unsigned long long)sz.QuadPart != e.size) {
            CloseHandle(f);
            bad = e.name + " (size " + std::to_string(sz.QuadPart) + ", packed " + std::to_string(e.size) + ")";
            return false;
        }
        const std::string h = hash_range(f, 0, e.size);
        CloseHandle(f);
        if (h.empty()) {   // the read failed part-way (blocked while we read it): not a change either
            if (locked) locked->push_back(e.name + " (read failed)");
            continue;
        }
        if (h != e.sha256) { bad = e.name + " (contents differ)"; return false; }
    }
    return true;
}

}  // namespace integ
